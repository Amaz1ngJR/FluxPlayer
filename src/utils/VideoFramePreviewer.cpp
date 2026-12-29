/**
 * @file VideoFramePreviewer.cpp
 * @brief 异步单帧预览解码器实现
 *
 * worker 线程消费「最新一个」请求：打开文件 → seek 到目标前关键帧 → 解码到目标时间
 * 附近的第一帧 → swscale 转 RGBA → 入完成队列。带 generation 去过期、LRU 缓存。
 */

#include "FluxPlayer/utils/VideoFramePreviewer.h"
#include "../decoder/Mp4RangeCache.h"
#include "PreviewDecoder.h"
#include "WebPreviewSource.h"
#include "FluxPlayer/utils/PathUtils.h"
#include <sstream>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/avstring.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <chrono>

namespace FluxPlayer {

namespace {
/// 预览帧最大边长（等比缩小，控制解码/上传开销与内存）
constexpr int kMaxPreviewW = 480;
constexpr int kMaxPreviewH = 270;

// A manifest may redirect to another origin. Never replay raw Cookie,
// Authorization, Host or Range headers. FFmpeg scopes the cookie jar per URL.
std::string previewHeaders(const std::string& headers) {
    std::istringstream input(headers);
    std::string result, line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find('\r') != std::string::npos || line.find('\0') != std::string::npos) continue;
        const auto name = line.substr(0, line.find(':'));
        for (auto allowed : {"Referer", "User-Agent", "Origin", "Accept", "Accept-Language"}) {
            if (line.size() > name.size() && !av_strcasecmp(name.c_str(), allowed)) {
                result += line + "\r\n";
                break;
            }
        }
    }
    return result;
}
}

struct VideoFramePreviewer::Session {
    struct Interrupt {
        VideoFramePreviewer* owner;
        uint64_t id;
        std::chrono::steady_clock::time_point deadline;
        static int check(void* opaque) {
            const auto& self = *static_cast<Interrupt*>(opaque);
            return !self.owner->running_.load() || self.owner->generation_.load() != self.id ||
                   std::chrono::steady_clock::now() >= self.deadline;
        }
    } interrupt;
    explicit Session(bool hardware) : hardwareRequested(hardware), decoder(hardware) {}
    const bool hardwareRequested;
    std::string path;
    std::shared_ptr<const WebPreviewSource> web;
    std::string headers;
    bool openedRoot = false;

    static int openWeb(AVFormatContext* ctx, AVIOContext** io, const char* url,
                       int flags, AVDictionary** options) {
        if (!ctx || !ctx->opaque || !url || (flags & AVIO_FLAG_WRITE)) return AVERROR(EACCES);
        auto& session = *static_cast<Session*>(ctx->opaque);
        const auto& source = *session.web;
        const bool root = !session.openedRoot;
        session.openedRoot = true;
        // Only the trusted in-memory playlist may use the data protocol.
        if (root && source.hls && av_strstart(url, "data:application/vnd.apple.mpegurl;base64,", nullptr))
            return avio_open2(io, url, flags, &ctx->interrupt_callback, options);
        if ((!root && !source.hls && !source.dashManifest) || !isHttpUrl(url)) return AVERROR(EACCES);
        if (source.index && source.index->initCache && source.index->initMap == url &&
            !source.index->initCache->dataUrl.empty())
            return avio_open2(io, source.index->initCache->dataUrl.c_str(), flags, &ctx->interrupt_callback, nullptr);
        AVDictionary* local = nullptr;
        auto** opts = options ? options : &local;
        av_dict_set(opts, "protocol_whitelist", "http,https,tcp,tls,httpproxy", 0);
        av_dict_set(opts, "rw_timeout", "3000000", 0);
        av_dict_set(opts, "http_proxy", source.proxy.c_str(), 0);
        if (!session.headers.empty()) av_dict_set(opts, "headers", session.headers.c_str(), 0);
        if (!source.cookies.empty()) av_dict_set(opts, "cookies", source.cookies.c_str(), AV_DICT_DONT_OVERWRITE);
        const int rc = avio_open2(io, url, flags, &ctx->interrupt_callback, opts);
        av_dict_free(&local);
        return rc;
    }

    PreviewDecoder decoder;
    int stream = -1;
    AVFormatContext* fmt = nullptr;
    std::unique_ptr<Mp4RangeCache> reader;
    SwsContext* sws = nullptr;
    ~Session() {
        sws_freeContext(sws);
        avformat_close_input(&fmt);
    }
};

VideoFramePreviewer::VideoFramePreviewer(bool keyframeOnly) : keyframeOnly_(keyframeOnly) {
    worker_ = std::thread(&VideoFramePreviewer::workerLoop, this);
}

VideoFramePreviewer::~VideoFramePreviewer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_.store(false);
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

uint64_t VideoFramePreviewer::request(const std::string& path, double timestampSec,
                                      std::shared_ptr<const Mp4CacheData> input) {
    return enqueue({0, path, timestampSec, std::move(input), false, {}});
}

uint64_t VideoFramePreviewer::requestWeb(std::shared_ptr<const WebPreviewSource> source, double timestampSec) {
    if (!source) return 0;
    return enqueue({0, source->key, timestampSec, source->blocks, false, std::move(source)});
}

uint64_t VideoFramePreviewer::enqueue(PreviewRequest request) {
    uint64_t gen;
    request.hardwareRequested = Config::getInstance().read(&Config::Settings::hwaccel);
    const auto key = request.cacheKey();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        gen = generation_.fetch_add(1) + 1;
        hasPending_ = false;
        pending_ = {};
        done_.clear();
        PreviewFrame cached;
        if (cacheGet(key, cached)) {
            cached.generation = gen;
            done_.push_back(std::move(cached));
            return gen;
        }
        request.id = gen;
        pending_ = std::move(request);
        hasPending_ = true;
    }
    cv_.notify_one();
    return gen;
}

bool VideoFramePreviewer::poll(PreviewFrame& outFrame) {
    std::lock_guard<std::mutex> lock(mutex_);
    // 丢弃所有过期帧，只返回最新（generation 最大）的一帧
    uint64_t latest = generation_.load();
    bool found = false;
    while (!done_.empty()) {
        PreviewFrame f = std::move(done_.front());
        done_.pop_front();
        if (f.generation == latest) { outFrame = std::move(f); found = true; }
        // 非最新的直接丢弃
    }
    return found;
}

void VideoFramePreviewer::cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    generation_.fetch_add(1);
    hasPending_ = false;
    pending_ = {};
    done_.clear();
}

std::string VideoFramePreviewer::PreviewRequest::cacheKey() const {
    return (hardwareRequested ? "hw:" : "sw:") + path + "@" + std::to_string(std::lround(timestamp * 10.0));
}

double VideoFramePreviewer::probeDuration(const std::string& path) {
    // 仅 open + find_stream_info，无解码，开销小
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return 0.0;
    double dur = 0.0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0 && fmt->duration > 0)
        dur = (double)fmt->duration / AV_TIME_BASE;
    avformat_close_input(&fmt);
    return dur;
}

void VideoFramePreviewer::cachePut(const std::string& key, const PreviewFrame& f) {
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        it->second = f;
        lruOrder_.erase(lruIter_[key]);
        lruOrder_.push_front(key);
        lruIter_[key] = lruOrder_.begin();
        return;
    }
    if (cache_.size() >= kCacheCap) {  // 淘汰最久未用
        const std::string& victim = lruOrder_.back();
        cache_.erase(victim);
        lruIter_.erase(victim);
        lruOrder_.pop_back();
    }
    cache_[key] = f;
    lruOrder_.push_front(key);
    lruIter_[key] = lruOrder_.begin();
}

bool VideoFramePreviewer::cacheGet(const std::string& key, PreviewFrame& out) {
    auto it = cache_.find(key);
    if (it == cache_.end()) return false;
    out = it->second;
    lruOrder_.erase(lruIter_[key]);
    lruOrder_.push_front(key);
    lruIter_[key] = lruOrder_.begin();
    return true;
}

void VideoFramePreviewer::workerLoop() {
    while (running_.load()) {
        PreviewRequest request;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            const auto ready = [this] { return hasPending_ || !running_.load(); };
            if (reusable_ && !cv_.wait_for(lock, std::chrono::seconds(2), ready)) {
                lock.unlock();
                reusable_.reset();
                continue;
            }
            cv_.wait(lock, ready);
            if (!running_.load()) break;
            request = std::move(pending_);
            hasPending_ = false;
        }

        const auto gen = request.id;
        PreviewFrame frame;
        try {
            // 优先使用共享块；只有缺块才回到原来的独立输入。不能混用两个 HTTP 响应的内容。
            bool missing = false;
            frame = decodeFrame(request, &missing);
            if (!frame.ok && missing && running_.load() && gen == generation_.load()) {
                request.input.reset();
                frame = decodeFrame(request, nullptr);
            }
        } catch (...) {
            frame.generation = gen;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        try {
            if (frame.ok && gen == generation_.load()) cachePut(request.cacheKey(), frame);
            // 仅当仍是最新请求才入队。
            if (running_.load() && gen == generation_.load() && !hasPending_)
                done_.push_back(std::move(frame));
        } catch (...) {
            // 分配失败不允许逃出线程入口；清缓存以恢复 LRU 的一致性。
            cache_.clear(); lruOrder_.clear(); lruIter_.clear();
        }
    }
}

PreviewFrame VideoFramePreviewer::decodeFrame(const PreviewRequest& request, bool* missing) {
    const auto& path = request.path;
    const auto timestampSec = request.timestamp;
    const auto generation = request.id;
    const auto& input = request.input;
    const bool hardwareRequested = request.hardwareRequested;
    PreviewFrame result;
    result.path = path;
    result.timestampSec = timestampSec;
    result.generation = generation;

    const auto& web = request.web;
    const bool hls = web && web->hls;
    const char* protocol = web ? nullptr : avio_find_protocol_name(path.c_str());
    // Indexed HLS opens a different one-segment playlist for every target.
    const bool indexed = hls && web->index && !web->index->segments.empty();
    const bool reusable = keyframeOnly_ && !indexed && (web || (!input && protocol && std::string(protocol) == "file"));
    const bool reuse = reusable && reusable_ && reusable_->path == path && reusable_->web == web &&
                       bool(reusable_->reader) == bool(input) && reusable_->hardwareRequested == hardwareRequested;
    auto session = reuse ? std::move(reusable_) : std::make_unique<Session>(hardwareRequested);
    reusable_.reset();
    auto& interrupt = session->interrupt;
    using Interrupt = Session::Interrupt;
    interrupt = {this, generation, std::chrono::steady_clock::now() + std::chrono::seconds(10)};
    auto& fmt = session->fmt;
    auto& decoder = session->decoder;
    auto& sws = session->sws;
    struct Resources {
        Session& session;
        bool* missing;
        AVFrame* frame = av_frame_alloc();
        AVPacket* pkt = av_packet_alloc();
        ~Resources() {
            av_packet_free(&pkt);
            av_frame_free(&frame);
            if (missing && session.reader && session.reader->missed()) *missing = true;
        }
    } resources{*session, missing};
    auto* frame = resources.frame;
    auto* pkt = resources.pkt;
    if (!frame || !pkt) return result;

    if (!reuse) {
        session->path = path;
        fmt = avformat_alloc_context();
        if (!fmt) return result;
        fmt->interrupt_callback = {Interrupt::check, &interrupt};
        if (input) {
            session->reader = std::make_unique<Mp4RangeCache>(input, fmt->interrupt_callback);
            fmt->pb = session->reader->open();
            if (!fmt->pb) { if (missing) *missing = true; return result; }
            fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        }
        const char* url = web ? web->url.c_str() : path.c_str();
        std::string playlist;
        if (indexed) {
            double start = 0;
            playlist = web->index->playlistAt(timestampSec, start, true);
            if (playlist.empty()) return result;
            url = playlist.c_str();
        }
        AVDictionary* options = nullptr;
        if (web) {
            session->web = web;
            session->openedRoot = bool(input);
            session->headers = previewHeaders(web->headers);
            fmt->opaque = session.get();
            fmt->io_open = Session::openWeb;
            fmt->probesize = 1024 * 1024;
            fmt->max_analyze_duration = AV_TIME_BASE;
            fmt->max_streams = 64;
            av_dict_set(&options, "protocol_whitelist", hls ? "data,http,https,tcp,tls,httpproxy" :
                        "http,https,tcp,tls,httpproxy", 0);
            if (hls) av_dict_set(&options, "http_multiple", "0", 0);
            else av_dict_set(&options, "format_whitelist", web->dashManifest ? "dash,mov,matroska,mpegts" :
                             "mov,matroska,mpegts,flv,avi,asf,ogg", 0);
        }
        const int opened = avformat_open_input(&fmt, url, hls ? av_find_input_format("hls") : nullptr, &options);
        av_dict_free(&options);
        if (opened < 0) return result;
        if (avformat_find_stream_info(fmt, nullptr) < 0) return result;
        session->stream = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (session->stream < 0) return result;
    }
    const int vIdx = session->stream;
    AVStream* st = fmt->streams[vIdx];
    const auto mode = keyframeOnly_ ? PreviewDecoder::Mode::Keyframe : PreviewDecoder::Mode::Accurate;
    AVRational tb = st->time_base;
    // 0 基准归一化：用户的 timestampSec 是 0 基准，而帧 PTS / seek 走文件绝对时间轴，
    // 部分 MP4/MOV 的流 start_time 非 0，需加偏移后 seek、解码时再减回比较。
    double startOffset = (st->start_time != AV_NOPTS_VALUE) ? st->start_time * av_q2d(tb) : 0.0;

    const auto decodeTarget = [&](bool retry) {
        auto* ctx = reuse && !retry ? decoder.restart() : decoder.open(st->codecpar, mode);
        if (!ctx) return false;
        // 失败重试时，即使目标为 0 也要回到首包，且沿用原来的取消标记和截止时间。
        if ((!indexed && timestampSec > 0.0) || retry || reuse) {
            const auto target = static_cast<int64_t>(((indexed ? 0.0 : timestampSec) + startOffset) * AV_TIME_BASE);
            if (avformat_seek_file(fmt, -1, INT64_MIN, target, target, AVSEEK_FLAG_BACKWARD) < 0 &&
                (keyframeOnly_ || retry)) return false;
        }
        while (!Interrupt::check(&interrupt)) {
            av_packet_unref(pkt);
            const bool eof = av_read_frame(fmt, pkt) < 0;
            if (!eof && pkt->stream_index != vIdx) continue;
            // EOF 时排空延迟帧，短片和接近出点的预览也能取到最后一帧。
            if (avcodec_send_packet(ctx, eof ? nullptr : pkt) >= 0) {
                while (!Interrupt::check(&interrupt) && avcodec_receive_frame(ctx, frame) >= 0) {
                    const auto ts = frame->best_effort_timestamp != AV_NOPTS_VALUE
                        ? frame->best_effort_timestamp : frame->pts;
                    if (keyframeOnly_ || ts == AV_NOPTS_VALUE || ts * av_q2d(tb) - startOffset + 1e-6 >= timestampSec)
                        return PreviewDecoder::makeReadable(frame, result.hardwareDecoded);
                    av_frame_unref(frame);
                }
            }
            if (eof) break;
        }
        return false;
    };
    if (!decodeTarget(false)) {
        if (Interrupt::check(&interrupt) || !decoder.retrySoftware()) return result;
        av_frame_unref(frame);
        av_packet_unref(pkt);
        if (!decodeTarget(true)) return result;
    }
    if (Interrupt::check(&interrupt) || frame->width <= 0 || frame->height <= 0) return result;
    const double scale = std::min({1.0, double(kMaxPreviewW) / frame->width, double(kMaxPreviewH) / frame->height});
    const int outW = std::max(2, int(frame->width * scale) & ~1);
    const int outH = std::max(2, int(frame->height * scale) & ~1);
    sws = sws_getCachedContext(sws, frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                         outW, outH, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return result;
    result.rgba.resize(size_t(outW) * outH * 4 + AV_INPUT_BUFFER_PADDING_SIZE);
    uint8_t* dst[4] = {result.rgba.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {outW * 4, 0, 0, 0};
    if (sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, dstStride) != outH) return result;
    result.rgba.resize(size_t(outW) * outH * 4);
    result.width = outW;
    result.height = outH;
    if (session->reader && session->reader->missed()) return result;
    const bool seekable = hls ? !(fmt->ctx_flags & AVFMTCTX_UNSEEKABLE)
                              : fmt->pb && (fmt->pb->seekable & AVIO_SEEKABLE_NORMAL);
    if (reusable && seekable)
        reusable_ = std::move(session);
    result.hardwareFallback = hardwareRequested && !result.hardwareDecoded;
    result.ok = true;
    return result;
}

} // namespace FluxPlayer
