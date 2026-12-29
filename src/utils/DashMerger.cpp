/**
 * @file DashMerger.cpp
 * @brief DASH 分离流合并器实现
 *
 * 后台线程用 FFmpeg API 读取视频/音频两路流，
 * 通过有界 AVPacket 队列交给 Demuxer。
 */

#include "FluxPlayer/utils/DashMerger.h"
#include "../decoder/Mp4RangeCache.h"
#include "../decoder/DashSeekIndex.h"
#include "../decoder/DashHttpPool.h"
#include "../core/DashPacketSource.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Config.h"
#include <cerrno>
#include <array>
#include <chrono>
#include <thread>
#include <atomic>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/error.h>
}

namespace FluxPlayer {

constexpr int kInitialOpenTimeoutSecs = 15; // 首次播放允许较宽松的网络建立时间
constexpr int kSeekOpenTimeoutSecs    = 4;  // 候选失败快速切换代理/直连，避免单路等待过久
constexpr int kSeekRangeTimeoutSecs   = 6;  // 正常 Range seek 通常 2~4s，6s 后走备用路由

struct InterruptCtx {
    std::chrono::steady_clock::time_point deadline;
    std::atomic<bool>* running;
    const std::atomic<uint64_t>* cancelGeneration = nullptr;
    uint64_t expectedGeneration = 0;
    const std::atomic<bool>* cancelOnGeneration = nullptr;
    const std::atomic<bool>* externalStop = nullptr;
};

static int dashInterruptCb(void* opaque) {
    auto* ctx = static_cast<InterruptCtx*>(opaque);
    if (!ctx->running->load()) return 1;
    if (ctx->externalStop && ctx->externalStop->load(std::memory_order_acquire)) return 1;
    // 候选准备阶段允许后续 seek 抢占；提交为当前流后关闭 generation 取消，避免下一次
    // seek 在旧流仍被消费期间先截断它，出现 partial file/Packet corrupt。
    if (ctx->cancelOnGeneration && ctx->cancelOnGeneration->load(std::memory_order_acquire) &&
        ctx->cancelGeneration &&
        ctx->cancelGeneration->load(std::memory_order_acquire) != ctx->expectedGeneration)
        return 1;
    return std::chrono::steady_clock::now() > ctx->deadline ? 1 : 0;
}

struct DashMerger::Cache {
    DashRangePriority priority;
#if defined(__APPLE__) || defined(_WIN32)
    DashHttpPool videoPool, audioPool;
#endif
    std::string video, audio, headers, cookies;
    std::shared_ptr<Mp4CacheData> videoBlocks = std::make_shared<Mp4CacheData>();
    std::shared_ptr<Mp4CacheData> audioBlocks = std::make_shared<Mp4CacheData>();
};

std::shared_ptr<const Mp4CacheData> DashMerger::videoCache() const {
    return cache_ ? cache_->videoBlocks : nullptr;
}

void DashMerger::prepareSeekCache(const DashMerger* previous) {
    cache_ = previous && previous->cache_ ? previous->cache_ : std::make_shared<Cache>();
}

namespace {
struct DashInput {
    AVIOContext* source = nullptr;
    AVDictionary* options = nullptr;
    std::unique_ptr<Mp4RangeCache> reader;

    ~DashInput() {
        reader.reset();
        if (source) avio_closep(&source);
        av_dict_free(&options);
    }

    bool prepare(const std::string& url, AVDictionary* opts, AVIOInterruptCB interrupt,
                      const std::shared_ptr<Mp4CacheData>& blocks) {
        if (av_dict_copy(&options, opts, 0) < 0) return false;
        reader = std::make_unique<Mp4RangeCache>(blocks, interrupt, [this, url, interrupt](int64_t offset) -> AVIOContext* {
            if (source) return nullptr;
            // 首次缺块直接发目标 Range，避免先下载文件头再重连。
            if (offset && av_dict_set_int(&options, "offset", offset, 0) < 0) return nullptr;
            if (avio_open2(&source, url.c_str(), AVIO_FLAG_READ, &interrupt, &options) < 0) return nullptr;
            if (offset) {
                // HTTP 协议游标可能已在 offset，而 AVIO 仍从 0 计数。
                // 禁止短跳通过读包前进，交给协议确认绝对位置。
                const int direct = source->direct;
                source->direct = 1;
                const auto at = avio_seek(source, offset, SEEK_SET);
                source->direct = direct;
                if (at != offset) return nullptr;
            }
            return source;
        });
        return true;
    }
};
} // namespace

struct DashMerger::Tracks {
    AVFormatContext* format = avformat_alloc_context();
    ~Tracks() { avformat_free_context(format); }
    static bool add(AVFormatContext* format, const AVStream* from) {
        if (!from || from->time_base.num <= 0 || from->time_base.den <= 0) return false;
        auto* stream = format ? avformat_new_stream(format, nullptr) : nullptr;
        if (!stream || avcodec_parameters_copy(stream->codecpar, from->codecpar) < 0) return false;
        stream->time_base = from->time_base;
        stream->avg_frame_rate = from->avg_frame_rate;
        stream->r_frame_rate = from->r_frame_rate;
        stream->sample_aspect_ratio = from->sample_aspect_ratio;
        stream->duration = from->duration;
        stream->nb_frames = from->nb_frames;
        stream->start_time = from->start_time;
        stream->disposition = from->disposition;
        return av_dict_copy(&stream->metadata, from->metadata, 0) >= 0;
    }
};

bool DashMerger::preparePacketSeek(const AVStream* video, const AVStream* audio) {
    auto tracks = std::make_shared<Tracks>();
    if (!Tracks::add(tracks->format, video) || !Tracks::add(tracks->format, audio)) return false;
    tracks_ = std::move(tracks);
    return true;
}

bool DashMerger::copyTracks(AVFormatContext* target) const {
    if (!ready_.load(std::memory_order_acquire) || !tracks_) return false;
    return Tracks::add(target, tracks_->format->streams[0]) &&
           Tracks::add(target, tracks_->format->streams[1]);
}

DashMerger::~DashMerger() {
    stop();
}

bool DashMerger::start(const std::string& videoUrl,
                       const std::string& audioUrl,
                       const std::string& headers,
                       double startSeconds,
                       const std::atomic<uint64_t>* cancelGeneration,
                       uint64_t expectedGeneration,
                       const std::atomic<bool>* externalStop,
                       bool useConfiguredProxy,
                       const std::string& httpCookies) {
    if (running_.load() || thread_.joinable()) {
        LOG_WARN("DashMerger: 已启动，请先 stop 再重新启动");
        return false;
    }
    if (cache_) {
        auto media = [](const std::string& url) {
            const auto path = url.substr(0, url.find_first_of("?#"));
            return path.rfind("https://", 0) == 0 && path.size() >= 4 &&
                (path.compare(path.size() - 4, 4, ".m4s") == 0 || path.compare(path.size() - 4, 4, ".mp4") == 0);
        };
        if (!media(videoUrl) || !media(audioUrl)) cache_.reset();
        else if (cache_->video != videoUrl || cache_->audio != audioUrl ||
                 cache_->headers != headers || cache_->cookies != httpCookies) {
            if (!cache_->video.empty()) cache_ = std::make_shared<Cache>();
            cache_->video = videoUrl;
            cache_->audio = audioUrl;
            cache_->headers = headers;
            cache_->cookies = httpCookies;
            LOG_INFO("DashMerger: 初始化双轨 Range 缓存");
        } else {
            LOG_INFO("DashMerger: 复用双轨 Range 缓存");
        }
    }

    traffic_ = std::make_shared<PlaybackTraffic>();
    packets_ = std::make_shared<DashPacketSource>();
    running_.store(true);
    ready_.store(false);
    completedSuccessfully_.store(false, std::memory_order_release);
    cancelOnGeneration_.store(cancelGeneration != nullptr, std::memory_order_release);
    try {
        thread_ = std::thread([=] {
            mergeLoop(videoUrl, audioUrl, headers, startSeconds, cancelGeneration, expectedGeneration,
                      externalStop, useConfiguredProxy, httpCookies);
            // 统一唤醒各个准备失败出口，不能让 waitReady 等待一个已经退出的线程。
            requestStop();
        });
    } catch (const std::exception& error) {
        running_.store(false);
        LOG_ERROR("DashMerger: 无法启动线程: " + std::string(error.what()));
        return false;
    }
    LOG_INFO("DashMerger: 启动, startSeconds=" + std::to_string(startSeconds));
    return true;
}

void DashMerger::stop() {
    requestStop();
    if (thread_.joinable()) thread_.join();
    tracks_.reset();
}

void DashMerger::mergeLoop(const std::string& videoUrl,
                            const std::string& audioUrl,
                            const std::string& headers,
                            double startSeconds,
                            const std::atomic<uint64_t>* cancelGeneration,
                            uint64_t expectedGeneration,
                            const std::atomic<bool>* externalStop,
                            bool useConfiguredProxy,
                            const std::string& httpCookies) {
    LOG_INFO("DashMerger: 调用 avformat_network_init...");
    avformat_network_init();
    LOG_INFO("DashMerger: avformat_network_init 完成");

    AVFormatContext* videoCtx = nullptr;
    AVFormatContext* audioCtx = nullptr;
    AVPacket* videoPkt = nullptr;
    AVPacket* audioPkt = nullptr;

    auto cleanup = [&]() {
        av_packet_free(&videoPkt);
        av_packet_free(&audioPkt);
        if (videoCtx) avformat_close_input(&videoCtx);
        if (audioCtx) avformat_close_input(&audioCtx);
    };

    // ── 第一阶段：并行打开视频/音频两路远程流，准备输出上下文 ──
    // 两路 bilibili 分片各需 avformat_open_input + find_stream_info（经代理拉取，各耗时
    // 数秒）。串行打开要等视频完全就绪才开音频，是 seek/起播延迟的主要来源。改为两条线程
    // 并行打开，墙钟约减半。
    // 每路用独立 InterruptCtx（共享会数据竞争）；ctx 放本函数栈上，生命周期覆盖整个
    // mergeLoop —— read 阶段的 interrupt 回调仍引用它。
    const auto& cfg = Config::getInstance().get();
    const bool proxyAvailable = useConfiguredProxy && cfg.proxyEnabled && !cfg.httpProxy.empty();
    const std::string proxyUrl = proxyAvailable ? cfg.httpProxy : std::string();
    LOG_INFO("DashMerger: 直连优先，失败后才尝试已启用的配置代理");

    const int openTimeoutSecs = startSeconds > 0.0 ? kSeekOpenTimeoutSecs : kInitialOpenTimeoutSecs;
    InterruptCtx videoIntCtx{std::chrono::steady_clock::now() + std::chrono::seconds(openTimeoutSecs),
                              &running_, cancelGeneration, expectedGeneration,
                              &cancelOnGeneration_, externalStop};
    InterruptCtx audioIntCtx{std::chrono::steady_clock::now() + std::chrono::seconds(openTimeoutSecs),
                              &running_, cancelGeneration, expectedGeneration,
                              &cancelOnGeneration_, externalStop};
    // 关闭协议时中断回调仍须有效；先销毁读者再销毁两个 InterruptCtx。
    DashInput videoInput, audioInput;
    // 保持调度器存活，即便缓存打开失败后 cache_ 被清空。
    const auto session = cache_;
    DashRangePriority::Seek priority(session && startSeconds > 0 ? &session->priority : nullptr);

    auto cancelled = [&]() {
        return !running_.load(std::memory_order_acquire) ||
            (externalStop && externalStop->load(std::memory_order_acquire)) ||
            (cancelOnGeneration_.load(std::memory_order_acquire) && cancelGeneration &&
             cancelGeneration->load(std::memory_order_acquire) != expectedGeneration);
    };
    auto canRetryRoute = [](int error) {
        // 不重试内存不足、无效媒体和明确的鉴权/不存在错误；其余 I/O、TLS、
        // 访问限制等错误可尝试备用路由。AVERROR_EXIT 也可能是本次路由超时。
        return error != AVERROR(ENOMEM) && error != AVERROR(EINVAL) &&
            error != AVERROR_INVALIDDATA && error != AVERROR_DEMUXER_NOT_FOUND &&
            error != AVERROR_PROTOCOL_NOT_FOUND && error != AVERROR_HTTP_UNAUTHORIZED &&
            error != AVERROR_HTTP_NOT_FOUND;
    };

    // 单路打开保留 FFmpeg 默认 HTTP 行为。尤其不要在 FFmpeg 4.4 + CONNECT 代理上强制
    // keep-alive/multiple_requests；实测会触发 premature EOF 与 TLS pull error。
    auto openInput = [&](AVFormatContext** ctxOut, const std::string& url,
                         InterruptCtx* ic, const char* tag, bool useProxy,
                         bool& retryable) -> bool {
        retryable = false;
        ic->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(openTimeoutSecs);
        AVDictionary* opts = nullptr;
        if (!headers.empty()) av_dict_set(&opts, "headers", headers.c_str(), 0);
        if (!httpCookies.empty()) av_dict_set(&opts, "cookies", httpCookies.c_str(), 0);
        // 空值显式禁用环境代理；不能仅省略选项，否则 FFmpeg 仍可能继承 http_proxy。
        av_dict_set(&opts, "http_proxy", useProxy ? proxyUrl.c_str() : "", 0);
        LOG_INFO(std::string("DashMerger: ") + tag + (useProxy ? "流尝试配置代理" : "流尝试直连"));
        // 短暂 TLS/代理断开由 FFmpeg 在当前候选内立即重连；重试延迟上限 1s，避免
        // 把一次瞬时 pull error 放大成完整的 DashMerger 重建。
        av_dict_set(&opts, "reconnect", "1", 0);
        // 点播 fMP4 本身可 seek，不要启用 reconnect_streamed；代理返回 partial EOF 时该选项
        // 会在错误 offset 上继续重连，放大为 root atom/packet corrupt。
        av_dict_set(&opts, "reconnect_on_network_error", "1", 0);
        av_dict_set(&opts, "reconnect_delay_max", "1", 0);
        av_dict_set(&opts, "rw_timeout", startSeconds > 0.0 ? "4000000" : "12000000", 0);
        // 不强制 multiple_requests：FFmpeg 4.4 经 HTTP CONNECT 代理复用 TLS 时，部分
        // 代理会返回 premature EOF。保持协议默认连接策略，以稳定性优先。
        av_dict_set(&opts, "probesize", "2097152", 0);       // 2 MB，兼容大关键帧
        av_dict_set(&opts, "analyzeduration", "1000000", 0); // 1 秒

        AVFormatContext* ctx = avformat_alloc_context();
        if (!ctx) {
            LOG_ERROR(std::string("DashMerger: ") + tag + " avformat_alloc_context 返回 null");
            av_dict_free(&opts);
            return false;
        }
        ctx->interrupt_callback = {dashInterruptCb, ic};

        const auto openStart = std::chrono::steady_clock::now();
        int ret = 0;
        if (cache_ && !useProxy) {
            const bool video = ctxOut == &videoCtx;
            auto& input = video ? videoInput : audioInput;
            const bool prepared = input.prepare(url, opts, ctx->interrupt_callback,
                                                video ? cache_->videoBlocks : cache_->audioBlocks);
#if defined(__APPLE__) || defined(_WIN32)
            if (prepared) {
                input.reader->setRangeRead([this, cache = cache_, cb = ctx->interrupt_callback, video]
                    (int64_t start, int64_t& size, uint8_t* dst, int bytes) {
                    auto& pool = video ? cache->videoPool : cache->audioPool;
                    return pool.read(video ? cache->video : cache->audio, cache->headers, cache->cookies,
                                     cb, video, ready_.load(std::memory_order_acquire), start, size, dst, bytes);
                }, video ? 16 : 4, true);
                input.reader->setRangeStream([this, cache = cache_, video](int64_t start, int64_t size,
                        uint8_t* dst, int bytes, AVIOInterruptCB cb, const DashRangeStream::Publish& publish) {
                    auto& pool = video ? cache->videoPool : cache->audioPool;
                    const bool playing = ready_.load();
                    return pool.read(video ? cache->video : cache->audio, cache->headers, cache->cookies,
                                     cb, video, playing, start, size, dst, bytes, &publish,
                                     playing ? &cache->priority : nullptr);
                });
            }
#endif
            if (prepared) {
                input.reader->setTraffic(traffic_);
                ctx->pb = input.reader->open();
            }
            if (ctx->pb) ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
            else ret = AVERROR(EIO);
        }
        if (ret >= 0) ret = avformat_open_input(&ctx, url.c_str(), nullptr, &opts);
        av_dict_free(&opts);
        if (ret < 0) {
            retryable = canRetryRoute(ret);
            char errbuf[128];
            av_strerror(ret, errbuf, sizeof(errbuf));
            const bool superseded = cancelGeneration &&
                cancelGeneration->load(std::memory_order_acquire) != expectedGeneration;
            if (superseded) {
                LOG_INFO(std::string("DashMerger: ") + tag + "流打开被新 seek 抢占");
            } else {
                LOG_ERROR(std::string("DashMerger: 打开") + tag + "流失败: " + errbuf);
            }
            if (ctx) avformat_close_input(&ctx);
            return false;
        }
        const auto openMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - openStart).count();
        const auto probeStart = std::chrono::steady_clock::now();
        ret = avformat_find_stream_info(ctx, nullptr);
        const auto probeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - probeStart).count();
        if (ret < 0) {
            retryable = canRetryRoute(ret);
            char errbuf[128];
            av_strerror(ret, errbuf, sizeof(errbuf));
            const bool superseded = cancelGeneration &&
                cancelGeneration->load(std::memory_order_acquire) != expectedGeneration;
            if (superseded) {
                LOG_INFO(std::string("DashMerger: ") + tag + "流探测被新 seek 抢占");
            } else {
                LOG_ERROR(std::string("DashMerger: ") + tag + "流探测失败: " + errbuf);
            }
            avformat_close_input(&ctx);
            return false;
        }
        *ctxOut = ctx;
        LOG_INFO(std::string("DashMerger: ") + tag + "流打开成功 (open=" +
                 std::to_string(openMs) + "ms, probe=" + std::to_string(probeMs) +
                 "ms)");
        return true;
    };

    std::atomic<bool> videoOk{false}, audioOk{false};
    std::atomic<bool> videoRetryable{false}, audioRetryable{false};
    auto openBoth = [&](bool useProxy) {
        videoIntCtx.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(openTimeoutSecs);
        audioIntCtx.deadline = videoIntCtx.deadline;
        videoOk.store(false);
        audioOk.store(false);
        videoRetryable.store(false);
        audioRetryable.store(false);
        try {
            std::thread videoOpener([&]() {
                try {
                    bool retryable = false;
                    videoOk.store(openInput(&videoCtx, videoUrl, &videoIntCtx, "视频", useProxy, retryable));
                    videoRetryable.store(retryable);
                } catch (const std::exception& error) {
                    LOG_ERROR("DashMerger: 视频打开任务失败: " + std::string(error.what()));
                    running_.store(false);
                }
            });
            // 第二路在当前工作线程执行，避免创建第二线程失败时析构 joinable 线程。
            bool retryable = false;
            try {
                audioOk.store(openInput(&audioCtx, audioUrl, &audioIntCtx, "音频", useProxy, retryable));
                audioRetryable.store(retryable);
            } catch (...) {
                running_.store(false);
                videoOpener.join();
                throw;
            }
            videoOpener.join();
        } catch (const std::exception& error) {
            LOG_ERROR("DashMerger: 打开任务失败: " + std::string(error.what()));
            running_.store(false);
        }
    };

    LOG_INFO("DashMerger: 并行打开视频/音频流，首选直连");
    const auto openBothStart = std::chrono::steady_clock::now();
    videoProxy_.clear();
    openBoth(false);
    if (cache_ && !cancelled() && (!videoOk.load() || !audioOk.load())) {
        if (videoCtx) avformat_close_input(&videoCtx);
        if (audioCtx) avformat_close_input(&audioCtx);
        cache_.reset();
        LOG_WARN("DashMerger: 缓存输入不可用，回退原生双路打开");
        openBoth(false);
    }
    if (!cancelled() && proxyAvailable && (!videoOk.load() || !audioOk.load()) &&
        (videoOk.load() || videoRetryable.load()) &&
        (audioOk.load() || audioRetryable.load())) {
        LOG_WARN("DashMerger: 直连打开失败，释放输入流后改用配置代理重试");
        // 保留队列和停止状态，仅释放输入上下文；两路一起切换，避免混用路由。
        if (videoCtx) avformat_close_input(&videoCtx);
        if (audioCtx) avformat_close_input(&audioCtx);
        if (!cancelled()) {
            videoProxy_ = proxyUrl;
            openBoth(true);
        }
    }
    LOG_INFO("DashMerger: 两路打开阶段耗时 " + std::to_string(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - openBothStart).count()) + "ms");

    if (cancelled() || !videoOk.load() || !audioOk.load()) {
        const bool superseded = cancelGeneration &&
            cancelGeneration->load(std::memory_order_acquire) != expectedGeneration;
        if (superseded) {
            LOG_INFO("DashMerger: 远程流打开被更新的 seek 取消");
        } else {
            LOG_ERROR("DashMerger: 远程流打开失败（视频=" + std::to_string(videoOk.load()) +
                      " 音频=" + std::to_string(audioOk.load()) + "）");
        }
        cleanup(); running_.store(false); return;
    }

    // 单轨 DASH URL 在 open_input 后应已暴露目标流；seek 快路径依赖该不变量，失败则
    // 回退为本轮重启失败，由上层重试而不是在未知流上继续投递。
    const int videoStreamIn = av_find_best_stream(videoCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audioStreamIn = av_find_best_stream(audioCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (videoStreamIn < 0 || audioStreamIn < 0) {
        LOG_ERROR("DashMerger: 打开后找不到视频或音频流");
        cleanup(); running_.store(false); return;
    }

    // 两路上下文彼此独立，可并行执行 HTTP Range seek。原实现串行 seek 视频再 seek
    // 音频，日志中两路 open 在 10:03:29 完成、直到 10:03:33 才开始合并，额外约 4 秒
    // 正是两个远端 seek 延迟叠加。并行后墙钟耗时收敛为较慢一路，并且 generation
    // 变化可通过各自 interrupt_callback 同时抢占。
    videoPkt = av_packet_alloc();
    audioPkt = av_packet_alloc();
    if (!videoPkt || !audioPkt) {
        LOG_ERROR("DashMerger: packet 分配失败");
        cleanup(); running_.store(false); return;
    }
    DashSeekIndex indexHint;
    // 已送解码器的包仍按原顺序经过交织、历史和录制，只有解码入队去重。
    struct VideoPrefix {
        std::array<AVPacket, 31> packets{};
        size_t count = 0, cursor = 0;
        ~VideoPrefix() { for (auto& p : packets) av_packet_unref(&p); }
    } prefix;
    DashSeekIndex::Fragment fragment;
    const int64_t seekTs = static_cast<int64_t>(startSeconds * AV_TIME_BASE);
    if (startSeconds > 0.0) {
        if (cache_ && videoInput.reader && videoCtx->nb_streams == 1) {
            uint8_t header[8192];
            if (videoInput.reader->cachedHeader(header, sizeof(header)))
                indexHint = DashSeekIndex::locate(header, sizeof(header), avio_size(videoCtx->pb),
                                                  *videoCtx->streams[videoStreamIn], seekTs, &fragment);
            if (!indexHint.hintUs) videoInput.reader->setPrerollRange(fragment.begin, fragment.end);
        }
        const auto seekStart = std::chrono::steady_clock::now();
        const auto seekDeadline = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(kSeekRangeTimeoutSecs);
        videoIntCtx.deadline = seekDeadline;
        audioIntCtx.deadline = seekDeadline;
        std::atomic<int> videoSeekRet{AVERROR_UNKNOWN};
        std::atomic<int> audioSeekRet{AVERROR_UNKNOWN};
        std::atomic<bool> audioPending{true};
        // MOV 可延迟到 read_frame 才发起 Range。每轨独占上下文到首包，
        // 首包仍交给下方统一完成校验、时基转换和交织，不做第二次预读。
        auto prime = [&](AVFormatContext* ctx, AVPacket* packet, InterruptCtx& interrupt, int result) {
            if (result < 0) return result;
            interrupt.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            result = av_read_frame(ctx, packet);
#ifdef FLUX_SEEK_PROBE
            std::printf("DASH_TRACK track=%s elapsedMs=%.2f result=%d\n", ctx == videoCtx ? "video" : "audio",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - seekStart).count(), result);
#endif
            return result == AVERROR(EAGAIN) ? 0 : result;
        };
        try {
            std::thread videoSeeker([&]() {
                const auto ts = indexHint.hintUs ? indexHint.hintUs : seekTs;
                int result = av_seek_frame(videoCtx, -1, ts, AVSEEK_FLAG_BACKWARD);
                result = prime(videoCtx, videoPkt, videoIntCtx, result);
                if (result < 0 && indexHint.hintUs && !dashInterruptCb(&videoIntCtx)) {
                    indexHint = {};
                    av_packet_unref(videoPkt);
                    result = prime(videoCtx, videoPkt, videoIntCtx,
                                   av_seek_frame(videoCtx, -1, seekTs, AVSEEK_FLAG_BACKWARD));
                }
                const auto* stream = videoCtx->streams[videoStreamIn];
                const bool inside = !indexHint.hintUs && videoPkt->pos >= fragment.begin &&
                    videoPkt->pos < fragment.end && videoPkt->pts >= 0 &&
                    videoPkt->pts * av_q2d(stream->time_base) <= startSeconds;
                if (!result && submitVideo_ && tracks_ && audioPending.load() && videoPkt->buf &&
                    videoCtx->nb_streams == 1 && videoPkt->stream_index == videoStreamIn &&
                    (inside || (indexHint.hintUs && videoPkt->pts == indexHint.keyPts)) &&
                    DashSeekIndex::independent(*videoPkt, *stream->codecpar) &&
                    DashPacketSource::compatible(tracks_->format->streams[0], stream)) {
                    const auto tb = tracks_->format->streams[0]->time_base;
                    auto* current = videoPkt;
                    int submitted = 0;
                    int budget = 512 * 1024;
                    while (audioPending.load() && !dashInterruptCb(&videoIntCtx) && current->buf &&
                           current->size > 0 && current->size <= budget) {
                        AVPacket view = *current;
                        view.pos = -1;
                        view.stream_index = 0;
                        av_packet_rescale_ts(&view, stream->time_base, tb);
                        if (!submitVideo_(view)) break;
                        ++submitted;
                        budget -= current->size;
                        if (prefix.count == prefix.packets.size() || !budget || !audioPending.load() ||
                            (!inside && submitted >= 8) || (current->dts >= 0 &&
                            current->dts * av_q2d(stream->time_base) > startSeconds + 0.1)) break;
                        current = &prefix.packets[prefix.count];
                        result = av_read_frame(videoCtx, current);
                        if (result < 0) {
                            if (result == AVERROR_EOF || result == AVERROR(EAGAIN)) result = 0;
                            break;
                        }
                        if (!current->buf || current->stream_index != videoStreamIn ||
                            (current->flags & AV_PKT_FLAG_CORRUPT)) {
                            result = AVERROR_INVALIDDATA;
                            break;
                        }
                        ++prefix.count;
                    }
#ifdef FLUX_SEEK_PROBE
                    std::printf("DASH_PREROLL target=%.6f submitted=%d\n", startSeconds, submitted);
#endif
                }
                videoSeekRet.store(result);
                // 非边界定位还要从关键帧读到目标。只在等待音频时顺读同一分片。
                if (result == 0 && !prefix.count && !indexHint.hintUs && videoInput.reader &&
                    videoPkt->pos >= fragment.begin && videoPkt->pos < fragment.end &&
                    videoPkt->pts >= 0 && videoPkt->pts * av_q2d(videoCtx->streams[videoStreamIn]->time_base)
                        < startSeconds - 0.25) {
                    [[maybe_unused]] int blocks = 0;
                    while (audioPending.load() && !dashInterruptCb(&videoIntCtx) &&
                           videoInput.reader->fillDashBlock(fragment.begin, fragment.end)) ++blocks;
#ifdef FLUX_SEEK_PROBE
                    std::printf("DASH_AHEAD target=%.6f blocks=%d\n", startSeconds, blocks);
#endif
                }
            });
            audioSeekRet.store(prime(audioCtx, audioPkt, audioIntCtx,
                                     av_seek_frame(audioCtx, -1, seekTs, AVSEEK_FLAG_BACKWARD)));
            audioPending.store(false);
            videoSeeker.join();
            submitVideo_ = {};
        } catch (const std::exception& error) {
            LOG_ERROR("DashMerger: 定位任务失败: " + std::string(error.what()));
            cleanup(); running_.store(false); return;
        }
        LOG_INFO("DashMerger: 两路 Range seek 阶段耗时 " + std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - seekStart).count()) + "ms");

        if (videoSeekRet.load() < 0 || audioSeekRet.load() < 0) {
            char videoErr[AV_ERROR_MAX_STRING_SIZE] = {};
            char audioErr[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(videoSeekRet.load(), videoErr, sizeof(videoErr));
            av_strerror(audioSeekRet.load(), audioErr, sizeof(audioErr));
            LOG_WARN("DashMerger: seek 中断/失败（video=" + std::string(videoErr) +
                     ", audio=" + std::string(audioErr) + "）");
            cleanup();
            running_.store(false);
            return;
        }
    }

    bool videoReady = false;
    bool audioReady = false;
    bool videoEof = false;
    bool audioEof = false;


    const auto* video = videoCtx->streams[videoStreamIn];
    const auto* audio = audioCtx->streams[audioStreamIn];
    // 新输入保留原始时基。seek 复用解码器，必须按已提交的轨道时基投递。
    if (!tracks_) {
        if (!preparePacketSeek(video, audio)) { cleanup(); return; }
    } else if (!DashPacketSource::compatible(tracks_->format->streams[0], video) ||
               !DashPacketSource::compatible(tracks_->format->streams[1], audio)) {
        LOG_WARN("DASH: incompatible tracks after seek");
        cleanup();
        return;
    }
    auto* outVideo = tracks_->format->streams[0];
    auto* outAudio = tracks_->format->streams[1];
    LOG_INFO("DashMerger: 开始合并");

    auto logError = [](const char* operation, int error) {
        char errbuf[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(error, errbuf, sizeof(errbuf));
        LOG_ERROR(std::string("DashMerger: ") + operation + ": " + errbuf);
    };
    const auto firstReadStarted = std::chrono::steady_clock::now();
    bool firstVideoRead = true;
    bool firstAudioRead = true;
#ifdef FLUX_SEEK_PROBE
    bool gopReported[2]{};
#endif
    bool failed = false;

    // 每一路在实际读取前更新 deadline；不能让视频读取耗尽音频的超时预算。
    auto readNext = [&](AVFormatContext* input, AVPacket* packet, int index,
                        AVStream* output, InterruptCtx& interrupt,
                        bool& ready, bool& eof, const char* tag) {
        while (!ready && !eof && !cancelled()) {
            interrupt.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            if (!packet->buf && input == videoCtx && prefix.cursor < prefix.count)
                av_packet_move_ref(packet, &prefix.packets[prefix.cursor++]);
            // Native/proxy reads bypass the range cache. Do not count its
            // virtual cursor, since that includes already resident blocks.
            auto* io = input->pb;
            const auto& track = input == videoCtx ? videoInput : audioInput;
            const bool direct = io && (!(input->flags & AVFMT_FLAG_CUSTOM_IO) || io == track.source);
            const int64_t before = direct ? io->bytes_read : 0;
            const int ret = packet->buf ? 0 : av_read_frame(input, packet);
            if (direct && input->pb == io) traffic_->add(io->bytes_read - before);
            // 中断 Range 读取时 FFmpeg 可能返回截断包，已取消的输入不再投递或报损坏。
            if (cancelled()) return;
            if (ret == AVERROR_EOF) {
                eof = true;
            } else if (ret == AVERROR(EAGAIN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            } else if (ret < 0) {
                if (!cancelled()) logError(tag, ret);
                failed = true;
                break;
            } else if (packet->stream_index == index) {
                if (packet->flags & AV_PKT_FLAG_CORRUPT) {
                    logError(tag, AVERROR_INVALIDDATA);
                    failed = true;
                    break;
                }
                packet->stream_index = output->index;
                av_packet_rescale_ts(packet, input->streams[index]->time_base, output->time_base);
                ready = true;
                bool& firstRead = input == videoCtx ? firstVideoRead : firstAudioRead;
                if (firstRead) {
                    firstRead = false;
                    LOG_INFO(std::string("DashMerger: first ") + (input == videoCtx ? "video" : "audio") +
                        " packet elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - firstReadStarted).count()));
                }
            } else {
                av_packet_unref(packet);
            }
        }
    };

    while (!cancelled() && !failed && !(videoEof && audioEof)) {
        readNext(videoCtx, videoPkt, videoStreamIn, outVideo, videoIntCtx,
                 videoReady, videoEof, "读取视频失败");
        if (indexHint.hintUs && !cancelled()) {
            const auto* stream = videoCtx->streams[videoStreamIn];
            const bool match = videoReady && (videoPkt->flags & AV_PKT_FLAG_KEY) &&
                videoPkt->pts == av_rescale_q(indexHint.keyPts, stream->time_base, outVideo->time_base) &&
                DashSeekIndex::independent(*videoPkt, *stream->codecpar);
#ifdef FLUX_SEEK_PROBE
            std::printf("DASH_INDEX matched=%d target=%.6f\n", match, startSeconds);
#endif
            indexHint = {};
            if (!match) {
                av_packet_unref(videoPkt);
                videoReady = videoEof = false;
                failed = dashInterruptCb(&videoIntCtx) ||
                         av_seek_frame(videoCtx, -1, seekTs, AVSEEK_FLAG_BACKWARD) < 0;
                continue;
            }
        }
        if (failed || cancelled()) break;
        readNext(audioCtx, audioPkt, audioStreamIn, outAudio, audioIntCtx,
                 audioReady, audioEof, "读取音频失败");
        if (failed || cancelled()) break;

        if (!ready_.load(std::memory_order_acquire)) {
            // 直播可能从 GOP 中间加入，分轨也可能有非零起点。仅定位时要求可解码的起点。
            if (!videoReady || !audioReady || (startSeconds > 0 &&
                (!(videoPkt->flags & AV_PKT_FLAG_KEY) ||
                 (videoPkt->pts == AV_NOPTS_VALUE && videoPkt->dts == AV_NOPTS_VALUE)))) {
                LOG_WARN("DASH: invalid first packets");
                failed = true;
                break;
            }
            if (videoInput.reader && audioInput.reader) {
                videoInput.reader->finishRangeSeek();
                audioInput.reader->finishRangeSeek();
            }
            if (startSeconds > 0 && videoInput.reader && audioInput.reader) {
                videoInput.reader->rememberDashGop(videoPkt->pos, fragment.begin, fragment.end);
                audioInput.reader->rememberDashGop(audioPkt->pos, -1, -1);
            }
            priority.release();
            publishReady();
        }

        auto timestamp = [](const AVPacket* pkt) {
            return pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        };
        const bool writeVideo = videoReady && (!audioReady ||
            av_compare_ts(timestamp(videoPkt), outVideo->time_base,
                          timestamp(audioPkt), outAudio->time_base) <= 0);
        AVPacket* packet = writeVideo ? videoPkt : (audioReady ? audioPkt : nullptr);
        if (packet) {
#ifdef FLUX_SEEK_PROBE
            // 用原文件位置和 DTS 截止统计，不能把后续连续播放下载误算成预滚缺块。
            auto& reader = writeVideo ? videoInput.reader : audioInput.reader;
            const int track = writeVideo ? 0 : 1;
            if (reader && startSeconds > 0 && !gopReported[track] && packet->pos >= 0 &&
                packet->size > 0 && packet->pos <= INT64_MAX - packet->size &&
                timestamp(packet) * av_q2d(writeVideo ? outVideo->time_base : outAudio->time_base) >= startSeconds) {
                reader->reportGop(startSeconds, writeVideo ? "video" : "audio", packet->pos + packet->size);
                gopReported[track] = true;
            }
#endif
            packet->pos = -1;
            if (!packets_->push(packet, cancelled)) {
                if (!cancelled()) LOG_ERROR("DashMerger: packet queue rejected packet");
                failed = true;
            }
            if (writeVideo) videoReady = false;
            else audioReady = false;
        }
    }

    completedSuccessfully_.store(!cancelled() && !failed, std::memory_order_release);
    packets_->finish(completedSuccessfully_.load());
    if (cancelled()) LOG_INFO("DashMerger: 合并已取消");
    else if (failed) LOG_ERROR("DashMerger: 合并失败");
    else LOG_INFO("DashMerger: 合并完成");
    cleanup();
    running_.store(false);
}

} // namespace FluxPlayer
