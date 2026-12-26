/**
 * Demuxer.cpp - 媒体文件解复用器实现
 *
 * 功能：打开媒体文件，分离音视频流，读取数据包
 * 使用 FFmpeg 的 libavformat 库
 */

#include "FluxPlayer/decoder/Demuxer.h"
#include "FluxPlayer/utils/HlsStreamResolver.h"
#include "FluxPlayer/core/HlsSeekDeadline.h"
#include "Mp4RangeCache.h"
#include "HlsFragmentSeek.h"
#include "../core/DashPacketSource.h"
#include "FluxPlayer/utils/DashMerger.h"
extern "C" {
#include <libavutil/avstring.h>
#include <libavutil/opt.h>
#include <libavutil/base64.h>
#include <libavcodec/codec_desc.h>
}
#include "FluxPlayer/utils/FrameRateUtils.h"
#include "FluxPlayer/utils/StreamUtils.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/PathUtils.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/core/TimeUtils.h"
#include <cerrno>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#endif

namespace FluxPlayer {

namespace {
constexpr int kOpenTimeoutSeconds = 15;
constexpr int kProbeTimeoutSeconds = 10;
// RTMP 握手后的实时探测受关键帧间隔与网络抖动影响，独立于普通输入预算。
constexpr int kRtmpProbeTimeoutSeconds = 30;
constexpr int kReadTimeoutSeconds = 10;
constexpr int kSeekTimeoutSeconds = 8;
constexpr int64_t kSeekReadGraceNs = 80'000'000;
constexpr int64_t kSeekReadGracePending = -1;
constexpr int64_t kSeekReadInterrupted = -2;

// Observe only the synchronous top-level playlist read. Keep the protocol
// opaque pointer untouched: FFmpeg uses it for redirects, cookies and seeks.
struct ManifestCapture {
    static inline thread_local ManifestCapture* active = nullptr;
    AVIOContext* io;
    decltype(AVIOContext::read_packet) original;
    ManifestCapture* previous;
    std::string& bytes;
    bool valid = true;
    bool checkedMap = false;
    double duration = 0;
    decltype(AVFormatContext::io_open) defaultOpen = nullptr;

    ManifestCapture(AVIOContext* input, std::string& output)
        : io(input), original(input->read_packet), previous(active), bytes(output) {
        active = this;
        io->read_packet = capture;
    }
    ~ManifestCapture() {
        io->read_packet = original;
        active = previous;
        if (!valid || io->error || io->pos != static_cast<int64_t>(bytes.size())) bytes.clear();
    }
    static int capture(void* opaque, uint8_t* buffer, int size) {
        auto* self = active;
        if (!self || self->io->opaque != opaque) return AVERROR(EIO);
        const int n = self->original(opaque, buffer, size);
        if (n > 0 && self->valid) {
            if (self->bytes.size() + n > 1024 * 1024) self->valid = false;
            else self->bytes.append(reinterpret_cast<const char*>(buffer), n);
        }
        return n;
    }
};

// Present a shortened, self-contained fragment to the existing HLS demuxer.
// The original HTTP AVIO remains responsible for the range and cancellation.
struct FragmentInput {
    AVIOContext* media = nullptr;
    HlsFragmentSeek::Bytes header;
    size_t pos = 0;
    static int read(void* opaque, uint8_t* out, int n) {
        auto& view = *static_cast<FragmentInput*>(opaque);
        if (view.pos < view.header.size()) {
            const int count = std::min(n, static_cast<int>(view.header.size() - view.pos));
            std::memcpy(out, view.header.data() + view.pos, count);
            view.pos += count;
            return count;
        }
        return avio_read_partial(view.media, out, n);
    }
    static int close(AVFormatContext* ctx, AVIOContext* io) {
        if (io->read_packet != read) return avio_closep(&io);
        auto* view = static_cast<FragmentInput*>(io->opaque);
        avio_closep(&view->media);
        delete view;
        av_freep(&io->buffer);
        avio_context_free(&io);
        if (ctx->priv_data) av_opt_set_int(ctx->priv_data, "http_persistent", 1, 0);
        return 0;
    }
    static int prepare(AVFormatContext* ctx, AVIOContext** io, double target, int videoScale, int audioScale) {
        AVIOContext* source = *io;
        if (!(source->seekable & AVIO_SEEKABLE_NORMAL)) return 0;
        const auto size = avio_size(source);
        if (size < 2 * 1024 * 1024 || size > INT32_MAX) return 0;
        auto fallback = [&]() {
            if (avio_seek(source, 0, SEEK_SET) == 0) return 0;
            avio_closep(io);
            return AVERROR(EIO);
        };
        auto view = std::make_unique<FragmentInput>();
        auto& head = view->header;
        head.resize(8);
        if (avio_read(source, head.data(), 8) != 8 || std::memcmp(head.data() + 4, "moof", 4)) return fallback();
        const auto length = AV_RB32(head.data());
        if (length < 24 || length > 128 * 1024 - 8) return fallback();
        head.resize(length + 8);
        if (avio_read(source, head.data() + 8, length) != int(length)) return fallback();
        const uint32_t start = HlsFragmentSeek::trim(head, size, target, videoScale, audioScale);
        if (start < head.size() + 1536 * 1024) return fallback();
        const auto seekStart = steadyNowNs();
        if (avio_seek(source, start, SEEK_SET) != start || avio_size(source) != size) {
            LOG_WARN("HLS fragment range rejected; replaying full segment");
            return fallback();
        }
        auto* buf = static_cast<uint8_t*>(av_malloc(32768));
        if (!buf) return fallback();
        auto* wrapped = avio_alloc_context(buf, 32768, 0, view.get(), read, nullptr, nullptr);
        if (!wrapped || av_opt_set_int(ctx->priv_data, "http_persistent", 0, 0) < 0) {
            av_free(buf);
            avio_context_free(&wrapped);
            return fallback();
        }
        view->media = source;
        *io = wrapped;
        ctx->io_close2 = close;
        LOG_INFO("HLS keyframe seek: segmentBytes=" + std::to_string(size) +
                 " skippedBytes=" + std::to_string(start - head.size()) +
                 " rangeMs=" + std::to_string((steadyNowNs() - seekStart) / 1000000));
        view.release();
        return 0;
    }
};

bool isPipeInput(const std::string& filename) {
    return filename.rfind("pipe:", 0) == 0 ||
           filename.rfind("\\\\.\\pipe\\", 0) == 0;
}

// 判断 avformat_open_input 后是否已无需 find_stream_info。
// 仅当所有音视频流的 codecpar 关键字段就绪才跳过；否则回退到正常探测，保证健壮。
bool streamInfoReady(AVFormatContext* ctx) {
    if (!ctx) {
        return false;
    }
    bool sawAV = false;
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        AVCodecParameters* cp = ctx->streams[i]->codecpar;
        if (cp->codec_type == AVMEDIA_TYPE_VIDEO) {
            if (cp->codec_id == AV_CODEC_ID_NONE || cp->width <= 0 || cp->height <= 0) return false;
            sawAV = true;
        } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            if (cp->codec_id == AV_CODEC_ID_NONE || cp->sample_rate <= 0) return false;
            sawAV = true;
        }
    }
    return sawAV;
}
}  // namespace

Demuxer::Demuxer(const std::atomic<bool>* externalStop)
    : externalStop_(externalStop)
    , m_formatCtx(nullptr)
    , m_videoStreamIndex(-1)
    , m_audioStreamIndex(-1)
    , m_subtitleStreamIndex(-1) {
    LOG_DEBUG("Demuxer constructor called");
}

Demuxer::~Demuxer() {
    LOG_DEBUG("Demuxer destructor called");
    close();
}

bool Demuxer::isCancelled() const {
    const auto* stop = externalStop_.load(std::memory_order_acquire);
    return cancelled_.load(std::memory_order_acquire) ||
        (stop && stop->load(std::memory_order_acquire));
}

bool Demuxer::isSuperseded() const {
    const auto* generation = seekGeneration_.load(std::memory_order_acquire);
    return generation && generation->load(std::memory_order_acquire) !=
        expectedSeekGeneration_.load(std::memory_order_acquire);
}

bool Demuxer::isControlWake() const {
    const auto* wake = controlWake_.load(std::memory_order_acquire);
    return wake && wake->load(std::memory_order_acquire);
}

int Demuxer::interruptCallback(void* opaque) {
    auto* self = static_cast<Demuxer*>(opaque);
    if (self->rangeCache_) {
        const int background = self->rangeCache_->backgroundInterrupt();
        if (background >= 0) return background || self->isCancelled();
    }
    const int64_t deadline = self->deadlineNs_.load(std::memory_order_acquire);
    // 录制 Stop 只在读包边界取走请求，不能中断协议分块读取后假定可续读。
    const auto now = steadyNowNs();
    if (self->isCancelled() || (deadline != 0 && now >= deadline)) {
        self->seekReadGraceNs_.store(kSeekReadInterrupted);
        return 1;
    }
    if (!self->isSuperseded()) return 0;
    auto grace = self->seekReadGraceNs_.load();
    if (grace == kSeekReadGracePending) {
        // HLS 嵌套 AVIO 被中断后通常要重开整路。给当前读包短暂机会自然结束，
        // 但不等待下一包，也不延长 stop、读超时或已在执行的 seek。
        if (self->seekReadGraceNs_.compare_exchange_strong(grace, now + kSeekReadGraceNs))
            return 0;
    }
    if (grace > now) return 0;
    self->seekReadGraceNs_.store(kSeekReadInterrupted);
    return 1;
}

bool Demuxer::fullyCached() const {
    return rangeCache_ && rangeCache_->complete();
}

std::shared_ptr<const Mp4CacheData> Demuxer::cachedInput() const {
    return rangeCache_ ? rangeCache_->sharedData() : nullptr;
}

void Demuxer::prefetchIdle(const std::atomic<uint64_t>& generation, uint64_t expected, bool sequential) {
    if (!rangeCache_ || !m_formatCtx || m_formatCtx->duration <= 0 ||
        m_formatCtx->duration > 120 * AV_TIME_BASE || fullyCached() || isCancelled()) return;
    if (generation.load() == expected) rangeCache_->prefetch(sequential);
}

bool Demuxer::beginIo(int timeoutSeconds) {
    deadlineNs_ = HlsSeekDeadline::limit(steadyNowNs() + static_cast<int64_t>(timeoutSeconds) * 1'000'000'000);
    lastIoResult_ = isCancelled() ? IoResult::Cancelled :
        (isSuperseded() ? IoResult::Superseded :
         (isControlWake() ? IoResult::ControlWake : IoResult::Ok));
    if (lastIoResult_ == IoResult::Ok && HlsSeekDeadline::expired()) lastIoResult_ = IoResult::TimedOut;
    return lastIoResult_ == IoResult::Ok;
}

int Demuxer::finishIo(int result) {
    // 取消优先于底层 EOF/错误；超时与用户取消必须分开，不能误进 EOF 停泊。
    if (isCancelled()) {
        lastIoResult_ = IoResult::Cancelled;
        result = AVERROR_EXIT;
    } else if (isSuperseded()) {
        lastIoResult_ = IoResult::Superseded;
        result = AVERROR_EXIT;
    } else if (result < 0 && ((deadlineNs_ != 0 && steadyNowNs() >= deadlineNs_) ||
                              result == AVERROR(ETIMEDOUT))) {
        // find_stream_info 可在中断后用已收集的流参数成功返回；不能仅因墙钟超时
        // 推翻 FFmpeg 的成功结果。用户取消/代际失效仍由上方分支无条件拒绝。
        lastIoResult_ = IoResult::TimedOut;
        result = AVERROR(ETIMEDOUT);
    } else if (result == AVERROR_EOF) lastIoResult_ = IoResult::EndOfFile;
    else if (result == AVERROR(EAGAIN)) lastIoResult_ = IoResult::Again;
    else lastIoResult_ = result < 0 ? IoResult::Error : IoResult::Ok;
    deadlineNs_ = 0;
    return result;
}

int Demuxer::readPipe(void* opaque, uint8_t* buffer, int size) {
    auto* self = static_cast<Demuxer*>(opaque);
    while (!interruptCallback(self)) {
#ifdef _WIN32
        // Windows 在服务端关闭/断开时可能返回不同错误码；两次调用均可能遇到。
        // 此处只描述传输结束，DASH 生产端是否成功由 DemuxWorker 另外核对。
        const auto pipeResult = [](DWORD error) {
            return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED ||
                   error == ERROR_NO_DATA ? AVERROR_EOF : AVERROR(EIO);
        };
        DWORD available = 0;
        if (!PeekNamedPipe(self->pipeHandle_, nullptr, 0, nullptr, &available, nullptr))
            return pipeResult(GetLastError());
        if (!available) { Sleep(10); continue; }
        DWORD received = 0;
        if (!ReadFile(self->pipeHandle_, buffer, std::min<DWORD>(available, size), &received, nullptr))
            return pipeResult(GetLastError());
        return received ? static_cast<int>(received) : AVERROR_EOF;
#else
        pollfd fd{self->pipeFd_, POLLIN, 0};
        const int ready = poll(&fd, 1, 10);
        if (ready < 0) { if (errno == EINTR) continue; return AVERROR(errno); }
        if (!ready) continue;
        const auto received = ::read(self->pipeFd_, buffer, size);
        if (received > 0) return static_cast<int>(received);
        if (!received) return AVERROR_EOF;
        if (errno != EAGAIN && errno != EINTR) return AVERROR(errno);
#endif
    }
    return AVERROR_EXIT;
}

bool Demuxer::preparePipeInput(const std::string& filename) {
    if (!isPipeInput(filename)) return true;
#ifdef _WIN32
    pipeHandle_ = CreateFileA(filename.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipeHandle_ == INVALID_HANDLE_VALUE) { pipeHandle_ = nullptr; return false; }
#else
    try { pipeFd_ = std::stoi(filename.substr(5)); }
    catch (...) { return false; }
    const int flags = fcntl(pipeFd_, F_GETFL, 0);
    if (flags < 0 || fcntl(pipeFd_, F_SETFL, flags | O_NONBLOCK) < 0) return false;
#endif
    constexpr int kPipeBufferBytes = 32768;
    auto* buffer = static_cast<unsigned char*>(av_malloc(kPipeBufferBytes));
    if (!buffer) return false;
    pipeIo_ = avio_alloc_context(buffer, kPipeBufferBytes, 0, this, readPipe, nullptr, nullptr);
    if (!pipeIo_) { av_free(buffer); return false; }
    m_formatCtx->pb = pipeIo_;
    m_formatCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
    return true;
}

bool Demuxer::prepareInput() {
    // 仅 I/O 所属线程调用；重试时释放旧上下文，但保留取消意图。
    close();
    if (!beginIo(kOpenTimeoutSeconds)) return false;
    m_formatCtx = avformat_alloc_context();
    if (!m_formatCtx) { finishIo(AVERROR(ENOMEM)); return false; }
    m_formatCtx->interrupt_callback = {interruptCallback, this};
    return true;
}

/**
 * 打开媒体文件并解析流信息
 * @param filename 媒体文件路径或网络流 URL
 * @return 成功返回 true，失败返回 false
 */
bool Demuxer::open(const std::string& filename) {
    return open(filename, "", 0.0);
}

int Demuxer::openIndexedHlsUrl(AVFormatContext* format, AVIOContext** io,
                               const char* url, int flags, AVDictionary** options) {
    auto* self = static_cast<Demuxer*>(format->opaque);
    if (!FluxPlayer::isHttpUrl(url))
        return avio_open2(io, url, flags, &format->interrupt_callback, options);
    auto cache = self->indexedHlsInitCache_;
    const bool cacheable = cache && cache->url == url && flags == AVIO_FLAG_READ;
    if (cacheable && !cache->dataUrl.empty()) {
        const int cached = avio_open2(io, cache->dataUrl.c_str(), flags, &format->interrupt_callback, nullptr);
        if (cached >= 0) return cached;
        cache->dataUrl.clear();
    }
    AVDictionary* local = nullptr;
    AVDictionary** opts = options ? options : &local;
    if (!self->indexedHlsHeaders_.empty())
        av_dict_set(opts, "headers", self->indexedHlsHeaders_.c_str(), AV_DICT_DONT_OVERWRITE);
    if (!self->indexedHlsCookies_.empty())
        av_dict_set(opts, "cookies", self->indexedHlsCookies_.c_str(), AV_DICT_DONT_OVERWRITE);
    av_dict_set(opts, "http_proxy", self->indexedHlsProxy_.c_str(), 0);
    // Keep each media fragment on a single response. Matching bytes at
    // one boundary cannot establish the identity of the remaining payload.
    const int result = avio_open2(io, url, flags, &format->interrupt_callback, opts);
    av_dict_free(&local);
    if (!cacheable && self->fragmentTarget_ >= 0 && flags == AVIO_FLAG_READ) {
        const double target = self->fragmentTarget_;
        self->fragmentTarget_ = -1;
        if (result >= 0) {
            const auto prepared = FragmentInput::prepare(format, io, target,
                self->fragmentVideoScale_, self->fragmentAudioScale_);
            self->usedFragmentSeek_ = prepared >= 0 && *io && (*io)->read_packet == FragmentInput::read;
            return prepared;
        }
    }
    if (result < 0 || !cacheable) return result;

    // A verified single-map VOD uses the same small, unencrypted init segment
    // for every target. Cache only a complete response within the FFmpeg
    // initialization section limit; normal media requests remain streaming.
    constexpr int64_t maxInitBytes = 1024 * 1024;
    const int64_t size = avio_size(*io);
    if (size <= 0 || size > maxInitBytes) return result;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    const int count = avio_read(*io, bytes.data(), static_cast<int>(size));
    if (count != size) {
        avio_closep(io);
        return count < 0 ? count : AVERROR(EIO);
    }
    std::string encoded(AV_BASE64_SIZE(bytes.size()), '\0');
    if (!av_base64_encode(encoded.data(), static_cast<int>(encoded.size()), bytes.data(), count)) {
        avio_closep(io);
        return AVERROR_INVALIDDATA;
    }
    encoded.resize(std::char_traits<char>::length(encoded.c_str()));
    const std::string dataUrl = "data:video/mp4;base64," + encoded;
    AVIOContext* cachedIo = nullptr;
    const int cached = avio_open2(&cachedIo, dataUrl.c_str(), flags, &format->interrupt_callback, nullptr);
    if (cached < 0) {
        avio_closep(io);
        return cached;
    }
    avio_closep(io);
    *io = cachedIo;
    cache->dataUrl = dataUrl;
    LOG_INFO("HLS indexed init cached: bytes=" + std::to_string(size));
    return 0;
}

bool Demuxer::openInternal(const std::string& filename,
                           const std::string& httpHeaders,
                           double knownDuration,
                           bool useConfiguredProxy,
                           const std::string& httpCookies,
                           CctvProtectionMode cctvProtection,
                           bool fastHlsSeekProbe, TrackSelection overrides) {
    if (!prepareInput()) return false;
    if (!preparePipeInput(filename)) { close(); return false; }
    const bool inlineHls = filename.rfind("data:application/vnd.apple.mpegurl;base64,", 0) == 0;
    usedFragmentSeek_ = false;
    const int64_t indexedDeadline = inlineHls && fastHlsSeekProbe ? HlsSeekDeadline::limit(steadyNowNs() + 8'000'000'000) : 0;
    if (indexedDeadline) deadlineNs_.store(indexedDeadline, std::memory_order_release);
    AVDictionary* options = configureNetworkOptions(filename, useConfiguredProxy);
    if (fastHlsSeekProbe) {
        av_dict_set(&options, "probesize", "262144", 0);
        av_dict_set(&options, "analyzeduration", "500000", 0);
        // Avoid opening the following segment just to obtain stream parameters.
        if (inlineHls) av_dict_set(&options, "http_multiple", "0", 0);
    }
    if (inlineHls)
        av_dict_set(&options,"protocol_whitelist","data,http,https,tcp,tls,crypto,httpproxy",0);
    const AVInputFormat* inputFormat = nullptr;
    if (inlineHls && fastHlsSeekProbe) {
        inputFormat = av_find_input_format("hls");
        indexedHlsHeaders_ = httpHeaders;
        indexedHlsCookies_ = httpCookies;
        const auto& cfg = Config::getInstance().get();
        indexedHlsProxy_ = useConfiguredProxy && cfg.proxyEnabled ? cfg.httpProxy : "";
        m_formatCtx->opaque = this;
        m_formatCtx->io_open = openIndexedHlsUrl;
    }
    if (!httpHeaders.empty()) av_dict_set(&options, "headers", httpHeaders.c_str(), 0);
    if (!httpCookies.empty()) av_dict_set(&options, "cookies", httpCookies.c_str(), 0);

    const auto pathEnd = filename.find_first_of("?#");
    const auto end = pathEnd == std::string::npos ? filename.size() : pathEnd;
    int ret = 0;
    if (isHttpUrl(filename) && end >= 4 && av_strncasecmp(filename.c_str() + end - 4, ".mp4", 4) == 0) {
        ret = avio_open2(&httpSource_, filename.c_str(), AVIO_FLAG_READ, &m_formatCtx->interrupt_callback, &options);
        if (ret >= 0) {
            rangeCache_ = std::make_unique<Mp4RangeCache>(httpSource_);
            m_formatCtx->pb = rangeCache_->open();
            m_formatCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
        }
    }
    if (isHttpUrl(filename) && end >= 5 && av_strncasecmp(filename.c_str() + end - 5, ".m3u8", 5) == 0) {
        // Read the playlist with a normal GET. An open-ended byte range
        // can return only a prefix of a VOD manifest on some CDNs.
        av_dict_set(&options, "seekable", "0", 0);
        // Retain the first response across AVIO refills. A later GET may
        // describe a different window, even for exactly the same URL.
        ret = avio_open2(&httpSource_, filename.c_str(), AVIO_FLAG_READ,
                         &m_formatCtx->interrupt_callback, &options);
        if (ret >= 0) {
            m_formatCtx->pb = httpSource_;
            openingPlaylistUrl_ = HlsStreamResolver::effectiveUrl(httpSource_, filename);
            m_formatCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
            ManifestCapture capture(httpSource_, openingPlaylist_);
            capture.duration = knownDuration;
            capture.defaultOpen = m_formatCtx->io_open;
            auto* previousOpaque = m_formatCtx->opaque;
            indexedHlsInitCache_.reset();
            if (knownDuration > 0 && cctvProtection == CctvProtectionMode::None) {
                const auto& cfg = Config::getInstance().get();
                indexedHlsProxy_ = useConfiguredProxy && cfg.proxyEnabled ? cfg.httpProxy : "";
                m_formatCtx->opaque = this;
                // At the first child open the parent playlist has been read.
                // Cache only its validated single init map; leave all other
                // child requests, including redirects, on the native path.
                m_formatCtx->io_open = [](AVFormatContext* ctx, AVIOContext** pb,
                                         const char* url, int flags, AVDictionary** opts) {
                    auto* current = ManifestCapture::active;
                    if (!current) return avio_open2(pb, url, flags, &ctx->interrupt_callback, opts);
                    auto* owner = static_cast<Demuxer*>(ctx->opaque);
                    if (!current->checkedMap && current->valid && ctx->url && owner) {
                        current->checkedMap = true;
                        auto index = HlsSeekIndex::parse(current->bytes, ctx->url, current->duration,
                                                         owner->openingPlaylistUrl_);
                        owner->indexedHlsInitCache_ = std::move(index.initCache);
                        if (owner->indexedHlsInitCache_ && owner->indexedHlsInitCache_->url == url)
                            return openIndexedHlsUrl(ctx, pb, url, flags, opts);
                    }
                    return current->defaultOpen(ctx, pb, url, flags, opts);
                };
            }
            ret = avformat_open_input(&m_formatCtx, filename.c_str(), inputFormat, &options);
            if (m_formatCtx) {
                m_formatCtx->io_open = capture.defaultOpen;
                m_formatCtx->opaque = previousOpaque;
            }
        }
    } else if (ret >= 0) {
        ret = avformat_open_input(&m_formatCtx, filename.c_str(), inputFormat, &options);
    }
    ret = finishIo(ret);
    av_dict_free(&options);
    if (ret < 0) {
        char errBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, errBuf, sizeof(errBuf));
        LOG_WARN("Failed to open " + (inlineHls ? "inline HLS playlist" : filename) + " - " + std::string(errBuf));
        close();
        return false;
    }

    // For extensionless inputs, fall back to a complete in-buffer response.
    // Never rewind a network stream or use a sliding buffer as a full playlist.
    if (!inlineHls && isHttpUrl(filename) && m_formatCtx->iformat &&
        std::string(m_formatCtx->iformat->name) == "hls") {
        auto* pb = m_formatCtx->pb;
        if (openingPlaylistUrl_.empty()) openingPlaylistUrl_ = HlsStreamResolver::effectiveUrl(pb, filename);
        if (openingPlaylist_.empty() && pb && pb->buffer && !pb->error && pb->pos > 0 && pb->pos <= 1024 * 1024 &&
            pb->pos == pb->buf_end - pb->buffer && pb->buf_ptr == pb->buf_end)
            openingPlaylist_.assign(reinterpret_cast<const char*>(pb->buffer), pb->pos);
        LOG_INFO("HLS open: manifestBytes=" + std::to_string(openingPlaylist_.size()) +
                 " seekable=" + std::to_string(!(m_formatCtx->ctx_flags & AVFMTCTX_UNSEEKABLE)) +
                 " detectedDurationUs=" + std::to_string(m_formatCtx->duration) +
                 " expectedSeconds=" + std::to_string(knownDuration));
    }
    const bool indexedReady = inlineHls && fastHlsSeekProbe && streamInfoReady(m_formatCtx);
    if (!indexedReady && !(isPipeInput(filename) && streamInfoReady(m_formatCtx))) {
        const int64_t probeStartNs = steadyNowNs();
        const int probeTimeout = FluxPlayer::isRtmpUrl(filename)
            ? kRtmpProbeTimeoutSeconds : kProbeTimeoutSeconds;
        const bool canProbe = beginIo(probeTimeout);
        if (indexedDeadline) deadlineNs_.store(indexedDeadline, std::memory_order_release);
        const int probeResult = canProbe
            ? avformat_find_stream_info(m_formatCtx, nullptr) : AVERROR_EXIT;
        const bool probeDeadlineReached = deadlineNs_.load() != 0 &&
            steadyNowNs() >= deadlineNs_.load();
        ret = finishIo(probeResult);
        if (ret >= 0 && probeDeadlineReached && m_formatCtx->pb) {
            // 探测可在中断后返回成功，但 AVIO 仍保留该次中断的错误/EOF。
            // 仅对成功且触及本次截止时间的探测复位，不掩盖正常读包错误。
            m_formatCtx->pb->error = 0;
            m_formatCtx->pb->eof_reached = 0;
        }
        LOG_INFO("Stream probe: ffmpeg=" + std::to_string(probeResult) +
                 ", result=" + std::to_string(ret) + ", elapsedMs=" +
                 std::to_string((steadyNowNs() - probeStartNs) / 1'000'000));
        if (ret < 0) {
            char errBuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errBuf, sizeof(errBuf));
            LOG_WARN("Failed to find stream information: " + (inlineHls ? "inline HLS playlist" : filename) + " - " + errBuf);
            close();
            return false;
        }
    }
    if (inlineHls && fastHlsSeekProbe && m_formatCtx->iformat &&
        std::string(m_formatCtx->iformat->name) == "hls") {
        hlsPreviousHttpMultiple_ = -1;
        hlsPrefetchSuspended_ = true;
    }
    if (knownDuration > 0.0)
        m_formatCtx->duration = static_cast<int64_t>(knownDuration * AV_TIME_BASE);
    if (!findStreams(overrides, filename)) {
        close();
        return false;
    }
#if LIBAVFORMAT_VERSION_MAJOR >= 59
    if (rangeCache_ && rangeCache_->sharedData() && getVideoStreamIndex() >= 0) {
        auto* video = m_formatCtx->streams[getVideoStreamIndex()];
        const int count = avformat_index_get_entries_count(video);
        const double scale = av_q2d(video->time_base);
        const double base = video->start_time == AV_NOPTS_VALUE ? 0.0 : double(video->start_time);
        // 仅索引有界、顺序明确的样本；不完整的末样本不外推。
        for (int i = 0; count <= 250000 && i + 1 < count; ++i) {
            const auto* a = avformat_index_get_entry(video, i);
            const auto* b = avformat_index_get_entry(video, i + 1);
            if (!a || !b || a->timestamp == AV_NOPTS_VALUE || b->timestamp == AV_NOPTS_VALUE ||
                !rangeCache_->addSample(a->pos, a->size, (a->timestamp - base) * scale,
                    (b->timestamp - base) * scale, a->flags & AVINDEX_KEYFRAME)) break;
        }
    }
#endif
    if (isNetworkUrl(filename) || inlineHls) {
        // HLS reads child segments through private AVIO contexts. The parent
        // only sees the manifest, so report an explicitly estimated payload rate.
        const auto* format = m_formatCtx->iformat;
        const bool estimate = !m_formatCtx->pb || inlineHls ||
            (format && (std::strcmp(format->name, "hls") == 0 || std::strcmp(format->name, "dash") == 0));
        traffic_ = std::make_shared<PlaybackTraffic>(estimate);
        if (rangeCache_) rangeCache_->setTraffic(traffic_);
    }
    if (rangeCache_) rangeCache_->startWorker();
    if (cctvProtection == CctvProtectionMode::None)
        cctvProtection = H264NalTransformer::detect(filename);
    if (cctvProtection != CctvProtectionMode::None) {
        const auto* video = getVideoStream();
        if (!video || video->codecpar->codec_id != AV_CODEC_ID_H264) {
            LOG_ERROR("CCTV native processing supports H.264 only");
            close();
            return false;
        }
        cctvDecoder_ = std::make_unique<H264NalTransformer>(cctvProtection);
        // A master playlist can expose several bitrate variants. Only fetch the
        // selected A/V pair; unselected encrypted variants must not keep loading.
        for (unsigned i = 0; i < m_formatCtx->nb_streams; ++i)
            if (static_cast<int>(i) != m_videoStreamIndex && static_cast<int>(i) != m_audioStreamIndex &&
                static_cast<int>(i) != m_subtitleStreamIndex) m_formatCtx->streams[i]->discard = AVDISCARD_ALL;
        LOG_INFO("Demuxer: enabled native CCTV H.264 processing");
    }
    const auto& routeConfig = Config::getInstance().get();
    usedConfiguredProxy_ = useConfiguredProxy && routeConfig.proxyEnabled && !routeConfig.httpProxy.empty();
    logMediaInfo(inlineHls ? "inline HLS playlist" : filename);
    return true;
}

/**
 * 为网络流配置 FFmpeg 打开选项
 * 本地文件返回 nullptr，网络流按协议差异化设置重连、超时、缓冲等参数
 */
AVDictionary* Demuxer::configureNetworkOptions(const std::string& filename,
                                                bool useConfiguredProxy) const {
    const bool isPipe = isPipeInput(filename);
    const bool inlineHls = filename.rfind("data:application/vnd.apple.mpegurl;base64,", 0) == 0;
    const bool isHttp = FluxPlayer::isHttpUrl(filename) || inlineHls;
    const bool isRtsp = FluxPlayer::isRtspUrl(filename);
    const bool isRtmp = FluxPlayer::isRtmpUrl(filename);
    const bool isRtp  = FluxPlayer::isRtpUrl(filename);
    const bool isNetwork = FluxPlayer::isNetworkUrl(filename) || inlineHls;
    if (!isNetwork && !isPipe) {
        return nullptr;
    }

    AVDictionary* options = nullptr;

    // 外部管道输入不可寻址，限制探测量。
    if (isPipe) {
        // Windows 命名管道由 file 协议打开，必须显式禁止 seek，不能当作磁盘文件。
        av_dict_set(&options, "seekable", "0", 0);
        av_dict_set(&options, "probesize", "262144", 0);       // 256 KB（默认 5 MB）
        av_dict_set(&options, "analyzeduration", "500000", 0); // 500ms（默认 5s）
        LOG_DEBUG("Pipe options: fast probe (probesize=256KB, analyze=500ms)");
        return options;
    }

    LOG_INFO("Detected network stream, setting options");

    // 通用选项：减少缓冲延迟
    av_dict_set(&options, "max_delay", "500000", 0);

    // === HTTP/HLS 专用选项 ===
    // HLS 通过 HTTP 分片传输，断流重连至关重要
    if (isHttp) {
        // open 阶段由 Demuxer 自己执行“代理一次、直连一次”，不能让 FFmpeg 在故障代理上
        // 进行 0/1/3 秒指数重连；播放阶段 readPacket 的短断线仍由 reconnect 处理。
        av_dict_set(&options, "reconnect", "1", 0);
        av_dict_set(&options, "reconnect_streamed", "1", 0);
        av_dict_set(&options, "reconnect_delay_max", "0", 0);
        // 限制故障代理/网络单次 I/O 等待；超时后由 open() 立即切换直连，而不是卡住数十秒。
        av_dict_set(&options, "rw_timeout", "5000000", 0);
        // HTTP/HLS 流头部清晰，可缩小探测降低初始内存
        av_dict_set(&options, "probesize", "524288", 0);         // 512 KB（默认 5 MB）
        av_dict_set(&options, "analyzeduration", "2000000", 0);  // 2 秒（默认 5 秒）
        LOG_DEBUG("HTTP/HLS options: reconnect, probesize=512KB, analyzeduration=2s");
    }

    // === RTSP 专用选项 ===
    if (isRtsp) {
        av_dict_set(&options, "rtsp_transport", "tcp", 0);     // TCP 更稳定
        av_dict_set(&options, "stimeout", "5000000", 0);       // 连接超时 5 秒
        av_dict_set(&options, "buffer_size", "1048576", 0);    // 1MB 接收缓冲区，减少丢包
        // 起播加速：仅缩短探测期，不影响解码正确性。其他低延迟选项（low_delay/nobuffer/
        // reorder_queue_size=0）会引发 RTP 包乱序丢失或 H.265 重排失败导致灰屏，不可启用
        av_dict_set(&options, "probesize", "262144", 0);       // 256 KB（默认 5 MB）
        av_dict_set(&options, "analyzeduration", "500000", 0); // 500ms（默认 5s），起播节省 ~4.5s
        LOG_DEBUG("RTSP options: tcp, fast probe (probesize=256KB, analyze=500ms)");
    }

    // === 代理设置 ===
    const auto& cfg = Config::getInstance().get();
    if (useConfiguredProxy && cfg.proxyEnabled && !cfg.httpProxy.empty()) {
        // FFmpeg 的 http_proxy 仅适用于 HTTP/HTTPS（HLS/DASH 的底层请求也属于 HTTP）。
        if (isHttp) {
            av_dict_set(&options, "http_proxy", cfg.httpProxy.c_str(), 0);
            LOG_DEBUG("Proxy enabled: " + cfg.httpProxy);
        }
    }

    // === RTMP 专用选项 ===
    if (isRtmp) {
        av_dict_set(&options, "rtmp_live", "live", 0);  // 直播模式，禁用 seek
        LOG_DEBUG("RTMP options: rtmp_live=live");
    }

    // RTP/UDP 当前无需额外字典项，但显式记录分类结果，便于排查协议分流。
    if (isRtp) LOG_DEBUG("RTP/UDP input detected");

    return options;
}

static TrackInfo describeTrack(const AVStream& stream, int index) {
    const auto& params = *stream.codecpar;
    TrackInfo track;
    track.index = index;
    track.type = params.codec_type == AVMEDIA_TYPE_AUDIO ? TrackType::Audio : TrackType::Subtitle;
    track.codec = avcodec_get_name(params.codec_id);
    if (auto* language = av_dict_get(stream.metadata, "language", nullptr, 0))
        track.language = language->value;
    if (auto* title = av_dict_get(stream.metadata, "title", nullptr, 0))
        track.title = title->value;
    track.isDefault = (stream.disposition & AV_DISPOSITION_DEFAULT) != 0;
    track.forced = (stream.disposition & AV_DISPOSITION_FORCED) != 0;
    track.commentary = (stream.disposition & AV_DISPOSITION_COMMENT) != 0 ||
        av_stristr(track.title.c_str(), "commentary") || track.title.find("评论") != std::string::npos;
    track.supported = avcodec_find_decoder(params.codec_id) != nullptr;
    if (track.type == TrackType::Audio) {
#if LIBAVCODEC_VERSION_MAJOR >= 59
        track.channels = params.ch_layout.nb_channels;
#else
        track.channels = params.channels;
#endif
    } else {
        // 当前字幕渲染链只接收文本；图形字幕仍需列出供 UI 提示。
        const auto* descriptor = avcodec_descriptor_get(params.codec_id);
        track.supported = track.supported && descriptor && (descriptor->props & AV_CODEC_PROP_TEXT_SUB);
    }
    return track;
}

bool Demuxer::findStreams(TrackSelection overrides, const std::string& filename) {
    LOG_DEBUG("Searching for video and audio streams...");

    for (unsigned int i = 0; i < m_formatCtx->nb_streams; i++) {
        AVStream* stream = m_formatCtx->streams[i];

        // 检查流和编解码器参数是否有效
        if (!stream) {
            LOG_ERROR("Stream " + std::to_string(i) + " is nullptr");
            continue;
        }
        if (!stream->codecpar) {
            LOG_ERROR("Stream " + std::to_string(i) + " codecpar is nullptr");
            continue;
        }

        const AVMediaType codecType = stream->codecpar->codec_type;

        // 调试信息：打印每个流的类型
        LOG_DEBUG("Stream " + std::to_string(i) +
                  " - codecpar addr: " + std::to_string(reinterpret_cast<uintptr_t>(stream->codecpar)) +
                  ", codec_type: " + std::to_string(codecType) +
                  ", codec_id: " + std::to_string(stream->codecpar->codec_id) +
                  " (VIDEO=" + std::to_string(AVMEDIA_TYPE_VIDEO) +
                  ", AUDIO=" + std::to_string(AVMEDIA_TYPE_AUDIO) + ")");

        // 封面由 Player::loadCoverImage 单独读取，不是可播放的视频轨。
        if (m_videoStreamIndex == -1 && isPlayableVideoStream(stream)) {
            m_videoStreamIndex = i;
            LOG_INFO("Found video stream at index " + std::to_string(i) +
                    " - Codec: " + std::string(avcodec_get_name(stream->codecpar->codec_id)));
        } else if (codecType == AVMEDIA_TYPE_AUDIO || codecType == AVMEDIA_TYPE_SUBTITLE) {
            tracks_.push_back(describeTrack(*stream, static_cast<int>(i)));
        }
    }

    TrackSelection saved;
    if (overrides.audioIndex == kTrackAuto || overrides.subtitleIndex == kTrackAuto)
        saved = loadTrackPreferences(filename);
    const auto selected = selectTracks(tracks_, overrides, saved,
        Config::getInstance().read(&Config::Settings::uiLanguage));
    if (!selected) {
        LOG_WARN("Unavailable track selection: audio=" + std::to_string(overrides.audioIndex) +
                 ", subtitle=" + std::to_string(overrides.subtitleIndex));
        return false;
    }
    m_audioStreamIndex = selected->audioIndex;
    m_subtitleStreamIndex = selected->subtitleIndex;
    if (m_videoStreamIndex == -1 && m_audioStreamIndex == -1) {
        LOG_ERROR("No video or audio stream found in file");
        return false;
    }
    return true;
}

/**
 * 打印已打开媒体的概要信息（格式、时长、码率、分辨率、采样率等）
 */
void Demuxer::logMediaInfo(const std::string& filename) const {
    LOG_INFO("========== Media File Information ==========");
    LOG_INFO("File: " + filename);
    LOG_INFO("Format: " + std::string(m_formatCtx->iformat->long_name));
    LOG_INFO("Duration: " + std::to_string(getDuration() / 1000000.0) + " seconds");
    LOG_INFO("Bitrate: " + std::to_string(getBitrate() / 1000) + " kbps");
    if (m_videoStreamIndex != -1) {
        LOG_INFO("Video: " + std::to_string(getWidth()) + "x" + std::to_string(getHeight()) +
                " @ " + std::to_string(getFrameRate()) + " fps");
    }
    if (m_audioStreamIndex != -1) {
        AVCodecParameters* audioParams = getAudioCodecParams();
#if LIBAVCODEC_VERSION_MAJOR >= 59
        int channels = audioParams->ch_layout.nb_channels;
#else
        int channels = audioParams->channels;
#endif
        LOG_INFO("Audio: " + std::to_string(audioParams->sample_rate) + " Hz, " +
                std::to_string(channels) + " channels");
    }
    LOG_INFO("============================================");
}

/**
 * 关闭解复用器，释放资源
 */
void Demuxer::close() {
    openingPlaylist_.clear();
    openingPlaylistUrl_.clear();
    hlsPrefetchSuspended_ = false;
    for (auto* packet : primedPackets_) av_packet_free(&packet);
    primedPackets_.clear();
    if (rangeCache_) rangeCache_->stopWorker();
    cctvDecoder_.reset();
    // demuxer 的 read_close 仍可能访问 pb；先关闭格式上下文，再释放自定义 AVIO。
    // 此函数只由 I/O 所有者或其 join 后的线程调用，不用于跨线程解除阻塞。
    if (m_formatCtx) {
        LOG_DEBUG("Closing demuxer and releasing resources");
        if (dashPackets_) {
            avformat_free_context(m_formatCtx);
            m_formatCtx = nullptr;
        } else {
            avformat_close_input(&m_formatCtx);
        }
    }
    dashPackets_.reset();
#ifdef FLUX_SEEK_PROBE
    if (rangeCache_) LOG_INFO("MP4 cache hitBytes=" + std::to_string(rangeCache_->hits) +
        " fetchedBytes=" + std::to_string(rangeCache_->fetched) +
        " sourceMs=" + std::to_string(rangeCache_->ioNs / 1000000));
#endif
    rangeCache_.reset();
    traffic_.reset();
    if (httpSource_) avio_closep(&httpSource_);
    if (pipeIo_) {
        av_freep(&pipeIo_->buffer);
        avio_context_free(&pipeIo_);
    }
    closePipeReader();
    tracks_.clear();
    m_videoStreamIndex = -1;
    m_audioStreamIndex = -1;
    m_subtitleStreamIndex = -1;
}

void Demuxer::setDashPackets(std::shared_ptr<DashPacketSource> source) {
    dashPackets_ = std::move(source);
    if (dashPackets_ && m_formatCtx && m_formatCtx->duration > 0) dashPackets_->enableHistory();
}

void Demuxer::closePipeReader() {
#ifdef _WIN32
    if (pipeHandle_) { CloseHandle(static_cast<HANDLE>(pipeHandle_)); pipeHandle_ = nullptr; }
#else
    if (pipeFd_ >= 0) { ::close(pipeFd_); pipeFd_ = -1; }
#endif
}

/**
 * 从文件中读取一个数据包
 * @param packet 用于接收数据包的指针
 * @return 成功返回 true，失败或文件结束返回 false
 *
 * 注意：调用者需要在使用完 packet 后调用 av_packet_unref() 释放
 */
bool Demuxer::readPacket(AVPacket* packet, const std::atomic<uint64_t>* generation,
                         uint64_t expectedGeneration, const std::atomic<bool>* controlWake,
                         bool allowSeekReadGrace, bool seekPreroll, int64_t readDeadlineNs) {
    m_lastReadError = AVERROR(EINVAL);
    if (!m_formatCtx) {
        lastIoResult_ = isCancelled() ? IoResult::Cancelled : IoResult::Error;
        LOG_ERROR("Format context is null, cannot read packet");
        return false;
    }

    controlWake_.store(controlWake, std::memory_order_release);
    // 只有代际中断后的显式重定位可复用输入；录制 Stop 从不打断协议 I/O。
    if (m_formatCtx->pb && lastIoResult_ == IoResult::Superseded) {
        m_formatCtx->pb->error = 0;
        m_formatCtx->pb->eof_reached = 0;
    }
    // 可选请求代际覆盖本次读包：新 Seek 只中断旧 I/O，不关闭上下文。
    expectedSeekGeneration_.store(expectedGeneration, std::memory_order_release);
    seekGeneration_.store(generation, std::memory_order_release);
    int ret = AVERROR_EXIT;
    bool discardedCompletePacket = false;
    if (beginIo(kReadTimeoutSeconds)) {
        if (readDeadlineNs) deadlineNs_.store(std::min(deadlineNs_.load(), readDeadlineNs));
        // TS segment reads are incremental. Do not postpone their first packet
        // for speculative next-segment connection setup, and restore normal
        // prefetch immediately after alignment. fMP4 keeps normal prefetch.
        if (seekPreroll && !hlsPrefetchSuspended_ &&
            m_formatCtx->iformat && std::string(m_formatCtx->iformat->name) == "hls" &&
            av_opt_get_int(m_formatCtx->priv_data, "http_multiple", 0, &hlsPreviousHttpMultiple_) >= 0 &&
            av_opt_set_int(m_formatCtx->priv_data, "http_multiple", 0, 0) >= 0) {
            hlsPrefetchSuspended_ = true;
        } else if (!seekPreroll && hlsPrefetchSuspended_) {
            av_opt_set_int(m_formatCtx->priv_data, "http_multiple", hlsPreviousHttpMultiple_, 0);
            hlsPrefetchSuspended_ = false;
        }
        // MP4 分块读取也可能正在解包 TLS 记录，优先在包边界换代，最多等待 80ms。
        const bool graceAllowed = allowSeekReadGrace || rangeCache_ != nullptr;
        seekReadGraceNs_.store(graceAllowed ? kSeekReadGracePending : 0);
        int result = 0;
        if (dashPackets_) {
            result = dashPackets_->read(packet, [this] { return interruptCallback(this); });
        } else if (!primedPackets_.empty()) {
            auto* primed = primedPackets_.front();
            primedPackets_.pop_front();
            av_packet_move_ref(packet, primed);
            av_packet_free(&primed);
        } else {
            auto* io = m_formatCtx->pb;
            const bool direct = traffic_ && !traffic_->estimated && io && (!rangeCache_ || io == httpSource_);
            const int64_t before = direct ? io->bytes_read : 0;
            result = av_read_frame(m_formatCtx, packet);
            if (direct && m_formatCtx->pb == io) traffic_->add(io->bytes_read - before);
            if (traffic_ && traffic_->estimated && result >= 0) traffic_->add(packet->size);
        }
        const auto grace = seekReadGraceNs_.exchange(0);
        if (result >= 0 && graceAllowed && grace != kSeekReadInterrupted &&
            !isCancelled() && isSuperseded()) {
            // 包已正常读完，只有包过期，输入仍可定位。DemuxWorker 会优先处理挂起的 seek。
            lastIoResult_ = IoResult::Ok;
            discardedCompletePacket = true;
            LOG_DEBUG("Seek: discarded a completed read without interrupting the input");
        } else {
            ret = finishIo(result);
        }
    }
    controlWake_.store(nullptr, std::memory_order_release);
    seekGeneration_.store(nullptr, std::memory_order_release);
    deadlineNs_.store(0, std::memory_order_release);
    m_lastReadError = ret;
    if (ret < 0) {
        av_packet_unref(packet);
        if (discardedCompletePacket) return false;
        if (lastIoResult_ == IoResult::Cancelled || lastIoResult_ == IoResult::Superseded ||
            lastIoResult_ == IoResult::ControlWake) return false;
        if (ret == AVERROR_EOF) {
            LOG_DEBUG("End of file reached during packet reading");
        } else {
            char errBuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errBuf, sizeof(errBuf));
            LOG_ERROR("Failed to read packet: " + std::string(errBuf));
        }
        return false;
    }

    if (cctvDecoder_ && packet->stream_index == m_videoStreamIndex) {
        std::string processingError;
        if (!cctvDecoder_->process(packet, processingError)) {
            LOG_ERROR("H264NalTransformer: " + processingError);
            av_packet_unref(packet);
            m_lastReadError = AVERROR_INVALIDDATA;
            lastIoResult_ = IoResult::Error;
            return false;
        }
    }

    LOG_DEBUG("Read packet from stream " + std::to_string(packet->stream_index) +
             ", size: " + std::to_string(packet->size) + " bytes");
    return true;
}

AVStream* Demuxer::getVideoStream() const {
    if (!m_formatCtx || m_videoStreamIndex < 0) {
        return nullptr;
    }
    return m_formatCtx->streams[m_videoStreamIndex];
}

AVStream* Demuxer::getAudioStream() const {
    if (!m_formatCtx || m_audioStreamIndex < 0) {
        return nullptr;
    }
    return m_formatCtx->streams[m_audioStreamIndex];
}

AVCodecParameters* Demuxer::getVideoCodecParams() const {
    AVStream* stream = getVideoStream();
    return stream ? stream->codecpar : nullptr;
}

AVCodecParameters* Demuxer::getAudioCodecParams() const {
    AVStream* stream = getAudioStream();
    return stream ? stream->codecpar : nullptr;
}

AVStream* Demuxer::getSubtitleStream() const {
    if (!m_formatCtx || m_subtitleStreamIndex < 0) {
        return nullptr;
    }
    return m_formatCtx->streams[m_subtitleStreamIndex];
}

AVCodecParameters* Demuxer::getSubtitleCodecParams() const {
    AVStream* stream = getSubtitleStream();
    return stream ? stream->codecpar : nullptr;
}

int64_t Demuxer::getDuration() const {
    if (!m_formatCtx) {
        return 0;
    }
    return m_formatCtx->duration;
}

bool Demuxer::isLiveStream() const {
    if (!m_formatCtx) {
        return false;
    }
    // Live 判定必须区分“网络传输”与“实时内容”：HTTP MP4 虽是网络 URL，但拥有
    // 有限 duration，应按 VOD 允许 seek。RTSP/RTMP/RTP 则由协议本身提供强证据。
    const bool hasInvalidDuration = (m_formatCtx->duration == AV_NOPTS_VALUE ||
                                     m_formatCtx->duration <= 0);
    const char* formatName = m_formatCtx->iformat ? m_formatCtx->iformat->name : "";
    const std::string format(formatName);
    const bool realtimeFormat = format.find("rtsp") != std::string::npos ||
                                format.find("rtp") != std::string::npos;
    const char* rawUrl = m_formatCtx->url ? m_formatCtx->url : "";
    const std::string url(rawUrl);
    const bool realtimeProtocol = FluxPlayer::isRealtimeProtocolUrl(url);

    // HTTP/HLS/DASH 仅在 duration 无效时按 Live；普通有限时长 MP4/MOV 永远是 VOD。
    return realtimeProtocol || realtimeFormat || hasInvalidDuration;
}

int Demuxer::getWidth() const {
    AVCodecParameters* params = getVideoCodecParams();
    return params ? params->width : 0;
}

int Demuxer::getHeight() const {
    AVCodecParameters* params = getVideoCodecParams();
    return params ? params->height : 0;
}

double Demuxer::getFrameRate() const {
    // 优先码流声明的 r_frame_rate（avg_frame_rate 是探测估算，对 FLV/RTMP 等
    // 不声明帧率的容器常偏差整数倍，实测有 15fps 被估成 30fps 的案例）。
    return FluxPlayer::selectFrameRate(getVideoStream());
}

int Demuxer::getBitrate() const {
    if (!m_formatCtx) {
        return 0;
    }
    return m_formatCtx->bit_rate;
}

/**
 * 跳转到指定时间戳位置
 * @param timestamp 目标时间戳（微秒）
 * @return 成功返回 true，失败返回 false
 *
 * 注意：跳转后需要刷新解码器缓冲区（调用 decoder.flush()）
 */
bool Demuxer::seek(int64_t timestamp, const std::atomic<uint64_t>* generation,
                   uint64_t expectedGeneration) {
    // openDash 只复制轨道元数据，没有可供 avformat_seek_file 调用的输入格式。
    if (!m_formatCtx || !m_formatCtx->iformat || dashPackets_) {
        LOG_ERROR("Cannot seek: no native demuxer input");
        return false;
    }
    for (auto* packet : primedPackets_) av_packet_free(&packet);
    primedPackets_.clear();

#ifdef FLUX_SEEK_PROBE
    if (rangeCache_) LOG_INFO("MP4 beforeSeek fetchedBytes=" + std::to_string(rangeCache_->fetched) +
        " sourceMs=" + std::to_string(rangeCache_->ioNs / 1000000));
#endif
    // 优先使用视频流作为 seek 基准，无视频流时退回音频流
    int seekStreamIndex = (m_videoStreamIndex >= 0) ? m_videoStreamIndex : m_audioStreamIndex;
    if (seekStreamIndex < 0) {
        LOG_ERROR("Cannot seek: no audio or video stream");
        return false;
    }

    LOG_INFO("Seeking to timestamp (microseconds): " + std::to_string(timestamp));

    // 将微秒转换为基于 seek 基准流 time_base 的时间戳
    AVStream* seekStream = m_formatCtx->streams[seekStreamIndex];
    int64_t seekTarget = av_rescale_q(timestamp, AV_TIME_BASE_Q, seekStream->time_base);

    LOG_DEBUG("Converted timestamp: " + std::to_string(seekTarget) +
              " (time_base: " + std::to_string(seekStream->time_base.num) +
              "/" + std::to_string(seekStream->time_base.den) + ")");

    // 使用 avformat_seek_file 实现更精确的跳转
    // 参数说明:
    // - stream_index: 流索引
    // - min_ts: 可接受的最小时间戳
    // - ts: 目标时间戳
    // - max_ts: 可接受的最大时间戳
    // - flags: 0 表示允许向前或向后查找最接近的关键帧
    //
    // 注意: 对于 H.264/H.265 等帧间压缩格式,仍然会跳转到关键帧,
    // 但解码器会从关键帧开始解码,直到目标位置,实现精确跳转
    expectedSeekGeneration_.store(expectedGeneration, std::memory_order_release);
    seekGeneration_.store(generation, std::memory_order_release);
    if (!beginIo(kSeekTimeoutSeconds)) {
        seekGeneration_.store(nullptr, std::memory_order_release);
        deadlineNs_.store(0, std::memory_order_release);
        return false;
    }
    // 上次被中断的 AVIO 可能保留 sticky error，不能让它污染最新目标。
    if (m_formatCtx->pb && (m_formatCtx->pb->error == AVERROR_EXIT ||
        (rangeCache_ && m_formatCtx->pb->error < 0))) {
        m_formatCtx->pb->error = 0;
        m_formatCtx->pb->eof_reached = 0;
    }
    const bool hls = m_formatCtx->iformat &&
        std::string(m_formatCtx->iformat->name) == "hls";
    // HLS has its own segment seek; keep the real failure code and begin at
    // a preceding keyframe for the existing precise decode-to-target path.
    int ret = finishIo(hls
        ? av_seek_frame(m_formatCtx, seekStreamIndex, seekTarget, AVSEEK_FLAG_BACKWARD)
        : avformat_seek_file(m_formatCtx, seekStreamIndex, INT64_MIN, seekTarget, seekTarget, 0));
    seekGeneration_.store(nullptr, std::memory_order_release);
    if (lastIoResult_ == IoResult::Superseded) return false;
    if (ret < 0) {
        char errBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, errBuf, sizeof(errBuf));
        LOG_ERROR("Seek failed: " + std::string(errBuf));
        return false;
    }

    if (cctvDecoder_) cctvDecoder_->reset();
    LOG_INFO("Seek completed successfully to timestamp: " + std::to_string(seekTarget));
    return true;
}

bool Demuxer::primeHlsSeek(double target, double expectedStart,
                            const std::atomic<uint64_t>* generation, uint64_t expectedGeneration) {
    if (m_videoStreamIndex < 0 || !primedPackets_.empty() || cctvDecoder_) return false;
    const auto* stream = getVideoStream();
    const double timeBase = av_q2d(stream->time_base);
    const auto primeStarted = steadyNowNs();
    const auto stopAt = HlsSeekDeadline::limit(primeStarted + 3'000'000'000);
    std::deque<AVPacket*> pending;
    bool valid = false;
    size_t bytes = 0;
    while (pending.size() < 128 && bytes < 2 * 1024 * 1024 && steadyNowNs() < stopAt) {
        AVPacket* packet = av_packet_alloc();
        if (!packet) break;
        if (!readPacket(packet, generation, expectedGeneration, nullptr, false, true, stopAt)) {
            av_packet_free(&packet);
            break;
        }
        pending.push_back(packet);
        bytes += packet->size;
        if (packet->stream_index != m_videoStreamIndex) continue;
        const double pts = packet->pts == AV_NOPTS_VALUE ? -1e15 : packet->pts * timeBase;
        // Confirm the actual first keyframe belongs to the expected segment
        // and precedes the requested frame. Reject discontinuous/reset clocks.
        valid = (packet->flags & AV_PKT_FLAG_KEY) &&
            pts >= expectedStart - 0.25 && pts <= target + 0.05;
        break;
    }
    LOG_INFO("HLS prime: verified=" + std::to_string(valid) +
             " packets=" + std::to_string(pending.size()) + " bytes=" + std::to_string(bytes) +
             " error=" + std::to_string(m_lastReadError) +
             " elapsedMs=" + std::to_string((steadyNowNs() - primeStarted) / 1000000));
    if (valid) primedPackets_.swap(pending);
    for (auto* packet : pending) av_packet_free(&packet);
    return valid;
}

bool Demuxer::openDash(const DashMerger& merger, double knownDuration) {
    const auto overrides = std::exchange(pendingTracks_, TrackSelection{});
    if (!prepareInput()) return false;
    // 只持有独立轨道快照，不打开协议，也不共享生产线程的 FFmpeg 上下文。
    dashPackets_ = merger.packets();
    const bool copied = dashPackets_ && merger.copyTracks(m_formatCtx);
    if (finishIo(copied ? 0 : AVERROR_INVALIDDATA) < 0 || !findStreams(overrides) ||
        m_videoStreamIndex < 0 || m_audioStreamIndex < 0) {
        close();
        return false;
    }
    m_formatCtx->duration = knownDuration > 0 ? static_cast<int64_t>(knownDuration * AV_TIME_BASE) : 0;
    if (m_formatCtx->duration > 0) dashPackets_->enableHistory();
    return true;
}

bool Demuxer::open(const std::string& filename,
                   const std::string& httpHeaders,
                   double knownDuration,
                   const std::string& httpCookies,
                   CctvProtectionMode cctvProtection,
                   const std::atomic<uint64_t>* generation,
                   uint64_t expectedGeneration,
                   bool fastHlsSeekProbe, bool preferConfiguredProxy) {
    expectedSeekGeneration_.store(expectedGeneration, std::memory_order_release);
    seekGeneration_.store(generation, std::memory_order_release);
    struct GenerationScope {
        std::atomic<const std::atomic<uint64_t>*>& value;
        std::atomic<int64_t>& deadline;
        ~GenerationScope() { value.store(nullptr, std::memory_order_release); deadline.store(0); }
    } generationScope{seekGeneration_, deadlineNs_};
    const auto overrides = std::exchange(pendingTracks_, TrackSelection{});
    if (openInternal(filename, httpHeaders, knownDuration, preferConfiguredProxy, httpCookies,
                     cctvProtection, fastHlsSeekProbe, overrides)) return true;

    if (isCancelled() || isSuperseded()) return false; // 取消/过期目标不得触发代理回退。
    const auto& cfg = Config::getInstance().get();
    if (FluxPlayer::isHttpUrl(filename) && cfg.proxyEnabled && !cfg.httpProxy.empty()) {
        LOG_WARN(preferConfiguredProxy ? "HTTP open via proxy failed, retrying direct once" :
                                        "HTTP direct open failed, retrying proxy once");
        close();
        return openInternal(filename, httpHeaders, knownDuration, !preferConfiguredProxy, httpCookies,
                            cctvProtection, fastHlsSeekProbe, overrides);
    }
    return false;
}

} // namespace FluxPlayer
