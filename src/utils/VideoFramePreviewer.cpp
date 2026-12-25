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

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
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
}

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
    uint64_t gen;
    std::string key = cacheKey(path, timestampSec);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        gen = generation_.fetch_add(1) + 1;
        hasPending_ = false;
        pending_.input.reset();
        done_.clear();
        PreviewFrame cached;
        if (cacheGet(key, cached)) {
            cached.generation = gen;
            done_.push_back(std::move(cached));
            return gen;
        }
        pending_ = {gen, path, timestampSec, std::move(input)};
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
    pending_.input.reset();
    done_.clear();
}

std::string VideoFramePreviewer::cacheKey(const std::string& path, double timestampSec) {
    long deci = std::lround(timestampSec * 10.0);  // 0.1s 粒度
    return path + "@" + std::to_string(deci);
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
        std::string path;
        double ts = 0.0;
        uint64_t gen = 0;
        std::shared_ptr<const Mp4CacheData> input;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return hasPending_ || !running_.load(); });
            if (!running_.load()) break;
            path = std::move(pending_.path);
            ts = pending_.timestamp;
            gen = pending_.id;
            input = std::move(pending_.input);
            hasPending_ = false;
        }

        PreviewFrame frame;
        try {
            // 优先使用共享块；只有缺块才回到原来的独立输入。不能混用两个 HTTP 响应的内容。
            bool missing = false;
            frame = decodeFrame(path, ts, gen, std::move(input), &missing);
            if (!frame.ok && missing && running_.load() && gen == generation_.load())
                frame = decodeFrame(path, ts, gen, nullptr, nullptr);
        } catch (...) {
            frame.generation = gen;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        try {
            if (frame.ok && gen == generation_.load()) cachePut(cacheKey(path, ts), frame);
            // 仅当仍是最新请求才入队。
            if (running_.load() && gen == generation_.load() && !hasPending_)
                done_.push_back(std::move(frame));
        } catch (...) {
            // 分配失败不允许逃出线程入口；清缓存以恢复 LRU 的一致性。
            cache_.clear(); lruOrder_.clear(); lruIter_.clear();
        }
    }
}

PreviewFrame VideoFramePreviewer::decodeFrame(const std::string& path, double timestampSec,
                                              uint64_t generation, std::shared_ptr<const Mp4CacheData> input,
                                              bool* missing) {
    PreviewFrame result;
    result.path = path;
    result.timestampSec = timestampSec;
    result.generation = generation;

    struct Interrupt {
        VideoFramePreviewer* owner;
        uint64_t id;
        std::chrono::steady_clock::time_point deadline;
        static int check(void* opaque) {
            const auto& self = *static_cast<Interrupt*>(opaque);
            return !self.owner->running_.load() || self.owner->generation_.load() != self.id ||
                   std::chrono::steady_clock::now() >= self.deadline;
        }
    } interrupt{this, generation, std::chrono::steady_clock::now() + std::chrono::seconds(10)};
    struct Resources {
        bool* missing = nullptr;
        std::unique_ptr<Mp4RangeCache> reader;
        AVFormatContext* fmt = nullptr;
        AVFrame* frame = nullptr;
        AVPacket* pkt = nullptr;
        SwsContext* sws = nullptr;
        ~Resources() {
            if (sws) sws_freeContext(sws);
            av_packet_free(&pkt);
            av_frame_free(&frame);
            avformat_close_input(&fmt);
            if (missing && reader) *missing = reader->missed();
        }
    } resources;
    resources.missing = missing;
    auto& fmt = resources.fmt;
    auto& frame = resources.frame;
    auto& pkt = resources.pkt;
    auto& sws = resources.sws;
    fmt = avformat_alloc_context();
    if (!fmt) return result;
    fmt->interrupt_callback = {Interrupt::check, &interrupt};
    if (input) {
        resources.reader = std::make_unique<Mp4RangeCache>(std::move(input), fmt->interrupt_callback);
        fmt->pb = resources.reader->open();
        if (!fmt->pb) return result;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return result;
    if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); return result; }

    int vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIdx < 0) { avformat_close_input(&fmt); return result; }

    AVStream* st = fmt->streams[vIdx];
    PreviewDecoder decoder;
    const auto mode = keyframeOnly_ ? PreviewDecoder::Mode::Keyframe : PreviewDecoder::Mode::Accurate;
    AVRational tb = st->time_base;
    // 0 基准归一化：用户的 timestampSec 是 0 基准，而帧 PTS / seek 走文件绝对时间轴，
    // 部分 MP4/MOV 的流 start_time 非 0，需加偏移后 seek、解码时再减回比较。
    double startOffset = (st->start_time != AV_NOPTS_VALUE) ? st->start_time * av_q2d(tb) : 0.0;

    frame = av_frame_alloc();
    pkt = av_packet_alloc();
    if (!frame || !pkt) return result;

    const auto decodeTarget = [&](bool retry) {
        auto* ctx = decoder.open(st->codecpar, mode);
        if (!ctx) return false;
        // 失败重试时，即使目标为 0 也要回到首包，且沿用原来的取消标记和截止时间。
        if (timestampSec > 0.0 || retry) {
            const auto target = static_cast<int64_t>((timestampSec + startOffset) * AV_TIME_BASE);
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
    sws = sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                         outW, outH, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return result;
    result.rgba.resize(size_t(outW) * outH * 4 + AV_INPUT_BUFFER_PADDING_SIZE);
    uint8_t* dst[4] = {result.rgba.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {outW * 4, 0, 0, 0};
    if (sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, dstStride) != outH) return result;
    result.rgba.resize(size_t(outW) * outH * 4);
    result.width = outW;
    result.height = outH;
    result.ok = true;
    return result;
}

} // namespace FluxPlayer
