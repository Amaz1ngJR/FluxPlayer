#include "FluxPlayer/ui/PlaybackHost.h"
#ifdef FLUX_RECORD_PROBE
#include "RecordMetrics.h"
#endif
#include "FluxPlayer/core/Player.h"
#ifdef FLUX_SEEK_PROBE
#include "../../tests/integration/SeekTrace.h"
#endif
#include "FluxPlayer/core/PlayerCommand.h"
#include "FluxPlayer/core/CommandQueue.h"
#include "FluxPlayer/core/TimeUtils.h"
#include "FluxPlayer/core/RecordingService.h"
#include "FluxPlayer/core/ClockController.h"
#include "FluxPlayer/core/DemuxWorker.h"
#include "FluxPlayer/core/DecodeWorker.h"
#include "FluxPlayer/core/QueueManager.h"
#include "FluxPlayer/core/StateManager.h"
#include "FluxPlayer/core/SeekCoordinator.h"
#include "FluxPlayer/core/VideoScheduler.h"
#include "FluxPlayer/recorder/WriteLatencyStats.h"
#include "FluxPlayer/utils/Screenshot.h"
#include "FluxPlayer/recorder/Recorder.h"
#include "FluxPlayer/core/AVSync.h"
#include "FluxPlayer/core/MediaInfo.h"
#include "FluxPlayer/decoder/Demuxer.h"
#include "../decoder/Mp4RangeCache.h"
#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/AudioDecoder.h"
#include "FluxPlayer/decoder/Frame.h"
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/core/PacketQueue.h"
#include "FluxPlayer/core/PTSNormalizer.h"
#include "FluxPlayer/audio/AudioOutput.h"
#include "FluxPlayer/subtitle/SubtitleDecoder.h"
#include "FluxPlayer/subtitle/SubtitleManager.h"
#include "FluxPlayer/video/FrameInterpolator.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Yuv420Layout.h"
#include "FluxPlayer/utils/Timer.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/HardwareInfo.h"
#include "FluxPlayer/utils/PathUtils.h"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <string_view>
#include "FluxPlayer/utils/MediaSource.h"
#include "FluxPlayer/utils/HlsStreamResolver.h"
#include "FluxPlayer/utils/MediaSourceResolver.h"
#include "FluxPlayer/utils/StreamExtractor.h"
#include "FluxPlayer/utils/DashMerger.h"


#include <algorithm>
#include <thread>
#include <chrono>
#include <cstring>
#include <cmath>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
}

namespace FluxPlayer {

struct Player::TrackCandidate {
    std::atomic<bool> cancel{false}, done{false};
    uint64_t generation = 0;
    double position = 0;
    TrackSelection selection;
    std::unique_ptr<Demuxer> input;
    std::unique_ptr<AudioDecoder> audio;
    std::unique_ptr<SubtitleDecoder> subtitle;
    std::thread worker;

    ~TrackCandidate() {
        cancel.store(true);
        if (worker.joinable()) worker.join();
    }
};

// done release/acquire 发布结果；只有 join 后主线程才接管资源。
// cancel 的存储地址不随 unique_ptr 移动，候选必须先关读端再 join 写端。
struct Player::QualityCandidate {
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    uint64_t requestId = 0;
    double seekTime = 0.0;
    bool success = false;
    ExtractedStream info;
    std::string error;
    std::unique_ptr<DashMerger> merger;
    std::unique_ptr<Demuxer> input;
    std::thread worker;
    ~QualityCandidate() {
        cancel.store(true);
        if (worker.joinable()) worker.join();
        input.reset();
        merger.reset();
    }
};

namespace {

// 音频追赶容差 kAudioCatchupToleranceSec 定义在 core/TimeUtils.h，
// 与 DecodeWorker 共用同一阈值。
// 单次音频设备回调内最多跳过的旧音频量。追赶旧音频不能无限循环，
// 否则设备线程迟迟不提交新 buffer，主时钟反而会停住。
constexpr double kMaxAudioCatchupDiscardSec = 0.25;

/**
 * 用 FFmpeg 将任意格式图片数据解码为 RGBA 像素
 * @param data    图片原始字节
 * @param size    字节数
 * @param codecId 图片编解码器 ID
 * @param outW    输出宽度
 * @param outH    输出高度
 * @return RGBA 像素数据（av_malloc 分配，调用者负责 av_free），失败返回 nullptr
 */
static uint8_t* decodeImageToRGBA(const uint8_t* data, int size, AVCodecID codecId,
                                   int* outW, int* outH) {
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (!codec) return nullptr;

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return nullptr;

    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return nullptr;
    }

    AVPacket* pkt = av_packet_alloc();
    pkt->data = const_cast<uint8_t*>(data);
    pkt->size = size;

    AVFrame* frame = av_frame_alloc();
    uint8_t* result = nullptr;

    if (avcodec_send_packet(ctx, pkt) == 0 && avcodec_receive_frame(ctx, frame) == 0) {
        // 转换为 RGBA
        SwsContext* sws = sws_getContext(frame->width, frame->height,
                                          static_cast<AVPixelFormat>(frame->format),
                                          frame->width, frame->height,
                                          AV_PIX_FMT_RGBA, SWS_BILINEAR,
                                          nullptr, nullptr, nullptr);
        if (sws) {
            int stride = frame->width * 4;
            result = static_cast<uint8_t*>(av_malloc(stride * frame->height));
            uint8_t* dst[1] = { result };
            int dstStride[1] = { stride };
            sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, dstStride);
            sws_freeContext(sws);
            *outW = frame->width;
            *outH = frame->height;
        }
    }

    av_frame_free(&frame);
    // pkt->data 指向外部内存，不能 av_packet_free（会尝试释放 data）
    av_free(pkt);
    avcodec_free_context(&ctx);
    return result;
}

/**
 * 从文件路径加载图片为 RGBA 像素（通过 FFmpeg avformat 打开）
 */
static uint8_t* loadImageFileToRGBA(const std::string& path, int* outW, int* outH) {
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return nullptr;
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        return nullptr;
    }

    // 找到图片流（PNG/JPEG 等静态图片被 FFmpeg 视为视频流）
    int streamIdx = -1;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            streamIdx = static_cast<int>(i);
            break;
        }
    }
    if (streamIdx < 0) {
        avformat_close_input(&fmt);
        return nullptr;
    }

    AVCodecParameters* par = fmt->streams[streamIdx]->codecpar;
    AVPacket* pkt = av_packet_alloc();
    uint8_t* result = nullptr;

    while (av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == streamIdx) {
            result = decodeImageToRGBA(pkt->data, pkt->size, par->codec_id, outW, outH);
            av_packet_unref(pkt);
            break;
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    return result;
}

} // anonymous namespace

PlaybackSession::PlaybackSession() = default;
PlaybackSession::~PlaybackSession() = default;

Player::Player()
    : shouldQuit_(false)
    , decodingFinished_(false)
    , lastRenderedPTS_(0.0)
    , duration_(0.0)
    , videoWidth_(0)
    , videoHeight_(0)
    , videoFrameInterval_(0.04)
    , isLiveStream_(false)
    , volume_(Config::getInstance().read(&Config::Settings::volume))
    , muted_(false)
    , loopPlayback_(false)
    , currentAudioFramePTS_(0.0)
    , samplesPlayedInFrame_(0)
    , audioSampleRate_(0)
    , audioChannels_(0)
    , audioBufferDelay_(0.0)
    , audioQueueDepth_(0)
    , audioUnderrunCount_(0)
    , pendingAudioOffset_(0)
    , droppedFrames_(0)
    , currentFPS_(0.0)
    , totalBytesRead_(0)
    , bitrateUpdateTime_(0.0)
    , currentBitrate_(0.0)
{
    commandQueue_ = std::make_unique<CommandQueue>();
    session_.recordingService_ = std::make_unique<RecordingService>();
    host_ = std::make_unique<PlaybackHost>(*this);
    session_.clockController_ = std::make_unique<ClockController>();
    session_.queueManager_ = std::make_unique<QueueManager>();
    stateManager_ = std::make_unique<StateManager>(PlayerState::IDLE);
    // StateManager 状态变化时转发给 Player 的 stateChangeCallback_（供 UI 等订阅）
    stateManager_->setCallback([this](PlayerState s) {
        if (stateChangeCallback_) stateChangeCallback_(s);
    });
    frameInterpolator_ = std::make_unique<FrameInterpolator>();
    session_.ptsNormalizer_ = std::make_unique<PTSNormalizer>();
    LOG_INFO("Player created");
}

Player::~Player() {
    cleanup();
    LOG_INFO("Player destroyed");
}

bool Player::beginOpenPreparation() {
    if (getState() != PlayerState::IDLE && getState() != PlayerState::STOPPED) return false;
    if (session_.demuxWorker_ || session_.videoDecodeWorker_ || session_.audioDecodeWorker_) return false;
    shouldQuit_.store(true);
    preparedOpenInput_.reset();
    preparedOpenMerger_.reset();
    preparedOpenPath_.clear();
    shouldQuit_.store(false);
    return true;
}

void Player::cancelOpenPreparation() {
    shouldQuit_.store(true, std::memory_order_release);
}

ExtractedStream Player::getDownloadSession() const {
    ExtractedStream session;
    { std::lock_guard<std::mutex> lock(mediaSessionMutex_); session = activeMediaSession_; }
    if (session.videoUrl.empty()) {
        session = ExtractedStream{};
        session.videoUrl = currentSourceUrl_;
        session.resolver = StreamResolverKind::Direct;
        session.platform = "Direct";
        const auto clean = currentSourceUrl_.substr(0, currentSourceUrl_.find_first_of("?#"));
        session.title = clean.substr(clean.find_last_of('/') + 1);
    }
    if (session.originalUrl.empty()) session.originalUrl = currentSourceUrl_;
    session.isLive = isLiveStream_;
    if (duration_ > 0 && !isLiveStream_) session.duration = duration_;
    if (session.cctvProtection == CctvProtectionMode::None)
        session.cctvProtection = H264NalTransformer::detect(session.videoUrl);
    return session;
}

bool Player::prepareOpenInput(const std::string& path, std::string& error) {
    if (isImageFile(path)) return true; // 单帧图片无输入候选，仍由主线程安装。
    // 不改播放状态，不调用外部回调，不创建 GL/设备。调用者必须 join 后再 open/close。
    std::unique_ptr<DashMerger> merger;
    std::unique_ptr<Demuxer> input;
    try {
        bool extracted = hasPreExtracted_ && preExtractedPageUrl_ == path;
        if (!extracted && MediaSource::needsCapture(path)) {
            ExtractedStream resolved;
            if (!StreamExtractor::extract(path,"",resolved,error,&shouldQuit_)) return false;
            preExtractedInfo_ = std::move(resolved);
            preExtractedPageUrl_ = path;
            hasPreExtracted_ = true;
            extracted = true;
        }
        auto& info = preExtractedInfo_;
        auto prepare = [&]() {
            input = std::make_unique<Demuxer>(&shouldQuit_);
            merger.reset();
            std::string url = extracted ? info.videoUrl : path;
            if (extracted && info.isDash) {
                merger = std::make_unique<DashMerger>();
                if (info.canCacheDashSeek())
                    merger->prepareSeekCache(nullptr);
                if (!merger->start(info.videoUrl, info.audioUrl, info.headers, 0.0,
                        nullptr, 0, &shouldQuit_, true, info.httpCookies) || !merger->waitReady()) return false;
            }
            return merger ? input->openDash(*merger, info.duration)
                : input->open(url, extracted ? info.headers : "", extracted ? info.duration : 0.0,
                    extracted ? info.httpCookies : "", extracted ? info.cctvProtection : CctvProtectionMode::None);
        };
        bool ok = prepare();
        if (!ok && extracted && !shouldQuit_.load()) {
            input.reset(); merger.reset();
            ok = MediaSourceResolver::refresh(info, error, &shouldQuit_) && prepare();
        }
        if (!ok || shouldQuit_.load()) { if (error.empty()) error = "输入打开或探测失败/已取消"; return false; }
        error.clear();
        preparedOpenPath_ = path;
        preparedOpenMerger_ = std::move(merger);
        preparedOpenInput_ = std::move(input);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool Player::open(const std::string& filePath) {
    const auto openStarted = steadyNowNs();
    LOG_INFO("Opening file: " + filePath);

    if (stateManager_->current() != PlayerState::IDLE && stateManager_->current() != PlayerState::STOPPED) {
        LOG_ERROR("Cannot open file: player is busy");
        return false;
    }

    // 上一次会话的 Worker 必须已回收；新 open 才能解除稳定停止标志。
    shouldQuit_.store(false);
    userStopped_.store(false);
    firstVideoFrameStartNs_ = openStarted;

    // 原始网页用于会话刷新；下载直接复用当前选中的媒体地址。
    // 只有通过状态校验后才发布，避免一次失败的重复 open 覆盖正在播放媒体的来源。
    { std::lock_guard<std::mutex> lock(mediaSessionMutex_); activeMediaSession_ = {}; }
    // 同一播放器从 DASH 切到本地文件时，不能沿用上一条流的跳转方式。
    lastExtractedInfo_ = {};
    lastPageUrl_.clear();
    currentSourceUrl_ = filePath;
    currentSourceIsNetwork_ = isNetworkUrl(filePath);
    mediaInfo_.reset();

    // 图片文件走独立路径（无 Demuxer/Worker��单帧直接注入渲染队列）
    if (isImageFile(filePath)) {
        return openImageFile(filePath);
    }

    // 网页 URL 提取流程
    std::string actualPath = filePath;
    std::string httpHeaders;
    std::string httpCookies;
    CctvProtectionMode cctvProtection = CctvProtectionMode::None;
    double knownDuration = 0.0;

    // 调用方（如 OpeningScreen）可能已在工作线程上跑完 浏览器捕获 并注入了 info；
    // 此分支跳过同步阻塞的 extract，直接消费 preExtractedInfo_。
    bool consumePreExtracted = hasPreExtracted_ && (preExtractedPageUrl_ == filePath);

    if (MediaSource::needsCapture(filePath) || consumePreExtracted) {
        setState(PlayerState::EXTRACTING);
        lastPageUrl_ = filePath;

        ExtractedStream info;
        if (consumePreExtracted) {
            info = preExtractedInfo_;
            // 一次性消费，下次 open 仍走标准路径
            hasPreExtracted_ = false;
            preExtractedInfo_ = ExtractedStream{};
            preExtractedPageUrl_.clear();
            LOG_INFO("Player::open: 使用预先提取的流信息（来自 OpeningScreen）");
        } else {
            std::string error;
            if (!StreamExtractor::extract(filePath,"",info,error,&shouldQuit_)) {
                triggerError(error);
                setState(PlayerState::ERRORED);
                return false;
            }
        }

        // ==================== 输出视频信息到日志 ====================
        LOG_INFO("========================================");
        LOG_INFO("  视频信息");
        LOG_INFO("========================================");
        LOG_INFO("  标题:     " + (info.title.empty() ? "未知" : info.title));

        // 时长格式化
        if (info.duration > 0.0) {
            int total = static_cast<int>(info.duration);
            int h = total / 3600;
            int m = (total % 3600) / 60;
            int s = total % 60;
            char durBuf[32];
            if (h > 0) {
                snprintf(durBuf, sizeof(durBuf), "%02d:%02d:%02d", h, m, s);
            } else {
                snprintf(durBuf, sizeof(durBuf), "%02d:%02d", m, s);
            }
            LOG_INFO("  时长:     " + std::string(durBuf));
        } else {
            LOG_INFO("  时长:     直播/未知");
        }

        // 上传者
        if (!info.uploader.empty()) {
            LOG_INFO("  上传者:   " + info.uploader);
        }

        // 平台
        if (!info.platform.empty()) {
            LOG_INFO("  平台:     " + info.platform);
        }

        // 播放量
        if (info.viewCount >= 0) {
            // 格式化为带千分位的数字
            std::string viewStr = std::to_string(info.viewCount);
            std::string formatted;
            int count = 0;
            for (auto it = viewStr.rbegin(); it != viewStr.rend(); ++it) {
                if (count > 0 && count % 3 == 0) formatted = ',' + formatted;
                formatted = *it + formatted;
                ++count;
            }
            LOG_INFO("  播放量:   " + formatted);
        }

        // 上传日期
        if (!info.uploadDate.empty()) {
            LOG_INFO("  上传日期: " + info.uploadDate);
        }

        // 分辨率
        if (info.width > 0 && info.height > 0) {
            LOG_INFO("  分辨率:   " + std::to_string(info.width) + "x" + std::to_string(info.height));
        }

        // 可用画质列表
        if (!info.qualities.empty()) {
            std::string qualityStr = "  可用画质: ";
            for (size_t i = 0; i < info.qualities.size(); ++i) {
                if (i > 0) qualityStr += ", ";
                qualityStr += info.qualities[i].label;
            }
            LOG_INFO(qualityStr);
        }

        LOG_INFO("========================================");

        knownDuration = info.duration;

        if (info.isDash && preparedOpenInput_ && preparedOpenPath_ == filePath) {
            // 打开/探测已经在后台完成，主线程只移交所有权。
            lastExtractedInfo_ = info;
            publishMediaSession(info);
        } else if (info.isDash) {
            // DASH 分离流：启动双轨读取，Demuxer 消费包队列。
            session_.dashMerger_ = std::make_unique<DashMerger>();
            if (info.canCacheDashSeek())
                session_.dashMerger_->prepareSeekCache(nullptr);
            const uint64_t dashGeneration = dashSeekGeneration_.load(std::memory_order_acquire);
            if (!session_.dashMerger_->start(info.videoUrl, info.audioUrl, info.headers, 0.0,
                                    &dashSeekGeneration_, dashGeneration,
                                    &shouldQuit_, true, info.httpCookies)) {
                triggerError("DASH 合并器启动失败");
                setState(PlayerState::ERRORED);
                return false;
            }
            // 等待合并线程真正准备好；准备阶段网络失败时禁止继续安装空队列。
            if (!session_.dashMerger_->waitReady()) {
                session_.dashMerger_->stop();
                session_.dashMerger_.reset();
                triggerError("DASH 合并器准备失败");
                setState(PlayerState::ERRORED);
                return false;
            }
            session_.dashMerger_->commitPreparedStream();
            actualPath.clear();
            // 保存提取信息，用于 seek 时通过 -ss 参数重启 merger（见 restartDashMerger）
            lastExtractedInfo_ = info;
            publishMediaSession(info);
        } else {
            actualPath   = info.videoUrl;
            httpHeaders  = info.headers;
            httpCookies = info.httpCookies;
            cctvProtection = info.cctvProtection;
            // 非 DASH 流也保存提取信息，用于画质切换
            lastExtractedInfo_ = info;
            publishMediaSession(info);
        }
    }

    setState(PlayerState::OPENING);
    filePath_ = filePath;
    isLocalFile_ = !isNetworkUrl(filePath) && !MediaSource::needsCapture(filePath);
    // 保存实时流重连参数：连接断开后用于完整重开 demuxer
    liveReopenPath_ = actualPath;
    liveReopenHeaders_ = httpHeaders;
    liveReopenCookies_ = httpCookies;
    liveReopenCctvProtection_ = cctvProtection;
    liveReopenDuration_ = knownDuration;

    // 创建并打开解复用器
    bool opened = false;
    if (preparedOpenInput_ && preparedOpenPath_ == filePath) {
        session_.demuxer_ = std::move(preparedOpenInput_);
        session_.dashMerger_ = std::move(preparedOpenMerger_);
        preparedOpenPath_.clear();
        opened = true;
    } else {
        session_.demuxer_ = std::make_unique<Demuxer>(&shouldQuit_);
        opened = session_.dashMerger_
            ? session_.demuxer_->openDash(*session_.dashMerger_, knownDuration)
            : session_.demuxer_->open(actualPath, httpHeaders, knownDuration, httpCookies, cctvProtection);
    }

    if (!opened) {
        triggerError("Failed to open file: " + filePath);
        setState(PlayerState::ERRORED);
        return false;
    }

    snapshotMediaInfo(session_.demuxer_->getFormatContext());

    // 纯音频模式检测：无视频流但有音频流时进入音频-only 模式
    audioOnly_ = session_.demuxer_->getVideoStreamIndex() < 0;
    if (audioOnly_) {
        if (session_.demuxer_->getAudioStreamIndex() < 0) {
            triggerError("No audio or video stream found in file");
            setState(PlayerState::ERRORED);
            return false;
        }
        LOG_INFO("Audio-only mode: no video stream detected");
    }

    // 获取媒体信息（Demuxer 返回微秒，需要转换为秒）
    duration_ = session_.demuxer_->getDuration() / 1000000.0;
    LOG_INFO("Media duration: " + std::to_string(duration_) + " seconds");

    // 检测是否为实时流
    isLiveStream_ = session_.demuxer_->isLiveStream();
#ifdef FLUX_RECORD_PROBE
    if (RecordMetrics::live) isLiveStream_ = true;
#endif
    if (isLiveStream_) {
        LOG_INFO("Detected live stream, enabling special handling");
        LOG_INFO("Live stream features: PTS normalization, no seek support");
        // 直播起点等待在 Worker 启动前按最终播放拓扑配置，不能按源音轨等待。
        // 重置实时流 PTS 归一化组合状态
        session_.ptsNormalizer_->reset();
        // 启动预缓冲：等待队列填充到安全水位再开始渲染
        prebuffering_.store(true);
        LOG_INFO("Live stream: Reset PTS normalization state, prebuffering enabled");
    }

    // 创建帧队列：本地文件用小队列降低内存占用，网络流参考 ffplay 默认值
    // 视频队列启用 keep-last（暂停/截图时保留最后帧）
    // 实时流：浅队列降低延迟（队列深度 = 端到端延迟下限），与 VLC live 模式对齐；
    // 点播流：稍深队列应对网络抖动
    constexpr int kLocalVideoQueueSize = 4;
    constexpr int kLocalAudioQueueSize = 10;
    constexpr int kLiveVideoQueueSize  = 3;   // 3 帧≈120ms@25fps，与 ffplay 默认对齐
    constexpr int kLiveAudioQueueSize  = 8;
    int videoQueueSize = isLiveStream_ ? kLiveVideoQueueSize : kLocalVideoQueueSize;
    int audioQueueSize = isLiveStream_ ? kLiveAudioQueueSize : kLocalAudioQueueSize;
    session_.queueManager_->configure(!audioOnly_, session_.demuxer_->getAudioStreamIndex() >= 0,
                             videoQueueSize, audioQueueSize);
    LOG_INFO("Frame queues created: video=" + std::to_string(videoQueueSize) +
             ", audio=" + std::to_string(audioQueueSize));

    // 初始化解码器
    if (!initDecoders()) {
        triggerError("Failed to initialize decoders");
        setState(PlayerState::ERRORED);
        return false;
    }

    // 先确定可播放分支，纯音频输出失败不再继续创建渲染资源。
    if (!initAudioOutput()) {
        triggerError("Audio-only input cannot play: no usable audio decoder/output");
        setState(PlayerState::ERRORED);
        return false;
    }

#ifdef FLUX_SEEK_PROBE
    if (Probe::headless) {
        setState(PlayerState::STOPPED);
        return true;
    }
#endif
    // 初始化窗口和渲染器
    if (!host_->initialize()) {
        triggerError("Failed to initialize window and renderer");
        setState(PlayerState::ERRORED);
        return false;
    }

    // 纯音频模式：加载封面图
    if (audioOnly_) {
        loadCoverImage();
    }

    host_->publishQualities();

    setState(PlayerState::STOPPED);
    LOG_INFO("File opened successfully");
    return true;
}



void Player::setPreExtractedInfo(const std::string& pageUrl, const ExtractedStream& info) {
    preExtractedPageUrl_ = pageUrl;
    preExtractedInfo_    = info;
    hasPreExtracted_     = true;
}

bool Player::play() {
    if (stateManager_->current() != PlayerState::STOPPED && stateManager_->current() != PlayerState::PAUSED) {
        LOG_WARN("Cannot play: invalid state");
        return false;
    }

    // 图片模式：无需启动 Worker 线程，直接进入 PLAYING 让渲染循环显示图片
    if (isImageMode_) {
        shouldQuit_.store(false);
        session_.clockController_->avSync()->reset();
        setState(PlayerState::PLAYING);
        return true;
    }

    LOG_INFO("Starting playback");

    if (stateManager_->current() == PlayerState::PAUSED) {
        // 从暂停恢复，包含暂停中安装的新音频设备。
        resumeInternal();
        return stateManager_->current() == PlayerState::PLAYING;
    }

    // 重置同步器和播放时间
    session_.clockController_->avSync()->reset();
    lastRenderedPTS_.store(0.0);
    decodingFinished_.store(false);
    currentAudioFramePTS_.store(0.0);  // 重置音频播放位置
    samplesPlayedInFrame_.store(0);
    audioUnderrunCount_.store(0);  // 重置欠载计数器
    audioPausedForSeek_.store(false);
    allowAudioClockRebase_.store(false);
    audioCatchupTargetPTS_.store(-1.0);  // 新播放不能继续追逐上一次的音频目标。
    pendingAudioOffset_.store(0);
    cancelSeekAlignment();

    // 重置码率统计
    totalBytesRead_.store(0);
    currentBitrate_.store(0.0);
    bitrateUpdateTime_.store(0.0);

    // 重置实时流状态
    if (isLiveStream_) {
        // 起点等待按实际启用的播放分支配置，不等待已降级的源音轨。
        session_.ptsNormalizer_->setHasVideoStream(hasVideoStream_);
        session_.ptsNormalizer_->setHasAudioStream(hasAudioStream_);
        session_.ptsNormalizer_->reset();
        // 在工作线程启动前重置源进度与追赶状态，避免重播/重新打开后沿用旧流水位。
        liveVideoLatency_.reset();
        liveAudioLatency_.reset();
        lastEnqueuedVideoPTS_.store(0.0);
        sawFirstKeyframe_.store(false);
        // 启动预缓冲：等待队列填充到安全水位再开始渲染
        prebuffering_.store(true);
        LOG_INFO("Live stream: Reset PTS normalization state, prebuffering enabled");
    }

    // Worker 尚未运行；设备预填充只能交付静音，不能消费旧队列或推进音频时钟。
    shouldQuit_.store(false);
    audioPausedForSeek_.store(hasAudioStream_, std::memory_order_release);
    if (session_.audioOutput_ && !session_.audioOutput_->start()) {
        if (!disableAudioPlayback()) {
            shouldQuit_.store(true);
            setState(PlayerState::ERRORED);
            triggerError("Audio-only input: output device failed to start");
            return false;
        }
        session_.ptsNormalizer_->setHasAudioStream(false);
    }
    startWorkerThreads();
    audioPausedForSeek_.store(false, std::memory_order_release);
    // 起播时设备缓存是干净的（刚投入空队列），必须同步发布“可清缓存”状态。
    // 否则后续任何 seek 路径调用 releaseAudioSeekGateLocked() 都会因
    // audioDeviceFlushReady_ 仍为初值 false 而提前返回，门控永远解不开，
    // 表现为 AClock 恒为 0、音频队列只涨不消费。
    audioDeviceFlushReady_.store(true, std::memory_order_release);
    // 直播起播不经过 seekInternal，门控在这里直接清空；否则 711 行发布的门控
    // 会一直残留，音频回调永远只交付静音（AClock 恒为 0）。
    audioResumePending_.store(false, std::memory_order_release);

    setState(PlayerState::PLAYING);
    return true;
}

void Player::pause() {
    if (pausedForQualityInstall_) { qualityInstallWantsPlaying_ = false; return; }
    // 状态只在控制线程推进：这里若提前用 PLAYING 过滤，会丢掉“命令仍在队列中、
    // 状态尚未落地”时发出的暂停。真正的合法状态检查放在 pauseInternal 执行时。
    commandQueue_->post(std::make_unique<PauseCommand>());
}

void Player::resume() {
    if (pausedForQualityInstall_) { qualityInstallWantsPlaying_ = true; return; }
    // 同上：状态检查属于控制线程，不在投递侧提前过滤。
    commandQueue_->post(std::make_unique<ResumeCommand>());
}

void Player::stop() {
    // stop 接入控制线程
    if (stateManager_->current() == PlayerState::IDLE || stateManager_->current() == PlayerState::STOPPED) {
        return;
    }
    commandQueue_->post(std::make_unique<StopCommand>());
}

bool Player::seek(double seconds) {
    // seek 接入控制线程，通过命令队列投递（~1 帧延迟，用户无感）
    if (stateManager_->current() == PlayerState::IDLE || stateManager_->current() == PlayerState::ERRORED) {
        LOG_WARN("Cannot seek: invalid state");
        return false;
    }

    if (isLiveStream_) {
        LOG_WARN("Cannot seek: live stream does not support seek operation");
        return false;
    }

    commandQueue_->post(std::make_unique<SeekCommand>(seconds, steadyNowNs()));
    return true;
}

void Player::close() {
    LOG_INFO("Closing player");

    // close 同步停止设备并 join；此时投递 StopCommand 会误停下一次 open。
    cleanup();
    commandQueue_->drain(); // 旧生产者均已退出，丢弃未执行的会话命令。
    notifyRecordingErrors();
    setState(PlayerState::IDLE);
}

bool Player::selectVideoFrame(Frame& selectedFrame, int64_t seekStarted, bool presentSeekFrame,
                              double& lastFrameTime, double& waitSeconds) {
    Frame leasedFrame;
    bool selected = false;
    if ((seekStarted != 0 && !presentSeekFrame) || session_.clockController_->isDecodingToTarget())
        return false;

    constexpr int maxSpeedDrops = 64;
    constexpr int maxCatchupDrops = 8;
    int dropped = 0;
    auto* queue = session_.queueManager_->videoFrameQueue();
    FrameQueue::ReadToken token;
    while (queue->peekRef(leasedFrame, token)) {
        VideoScheduler::Input input;
        input.framePTS = leasedFrame.getPTS();
        input.masterClock = session_.clockController_->avSync()->getMasterClock();
        if (rebaseLiveVideo_) input.masterClock = input.framePTS;
        input.playbackRate = playbackRate_.load();
        input.presentingSeek = presentSeekFrame;
        input.isLive = isLiveStream_;
        input.hasAudio = session_.audioOutput_ != nullptr;
        input.speedDrop = isLiveStream_ && !presentSeekFrame && input.playbackRate > 1.0 &&
            shouldDropFrameForSpeed(leasedFrame.getAVFrame(), input.playbackRate);
        input.droppedThisTick = dropped;
        input.maxCatchupDrops = maxCatchupDrops;
        input.maxSpeedDrops = maxSpeedDrops;
        input.rebaseLag = LiveLatencyTracker::kMaxBacklog;
        const auto result = VideoScheduler::decide(input);
        if (result.decision == FrameDecision::Wait) {
            // 已有到期帧时直接提交，不能为下一张尚未到期的帧休眠。
            waitSeconds = selected ? 0.0 : result.waitSeconds;
            break;
        }
        // 换代后放弃整轮旧候选，不用旧时钟判定消费新队列。
        if (!queue->consume(token)) return false;
        if (rebaseLiveVideo_) {
            session_.clockController_->avSync()->seekTo(input.framePTS);
            rebaseLiveVideo_ = false;
        }
        if (result.rebaseClockTo > 0.0)
            session_.clockController_->avSync()->seekTo(result.rebaseClockTo);
        if (result.decision == FrameDecision::DropSpeed) {
            droppedFrames_.fetch_add(1);
            session_.clockController_->avSync()->updateVideoClock(input.framePTS);
            lastFrameTime = input.framePTS;
            ++dropped;
            continue;
        }
        if (selected) droppedFrames_.fetch_add(1);
        selectedFrame.swap(leasedFrame);
        selected = true;
        if (result.decision != FrameDecision::DropCatchup || ++dropped >= maxCatchupDrops) break;
    }
    return selected;
}

#ifdef FLUX_SEEK_PROBE
bool Player::probeWithoutWindow(const std::string& filePath) {
    Probe::headless = true;
    const bool opened = open(filePath);
    Probe::headless = false;
    if (!opened || !hasVideoStream_ || hasAudioStream_ || !play()) return false;
    int frames = 0;
    double last = -1.0;
    const auto deadline = steadyNowNs() + 5'000'000'000LL;
    while (frames < 5 && steadyNowNs() < deadline && tick()) {
        Frame frame;
        double wait = 0.0;
        if (selectVideoFrame(frame, 0, false, last, wait)) {
            if (frame.getPTS() <= last) break;
            if (!frames) std::printf("PROBE firstFrame format=%s\n",
                av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame.getAVFrame()->format)));
            last = frame.getPTS();
            session_.clockController_->avSync()->updateVideoClock(last);
            ++frames;
        }
        finishTick();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    close();
    return frames == 5;
}
#endif

bool Player::tick() {
    // 命令泵：串行执行本帧投递的所有命令
    // 在 renderCallback_()（UI）之前执行，本帧 UI 投递的命令在下一帧开头落地，
    // 延迟最多一帧（~16ms）用户无感，换来「命令执行绝不与 UI 回调交错」的强保证。
    pumpCommands();
    // 命令可能在新管线安装失败后释放渲染器，不再进入本帧渲染。
    if (shouldQuit_.load()) return false;
    if (session_.demuxWorker_ && session_.demuxWorker_->needsDashRecovery()) {
        seekInternal(getCurrentTime());
        if (shouldQuit_.load()) return false;
    }
    double retryTarget;
    int64_t originalStart;
    if (!pausedForQualityInstall_ && !qualitySwitch_.pending &&
        seekState_.takeHlsRetry(retryTarget, originalStart)) {
        LOG_WARN("HLS seek retry: reopening damaged input once, target=" + std::to_string(retryTarget));
        seekInternal(retryTarget, originalStart, true);
        if (shouldQuit_.load()) return false;
    }
    // 安装期间设备归事务所有；Worker 不再直接 resume 平台设备。
    if (!pausedForQualityInstall_ && isPlaying() && session_.audioOutput_ &&
        !audioPausedForSeek_.load(std::memory_order_acquire)) {
        const bool needsActivation = audioResumePending_.exchange(false) || !session_.audioOutput_->isPlaying();
        if (needsActivation && !activateAudioOutput()) return false;
    }

    // 解码完成后，等帧队列消费完再退出（处理字幕流比视频流短等情况）。
    // 按已启用的流组合判断：不存在的流视为已完成；存在的流需 decode 线程
    // 已 drain（*DrainedEof_，EOF 后停泊但仍存活）且对应帧队列消费干净（numReadable==0）。
    // 暂停在 EOF（队列仍有帧、render 停止消费）时 numReadable!=0，不会误判结束，
    // 用户此时仍可 seek 唤醒停泊的三线程。
    bool videoDone = !hasVideoStream_ ||
        (videoDrainedEof_.load() &&
         (!session_.queueManager_->videoFrameQueue() || session_.queueManager_->videoFrameQueue()->numReadable() == 0));
    bool audioDone = !hasAudioStream_;
    if (hasAudioStream_) {
        // 与填充/提交同锁：队列清空不等于设备已经播完，ALSA 还可能持有未提交尾部。
        std::lock_guard<std::mutex> lock(audioCallbackMutex_);
        audioDone = isAudioPlaybackDrainedLocked();
    }
    // 图片模式无 worker 线程，demuxFinished_ 永远不会置位，不能走此退出路径
    if (!isImageMode_ && demuxFinished_.load() && videoDone && audioDone &&
        !seekState_.pending()) {
#ifdef FLUX_SEEK_PROBE
        Probe::eof.store(true);
#endif
        // 定位把队列清空后 demux 可能已经读过 EOF：此时“两路都空”不代表播放结束，
        // 必须等新位置的帧到达。否则越界拖到末尾再拖回中间会被当成自然 EOF 退出。
        reachedEnd_ = !inputReadFailure_.load();
        shouldQuit_.store(true);
        return false;
    }
    return true;
}

void Player::finishTick() {
    // 有限时长媒体达到结尾时主动结束。高倍速下 demux/decode 可能追不上
    // 合成推进后的音频主时钟，不能只等 EOF 包到达，否则 UI 时间会越过总时长。
    const bool atDuration = !isLiveStream_ && duration_ > 0.0 &&
        getCurrentTime() >= duration_ - 0.001;
    // 参数顺序：pendingSeek, atDuration。
    if (SeekCoordinator::shouldStopAtEof(seekState_.pending(), atDuration)) {
#ifdef FLUX_SEEK_PROBE
        Probe::eof.store(true);
#endif
        LOG_INFO("Reached media duration, stopping playback");
        shouldQuit_.store(true);
        return;
    }
}

/**
 * run() 辅助函数：每秒打印一次播放状态
 * 包括 FPS、音视频时钟、丢帧数、队列深度、实时码率等
 */
void Player::updatePlaybackStats(double currentTime, double& lastPrint, size_t& lastBytesRead) {
    if (currentTime - lastPrint < 1.0) {
        return;
    }

    size_t videoQueueSize = session_.queueManager_->videoFrameQueue() ? session_.queueManager_->videoFrameQueue()->size() : 0;
    size_t audioQueueSize = session_.queueManager_->audioFrameQueue() ? session_.queueManager_->audioFrameQueue()->size() : 0;

    // 计算实时码率（Mbps）
    size_t currentBytes = totalBytesRead_.load();
    double elapsedTime = currentTime - lastPrint;
    if (elapsedTime > 0.0) {
        size_t bytesInPeriod = currentBytes - lastBytesRead;
        double bitrate = (bytesInPeriod * 8.0) / (elapsedTime * 1000000.0);  // 转换为 Mbps
        currentBitrate_.store(bitrate);
        lastBytesRead = currentBytes;
        bitrateUpdateTime_.store(currentTime);
    }

    int underruns = audioUnderrunCount_.load();
    const auto* sync = session_.clockController_->avSync();
    const double videoTime = sync->getVideoClock();
    const double audioTime = sync->getAudioClock();
    LOG_INFO("Status - LoopFPS: " + std::to_string(static_cast<int>(currentFPS_.load())) +
            " | Rate: " + std::to_string(playbackRate_.load()) + "x" +
            " | VClock: " + std::to_string(videoTime) + "s" +
            " | AClock: " + std::to_string(audioTime) + "s" +
            (hasVideoStream_ && hasAudioStream_ ? " | V-A: " + std::to_string(videoTime - audioTime) + "s" : "") +
            " | Dropped: " + std::to_string(droppedFrames_.load()) +
            " | VQueue: " + std::to_string(videoQueueSize) +
            " | AQueue: " + std::to_string(audioQueueSize) +
            (underruns > 0 ? " | Underruns: " + std::to_string(underruns) : "") +
            " | State: " + std::to_string(static_cast<int>(stateManager_->current())));
    lastPrint = currentTime;
}

/**
 * run() 辅助函数：处理循环播放重启
 * 等待解码线程结束、清空队列和解码器、重置同步时钟、重启解码线程
 * @return true 表示已重启应继续外层循环，false 表示不循环应退出
 */
bool Player::handleLoopRestart() {
    // 新画质安装失败时不允许循环重播已被释放的输入。
    if (getState() == PlayerState::ERRORED || !session_.demuxer_ || !host_->ready()) return false;
    // 检查是否需要循环播放
    if (loopPlayback_.load() && duration_ > 0.0 && !isLiveStream_ && !userStopped_.load()) {
        LOG_INFO("Loop playback enabled, restarting...");

        // 自然 EOF 后 decode 线程不再退出而是停泊在 get()，仅 shouldQuit_ 无法唤醒。
        // 必须 abort 队列才能让停泊线程退出，否则下面 join 会死锁。
        joinWorkerThreads(/*abortQueues=*/true);

        // 普通输入可直接回到开头，DASH 必须由新 demux 线程重建两路输入。
        const bool restartDash = lastExtractedInfo_.isDash;
        shouldQuit_.store(false);
        if (!restartDash && !session_.demuxer_->seek(0)) {
            shouldQuit_.store(true);
            setState(PlayerState::ERRORED);
            triggerError("Loop restart: failed to seek input");
            return false;
        }
        if (session_.videoDecoder_) session_.videoDecoder_->flush();
        if (session_.audioDecoder_) session_.audioDecoder_->flush();
        // 字幕同步重置
        if (session_.subtitleDecoder_) session_.subtitleDecoder_->flush();
        if (session_.subtitleManager_) session_.subtitleManager_->clear();

        // 重置同步时钟
        session_.clockController_->avSync()->seekTo(0.0);
        lastRenderedPTS_.store(0.0);
        currentAudioFramePTS_.store(0.0);
        samplesPlayedInFrame_.store(0);

        startWorkerThreads(restartDash);
        if (getState() == PlayerState::ERRORED) return false;
        setState(PlayerState::PLAYING);
        return true;
    }
    return false;
}

void Player::quit() {
    LOG_INFO("Quit requested");
    cancelQualityCandidate(false);
    userStopped_.store(true);
    shouldQuit_.store(true);
}

bool Player::awaitingSeekFrame(double target) const {
    return seekFirstFrameStartNs_.load() > 0 && std::abs(seekState_.uiTarget() - target) < 0.001;
}

bool Player::showSeekIndicator() const {
    const auto started = seekFirstFrameStartNs_.load();
    return started > 0 && steadyNowNs() - started >= 180'000'000LL;
}

double Player::getCurrentTime() const {
    auto clampToDuration = [this](double t) {
        if (!isLiveStream_ && duration_ > 0.0 && std::isfinite(t)) {
            return std::max(0.0, std::min(t, duration_));
        }
        return t;
    };

    // seek 对齐期间禁止旧/尚未提交的 AClock 接管 UI。视频已对齐时显示实际渲染 PTS；
    // 视频尚未对齐时固定在用户目标，直到音视频两路均 ready 才恢复音频主时钟。
    const auto request = seekState_.snapshot([](SeekState::Snapshot&){});
    const bool audioAligned = request.audioReady ||
        (session_.clockController_ && session_.clockController_->avSync()->getClockType() == ClockType::EXTERNAL_CLOCK);
    if (!request.demuxReady || !request.videoReady || !audioAligned) {
        const double uiPTS = request.videoReady ? lastRenderedPTS_.load() : request.uiTarget;
        return clampToDuration(uiPTS);
    }
    if (audioPausedForSeek_.load(std::memory_order_acquire)) {
        return clampToDuration(lastRenderedPTS_.load());
    }
    if (session_.audioOutput_ && session_.clockController_ &&
        session_.clockController_->avSync()->getClockType() == ClockType::AUDIO_CLOCK) {
        const double audioPTS = clampToDuration(session_.clockController_->avSync()->getAudioClock());
        const double videoPTS = clampToDuration(lastRenderedPTS_.load());
        // 最后一道安全网：VOD 后退 seek 若平台音频设备仍短暂报告 seek 前时钟，不能让 UI
        // 跨数秒跳回旧位置。正常播放 A/V 差应远小于 1s，超过阈值时以实际画面为准。
        // 仅 A/V 媒体使用画面位置兜底；纯音频没有视频时钟，比较会在播放超过 1s 后
        // 把进度错误退回 0，并使后续相对 Seek 使用错误起点。
        if (hasVideoStream_ && !isLiveStream_ && std::isfinite(audioPTS) && std::isfinite(videoPTS) &&
            std::abs(audioPTS - videoPTS) > 1.0) {
            return videoPTS;
        }
        return audioPTS;
    }
    // 无音频实时流降级到外部时钟（墙钟推进），否则进度条会一直停在 0。
    // 不能直接用 lastRenderedPTS_：视频帧 PTS 抖动 + 主循环偶尔卡顿会让其非匀速增长。
    if (isLiveStream_ && session_.clockController_) {
        return session_.clockController_->avSync()->getExternalClock();
    }
    // 无音频的高倍速视频只能退回外部主时钟，否则播放时间会被渲染帧率限制。
    if (playbackRate_.load() >= 2.0 && session_.clockController_) {
        return clampToDuration(session_.clockController_->avSync()->getMasterClock());
    }
    // 返回最后实际渲染的帧的 PTS，而不是 AVSync 的时钟。
    // seek 时 lastRenderedPTS_ 已被 seek() 立即设为目标值，且精确跳转期渲染冻结不会改写它，
    // 故进度条即时停在目标 —— 无需额外针对 decodingToTarget_ 的兜底分支。
    return clampToDuration(lastRenderedPTS_.load());
}

double Player::getDuration() const {
    return duration_;
}

std::shared_ptr<const Mp4CacheData> Player::cachedInput() const {
    return session_.demuxWorker_ ? session_.demuxWorker_->cachedInput() : nullptr;
}

std::shared_ptr<const WebPreviewSource> Player::webPreviewSource() const {
    if (!canSeekMedia() || audioOnly_ || !session_.demuxWorker_) return {};
    return session_.demuxWorker_->webPreviewSource();
}

double Player::getBufferedDuration(double current) const {
    if (isLiveStream_ || (!isPlaying() && !isPaused())) return 0.0;
    if (auto cache = cachedInput(); cache && cache->complete())
        return std::max(0.0, duration_ - current);
    if (seekState_.pending()) return 0.0;
    const auto* video = session_.queueManager_->videoPacketQueue();
    const auto* audio = session_.queueManager_->audioPacketQueue();
    // 双轨只能连续播放到两路都已缓存的位置。
    if (video && audio) return std::min(video->duration(), audio->duration());
    const auto* queue = video ? video : audio;
    return queue ? queue->duration() : 0.0;
}

void Player::snapshotMediaInfo(AVFormatContext* fmt) {
    seekable_ = fmt && (lastExtractedInfo_.isDash || !(fmt->ctx_flags & AVFMTCTX_UNSEEKABLE));
    tracks_.clear();
    selectedTracks_ = {};
    if (session_.demuxer_) {
        tracks_ = session_.demuxer_->tracks();
        const auto* params = session_.demuxer_->getVideoCodecParams();
        videoCodecId_ = params ? params->codec_id : 0;
        selectedTracks_ = {session_.demuxer_->getAudioStreamIndex(), session_.demuxer_->getSubtitleStreamIndex()};
    }
    mediaInfo_ = std::make_unique<MediaInfo>();
    if (!mediaInfo_->extractFromContext(fmt)) mediaInfo_.reset();
}

AVFormatContext* Player::getFormatContext() const {
    return session_.demuxer_ ? session_.demuxer_->getFormatContext() : nullptr;
}

std::shared_ptr<const PlaybackTraffic> Player::playbackTraffic() const {
    return session_.demuxWorker_ ? session_.demuxWorker_->traffic() : nullptr;
}

PlayerStats Player::getStats() const {
    PlayerStats stats;
    stats.currentTime = getCurrentTime();
    stats.duration = duration_;
    stats.fps = currentFPS_.load();
    stats.droppedFrames = droppedFrames_.load();
    stats.bitrate = currentBitrate_.load();

    // 获取队列大小
    stats.videoQueueSize = session_.queueManager_->videoFrameQueue() ? session_.queueManager_->videoFrameQueue()->size() : 0;
    stats.audioQueueSize = session_.queueManager_->audioFrameQueue() ? session_.queueManager_->audioFrameQueue()->size() : 0;

    stats.state = stateManager_->current();

    host_->populateStats(stats);
    return stats;
}

void Player::setVolume(float volume) {
    if (!std::isfinite(volume)) return;
    volume_.store(std::clamp(volume, 0.0f, 1.0f));
    Config::getInstance().set(&Config::Settings::volume, volume_.load());
    Config::getInstance().save();
    if (session_.audioOutput_) {
        session_.audioOutput_->setVolume(muted_.load() ? 0.0f : volume_.load());
    }
    LOG_INFO("Volume set to: " + std::to_string(volume_.load()));
}

void Player::setMute(bool mute) {
    muted_.store(mute);
    if (session_.audioOutput_) {
        session_.audioOutput_->setVolume(mute ? 0.0f : volume_.load());
    }
    LOG_INFO(mute ? "Muted" : "Unmuted");
}

void Player::setLoopPlayback(bool loop) {
    loopPlayback_.store(loop);
    LOG_INFO("Loop playback " + std::string(loop ? "enabled" : "disabled"));
}

void Player::setPlaybackSpeed(double speed) {
    // setPlaybackSpeed 接入控制线程
    commandQueue_->post(std::make_unique<SetSpeedCommand>(speed));
}

void Player::startWorkerThreads(bool restartDash) {
    reachedEnd_ = false;
    rebaseLiveVideo_ = false;
    firstFrameSerial_.store(-1);
    firstFrameSignaled_.store(false);
    failedDashSeekSerial_.store(-1);
    audioResumePending_.store(false);
    inputReadFailure_.store(0);
    // 重置结束/停泊标志：不存在的流标记为已 drained，避免 EOF 判定等待未启动的线程
    demuxFinished_.store(false);
    decodingFinished_.store(false);
    videoDrainedEof_.store(!hasVideoStream_);
    audioDrainedEof_.store(!hasAudioStream_);

    // 启动 packet / frame 队列（QueueManager 聚合）
    session_.queueManager_->startAll();

    PipelinePorts pipeline{
        audioCallbackMutex_, session_.clockController_, currentAudioFramePTS_,
        inputReadFailure_, isLiveStream_, liveAudioLatency_,
        liveVideoLatency_, prebuffering_, session_.queueManager_,
        samplesPlayedInFrame_, seekFirstFrameStartNs_, seekState_,
        shouldQuit_
    };
    DemuxPorts demux{
        audioDeviceFlushReady_, session_.dashMerger_, dashSeekGeneration_,
        decodingFinished_, demuxFinished_, session_.demuxer_,
        failedDashSeekSerial_, lastExtractedInfo_, lastRenderedPTS_,
        liveReopenCctvProtection_, liveReopenCookies_, liveReopenDuration_,
        liveReopenHeaders_, liveReopenPath_, pendingAudioOffset_,
        session_.recordingService_, sawFirstKeyframe_, session_.subtitleDecoder_,
        session_.subtitleManager_, totalBytesRead_
    };
    DecodePorts decode{
        allowAudioClockRebase_, audioCatchupTargetPTS_, session_.audioDecoder_,
        audioSampleRate_, droppedFrames_, firstFrameSerial_,
        firstFrameSignaled_, hasVideoStream_, lastEnqueuedVideoPTS_,
        session_.ptsNormalizer_, session_.videoDecoder_,
        videoFrameInterval_, playbackRate_
    };
    // 创建并启动 Worker 对象
    session_.demuxWorker_ = std::make_unique<DemuxWorker>(pipeline, demux, static_cast<DemuxProgress&>(*this));
    if (restartDash) {
        // 在首次读包前投递，复用 DASH 跳转的音频清空、双轨重建和首帧同步。
        seekInternal(0.0);
        if (shouldQuit_.load()) return;
    }
    session_.demuxWorker_->start(restartDash);

    if (hasVideoStream_ && session_.queueManager_->videoPacketQueue()) {
        session_.videoDecodeWorker_ = std::make_unique<DecodeWorker>(pipeline, decode, static_cast<DecodeProgress&>(*this), StreamKind::Video);
        session_.videoDecodeWorker_->start();
    }
    if (hasAudioStream_ && session_.queueManager_->audioPacketQueue()) {
        session_.audioDecodeWorker_ = std::make_unique<DecodeWorker>(pipeline, decode, static_cast<DecodeProgress&>(*this), StreamKind::Audio);
        session_.audioDecodeWorker_->start();
    }
}

void Player::joinWorkerThreads(bool abortQueues) {
    const auto joinStart = std::chrono::steady_clock::now();
    const bool hadWorkers = session_.demuxWorker_ || session_.videoDecodeWorker_ || session_.audioDecodeWorker_;
    // 中断回调读取 Player 的稳定原子成员，不跨线程访问可能由 demux 替换的输入。
    shouldQuit_.store(true, std::memory_order_release);
    // demux 可能正阻塞在 DASH 两路 HTTP open/read；先改变 generation，FFmpeg 的
    // interrupt_callback 才能在队列 abort 之后及时退出，避免 stop/join 再等待 15 秒。
    // 已安装的候选 merger 不借用旧 shouldQuit_，由拥有者显式中断。
    {
        std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);
        if (session_.dashMerger_) session_.dashMerger_->requestStop();
    }
    if (session_.demuxWorker_) session_.demuxWorker_->cancelPendingDashIo();
    if (abortQueues) {
        // 唤醒 packet get 与 frame 提交等待（QueueManager 聚合）。
        session_.queueManager_->abortAll();
    }

    // join 顺序：先停生产（demux），再停消费（decode）
    if (session_.demuxWorker_) session_.demuxWorker_->join();
    if (session_.videoDecodeWorker_) session_.videoDecodeWorker_->join();
    if (session_.audioDecodeWorker_) session_.audioDecodeWorker_->join();
    session_.demuxWorker_.reset();
    session_.videoDecodeWorker_.reset();
    session_.audioDecodeWorker_.reset();
    if (hadWorkers) {
        LOG_INFO("Worker cancellation/join elapsed=" + std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - joinStart).count()) + "ms");
    }

    // 清空所有队列（QueueManager 聚合）
    session_.queueManager_->flushAll();
    pendingAudioOffset_.store(0);
}

void Player::shutdownWorkersAfterRun() {
    cancelQualityCandidate(true);
    // 音频输出线程通过回调持续消费 audioFrameQueue_。必须先停止音频设备并等待其线程
    // 退出，再 abort/flush 队列；否则回收 worker 的同时音频回调仍会访问空队列，不但会
    // 连续打印 underrun，还会让退出阶段存在不必要的并发访问。stop() 是幂等的，随后
    // close()->cleanup() 再次调用不会重复关闭设备。
    if (session_.audioOutput_) {
        session_.audioOutput_->stop();
    }

    // 自然 EOF 时 decode/demux 线程会停泊等待 seek；窗口关闭和 ESC 退出时也可能有线程
    // 正阻塞在 packet/frame 队列。abortAll() 同时唤醒这些等待点，再 join 能让 run()
    // 自己完成线程收尾，不依赖调用方稍后执行 close()。
    joinWorkerThreads(/*abortQueues=*/true);
}

void Player::setState(PlayerState newState) {
    // 委托给 StateManager，转换日志与回调由其统一处理
    stateManager_->transitionTo(newState);
}

PlayerState Player::getState() const {
    return stateManager_->current();
}

bool Player::isPlaying() const {
    return stateManager_->isPlaying();
}

std::string Player::getSubtitleText(double delay) {
    return session_.subtitleManager_ ? session_.subtitleManager_->getCurrentText(getCurrentTime() - delay) : std::string{};
}

bool Player::isPaused() const {
    return stateManager_->isPaused();
}

void Player::triggerError(const std::string& errorMsg) {
    LOG_ERROR("Player error: " + errorMsg);

    if (errorCallback_) {
        errorCallback_(errorMsg);
    }
}

void Player::cleanup() {
    LOG_INFO("Cleaning up player resources");
    trackCandidate_.reset();
    tracks_.clear();
    trackError_.clear();
    cancelQualityCandidate(true);

    // 停止所有线程。generation 必须保持单调，只能递增，不能在复用 Player 时归零；
    // 归零可能恰好等于旧 DashMerger 快照，让其 interrupt_callback 漏掉取消。
    shouldQuit_.store(true);
    preparedOpenInput_.reset();
    preparedOpenMerger_.reset();
    preparedOpenPath_.clear();

    // demux 退出时停止接收，join 后等待写入线程排空和封口。

    // close() 也可能在 run() 之外调用。先停止音频回调线程，再回收其所消费的帧队列，
    // 保证 cleanup 的独立调用路径与 run() 正常退出路径拥有相同的线程关闭顺序。
    if (session_.audioOutput_) {
        session_.audioOutput_->stop();
        session_.audioOutput_.reset();
    }

    // abort 队列唤醒阻塞线程，join demux + video/audio decode 三线程并清空队列
    joinWorkerThreads(/*abortQueues=*/true);
    if (session_.recordingService_) {
        session_.recordingService_->joinWriters();
        logRecordingWriteLatencyIfEnabled();
    }

    // GLRenderer 的硬件互操作对象必须在创建它的 OpenGL 上下文仍然有效且当前时
    // 注销 WGL/CGL 资源。共享窗口模式中 Controller/其他页面可能切换过上下文，
    // 因此清理前显式恢复 Player 所使用的 GLFW 上下文，避免显卡驱动收到跨上下文
    // 的纹理、renderbuffer 或 fence 句柄。
    host_->releaseWindow();
    session_.audioDecoder_.reset();
    session_.videoDecoder_.reset();
    // packet 队列在解码器之后释放（解码器线程已 join，无人再访问）
    session_.queueManager_->resetPackets();
    // 字幕模块必须在 session_.demuxer_ 之前释放（SubtitleDecoder 不直接依赖 demuxer，
    // 但 session_.subtitleManager_ 的 Entry 被 Controller 引用，顺序释放保险起见）
    session_.subtitleDecoder_.reset();
    session_.subtitleManager_.reset();
    frameInterpolator_.reset();

    // 释放音频变速重采样器
    if (speedSwrContext_) {
        swr_free(reinterpret_cast<SwrContext**>(&speedSwrContext_));
        speedSwrContext_ = nullptr;
    }
    session_.demuxer_.reset();
    // merger 的中断回调借用 Player 原子状态，必须在成员开始析构前 join。
    session_.dashMerger_.reset();

    // 清空帧队列（session_.audioOutput_ 已停止，时钟 seek 状态归零，session_.clockController_ 保留供复用）
    if (session_.queueManager_->videoFrameQueue()) session_.queueManager_->videoFrameQueue()->flush();
    if (session_.queueManager_->audioFrameQueue()) session_.queueManager_->audioFrameQueue()->flush();
    if (session_.clockController_) session_.clockController_->resetSeekState();

    // 关闭使未执行的画质请求失效，递增身份但不回退序号。
    ++qualitySwitch_.requestId;
    qualitySwitch_.pending = false;
    qualitySwitch_.success = false;
    qualitySwitch_.formatId.clear();
    qualitySwitch_.error.clear();
    mediaInfo_.reset();
    failedDashSeekSerial_.store(-1);
    filePath_.clear();
    currentSourceUrl_.clear();
    currentSourceIsNetwork_ = false;
    liveReopenPath_.clear();
    liveReopenHeaders_.clear();
    liveReopenCookies_.clear();
    liveReopenCctvProtection_ = CctvProtectionMode::None;
    liveReopenDuration_ = 0.0;
    duration_ = 0.0;
    lastRenderedPTS_.store(0.0);
    droppedFrames_.store(0);
    currentFPS_.store(0.0);
    isImageMode_ = false;
    isLiveStream_ = false;
    prebuffering_.store(false);
    firstFrameSerial_.store(-1);
    firstFrameSignaled_.store(false);

    // 重置音频相关统计
    audioUnderrunCount_.store(0);
    audioPausedForSeek_.store(false);
    allowAudioClockRebase_.store(false);
    cancelSeekAlignment();
    dashSeekGeneration_.fetch_add(1, std::memory_order_release);
    audioQueueDepth_.store(0);
    audioBufferDelay_ = 0.0;
}


void Player::logRecordingWriteLatencyIfEnabled() {
    if (!session_.recordingService_) return;
    if (!Config::getInstance().read(&Config::Settings::recordWriteLatencyStats)) return;
    // 只能在 demux 线程完成封口后读取：写入发生在该线程，过早读取会漏掉尾部样本。
    LOG_INFO("Recording write latency video: " +
             WriteLatency::format(session_.recordingService_->videoWriteLatencySummary()));
    LOG_INFO("Recording write latency audio: " +
             WriteLatency::format(session_.recordingService_->audioWriteLatencySummary()));
    session_.recordingService_->resetWriteLatency();
}


std::unique_ptr<AudioOutput> Player::prepareAudioOutput(AudioDecoder& decoder) {
    AudioOutput::AudioFormat format;
    format.sampleRate = decoder.getSampleRate();
    format.channels = decoder.getChannels();
    format.bitsPerSample = 16;
    if (format.sampleRate <= 0 || format.channels <= 0) return {};
    auto output = std::make_unique<AudioOutput>();
    if (!output->init(format, [this](uint8_t* buffer, size_t size) {
            return audioOutputCallback(buffer, size);
        })) return {};
    return output;
}

bool Player::initAudioOutput(std::unique_ptr<AudioOutput> prepared) {
    // 仅在 Worker 启动前（或旧回调及 Worker 已退出后）确定最终播放拓扑。
    session_.audioOutput_.reset();
    audioSampleRate_ = audioChannels_ = 0;
    audioBufferDelay_ = 0.0;
    session_.clockController_->avSync()->setClockType(ClockType::EXTERNAL_CLOCK);
    if (session_.audioDecoder_) {
        AudioOutput::AudioFormat format;
        format.sampleRate = session_.audioDecoder_->getSampleRate();
        format.channels = session_.audioDecoder_->getChannels();
        session_.audioOutput_ = prepared ? std::move(prepared) : prepareAudioOutput(*session_.audioDecoder_);
        if (session_.audioOutput_) {
            const size_t frames = session_.audioOutput_->bufferCapacity() / (format.channels * sizeof(int16_t));
            audioCoverageStarts_.resize(frames);
            audioCoverageEnds_.resize(frames);
            audioCoverageCount_ = audioSubmittedFrames_ = 0;
            session_.clockController_->avSync()->prepareAudioCoverage(frames * 8);
            session_.audioOutput_->setSubmitCallback([this](size_t offset, size_t count, double delay) {
                std::lock_guard<std::mutex> lock(audioCallbackMutex_);
                if (audioPausedForSeek_.load() || offset >= audioCoverageCount_) return;
                count = std::min(count, audioCoverageCount_ - offset);
                session_.clockController_->avSync()->submitAudioCoverage(audioCoverageStarts_.data() + offset,
                    audioCoverageEnds_.data() + offset, count, audioSampleRate_, delay);
                audioSubmittedFrames_ = std::max(audioSubmittedFrames_, offset + count);
#ifdef FLUX_SEEK_PROBE
                if (count && !Probe::firstAudio.load()) Probe::firstAudio.store(true);
                if (count && Probe::current && !Probe::current->ta) {
                    Probe::current->ta = steadyNowNs();
                    Probe::current->audio = audioCoverageStarts_[offset];
                    Probe::audioCount.fetch_add(1);
                }
#endif
                if (count && !seekState_.audioAligned()) markSeekAudioAligned(audioCoverageStarts_[offset]);
            });
            audioSampleRate_ = format.sampleRate;
            audioChannels_ = format.channels;
            session_.audioOutput_->setVolume(muted_.load() ? 0.0f : volume_.load());
            session_.clockController_->avSync()->setClockType(ClockType::AUDIO_CLOCK);
        }
    }
    hasAudioStream_ = (session_.audioOutput_ != nullptr);
    if (hasAudioStream_) return true;
    return disableAudioPlayback();
}

bool Player::disableAudioPlayback() {
    if (session_.audioOutput_) { session_.audioOutput_->stop(); session_.audioOutput_.reset(); }
    hasAudioStream_ = false;
    audioResumePending_.store(false);
    audioSampleRate_ = audioChannels_ = 0;
    audioBufferDelay_ = 0.0;
    session_.clockController_->avSync()->setClockType(ClockType::EXTERNAL_CLOCK);
    // 源音轨仍由 Demuxer 保留供录制/媒体信息使用；只拆除无人消费的播放分支。
    // 输入已停止，释放最后一次回调持有的引用和工作区。
    audioCoverageStarts_.clear();
    audioCoverageEnds_.clear();
    audioCoverageCount_ = 0;
    session_.audioDecoder_.reset();
    session_.queueManager_->disableAudio();
    audioDrainedEof_.store(true);
    seekState_.markAudioAligned(seekState_.generation());
    audioPausedForSeek_.store(false);
    audioDeviceFlushReady_.store(true);
    allowAudioClockRebase_.store(false);
    pendingAudioOffset_.store(0);
    pendingAudioToken_ = {};
    audioCatchupTargetPTS_.store(-1.0);
    audioQueueDepth_.store(0);
    audioUnderrunCount_.store(0);
    if (!hasVideoStream_) {
        LOG_ERROR("Audio-only input has no usable audio decoder/output");
        return false;
    }
    if (session_.demuxer_->getAudioStreamIndex() >= 0) {
        LOG_WARN("Audio playback unavailable; continuing video with external clock");
        host_->notifyAudioUnavailable();
    }
    return true;
}

bool Player::activateAudioOutput() {
    if (!session_.audioOutput_) return true;
    const bool ok = session_.audioOutput_->isPlaying() ? session_.audioOutput_->resume() : session_.audioOutput_->start();
    if (ok) return true;
    return handleAudioOutputFailure();
}

bool Player::handleAudioOutputFailure() {
    const bool wasPaused = isPaused();
    const double position = getCurrentTime();
    cancelQualityCandidate(false);
    qualitySwitch_.pending = false;
    qualitySwitch_.success = false;
    qualitySwitch_.error = "音频故障使候选失效";
    // 先停设备回调，再取消/join；拆除音频分支只发生在所有使用者退出之后。
    shouldQuit_.store(true);
    if (session_.audioOutput_) session_.audioOutput_->stop();
    joinWorkerThreads(/*abortQueues=*/true);
    if (!hasVideoStream_ || !session_.demuxer_ || !disableAudioPlayback()) {
        session_.clockController_->avSync()->pause();
        setState(PlayerState::ERRORED);
        triggerError("Audio output failed; no usable video playback remains");
        return false;
    }
    session_.ptsNormalizer_->setHasAudioStream(false);
    session_.clockController_->resetSeekState();
    cancelSeekAlignment();
    session_.clockController_->avSync()->seekTo(position);
    if (wasPaused) session_.clockController_->avSync()->pause();
    else session_.clockController_->avSync()->resume();
    // 已停止旧使用者；重启前先清门控，重启后经完整 Seek 事务建立新 serial/落点。
    shouldQuit_.store(false);
    startWorkerThreads();
    if (!isLiveStream_) seekInternal(position);
    else if (lastExtractedInfo_.isDash) {
        std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);
        session_.demuxWorker_->postSeek(position, seekState_.generation());
    }
    if (wasPaused) session_.clockController_->avSync()->pause();
    else session_.clockController_->avSync()->resume();
    setState(wasPaused ? PlayerState::PAUSED : PlayerState::PLAYING);
    LOG_WARN("Audio device failed; continuing video with external clock");
    return true;
}

bool Player::initDecoders() {
    LOG_INFO("Initializing decoders");

    // 初始化视频解码器（纯音频模式跳过）
    if (!audioOnly_) {
        session_.videoDecoder_ = std::make_unique<VideoDecoder>();
        AVCodecParameters* videoParams = session_.demuxer_->getVideoCodecParams();
        AVStream* videoStream = session_.demuxer_->getVideoStream();
        const double fps = session_.demuxer_->getFrameRate();
        if (!session_.videoDecoder_->init(videoParams, videoStream->time_base)) {
            LOG_ERROR("Failed to initialize video decoder");
            return false;
        }

        videoWidth_ = session_.videoDecoder_->getWidth();
        videoHeight_ = session_.videoDecoder_->getHeight();
        videoFrameInterval_ = (fps > 0) ? (1.0 / fps) : 0.04;  // 默认 25fps
        LOG_INFO("Video resolution: " + std::to_string(videoWidth_) + "x" +
                 std::to_string(videoHeight_) +
                 ", frame interval: " + std::to_string(videoFrameInterval_) + "s");
    }

    // 初始化音频解码器（如果有音频流）
    if (session_.demuxer_->getAudioStreamIndex() >= 0) {
        session_.audioDecoder_ = std::make_unique<AudioDecoder>();
        AVCodecParameters* audioParams = session_.demuxer_->getAudioCodecParams();
        AVStream* audioStream = session_.demuxer_->getAudioStream();

        if (!session_.audioDecoder_->init(audioParams, audioStream->time_base)) {
            LOG_WARN("Failed to initialize audio decoder");
            session_.audioDecoder_.reset();
        } else {
            LOG_INFO("Audio decoder initialized successfully");
        }
    }

    // 保留已选字幕的解码能力，显示开关由 Controller 控制，运行时无需重开文件。
    // 字幕初始化失败不影响音视频播放，仅置空 session_.subtitleDecoder_ 使渲染层不再工作
    if (session_.demuxer_->getSubtitleStreamIndex() >= 0) {
        AVCodecParameters* subParams = session_.demuxer_->getSubtitleCodecParams();
        AVStream* subStream = session_.demuxer_->getSubtitleStream();

        if (subParams && subStream) {
            auto decoder = std::make_unique<SubtitleDecoder>();
            if (decoder->init(subParams, subStream->time_base)) {
                session_.subtitleDecoder_ = std::move(decoder);
                session_.subtitleManager_ = std::make_unique<SubtitleManager>();
                LOG_INFO("Subtitle decoder initialized successfully");
            } else {
                LOG_WARN("Failed to initialize subtitle decoder, subtitles disabled");
            }
        }
    }

    // 此处先记录解码能力；initAudioOutput 随后在 Worker 启动前确定最终音频播放分支。
    // EOF/Seek/直播等待只读最终拓扑，不以源音轨是否存在为准。
    hasVideoStream_ = (session_.videoDecoder_ != nullptr);
    hasAudioStream_ = (session_.audioDecoder_ != nullptr);

    if (hasVideoStream_ && session_.queueManager_->videoPacketQueue()) {
        AVStream* vs = session_.demuxer_->getVideoStream();
        if (vs) session_.queueManager_->videoPacketQueue()->setTimeBase(vs->time_base);
    } else {
        // 无视频解码器：不需要视频 packet 队列（纯音频模式或视频流缺失）
        session_.queueManager_->disableVideoPackets();
    }
    if (hasAudioStream_ && session_.queueManager_->audioPacketQueue()) {
        AVStream* as = session_.demuxer_->getAudioStream();
        if (as) session_.queueManager_->audioPacketQueue()->setTimeBase(as->time_base);
    } else {
        // 音频解码器初始化失败：丢弃音频 packet 队列，不创建音频 decode 线程
        session_.queueManager_->disableAudioPackets();
    }

    LOG_INFO("Decoders initialized successfully");
    return true;
}

size_t Player::audioOutputCallback(uint8_t* buffer, size_t bufferSize) {
    // 与 seek flush 串行化。锁覆盖“取 frame + 更新 AClock”完整事务，确保 seek 返回后
    // 不会再有 seek 前回调把旧 PTS 写回 AVSync。
    std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);
    // 参数验证
    audioCoverageCount_ = 0;
    audioSubmittedFrames_ = 0;
    if (!buffer || bufferSize == 0) return 0;
    std::memset(buffer, 0, bufferSize);

    // seek 门控或直播起播预缓冲期间只交付静音：不消费队列、不推进 AClock，
    // 避免首帧尚未建立时主时钟先跑走，起播后把真实音视频误判为过期。
    if (audioPausedForSeek_.load(std::memory_order_acquire) ||
        (isLiveStream_ && prebuffering_.load())) {
        std::memset(buffer, 0, bufferSize);
        return bufferSize;
    }

    if (!session_.audioDecoder_ || audioSampleRate_ == 0 || audioChannels_ == 0) {
        // 音频解码器未初始化，填充静音
        std::memset(buffer, 0, bufferSize);
        return bufferSize;
    }

    const size_t frames = bufferSize / (audioChannels_ * sizeof(int16_t));
    auto* queue = session_.queueManager_->audioFrameQueue();
    if (queue && frames <= audioCoverageStarts_.size()) {
        audioCoverageCount_ = queue->renderAudio(buffer, frames, audioChannels_, audioSampleRate_,
            1.0, audioCoverageStarts_.data(), audioCoverageEnds_.data());
        audioQueueDepth_.store(queue->size());
    }
    if (audioCoverageCount_ < frames) audioUnderrunCount_.fetch_add(1);
    return bufferSize;
}

// 录制控制

void Player::startVideoRecording() {
    commandQueue_->post(std::make_unique<StartRecordingCommand>(true));
}

void Player::stopVideoRecording() {
    commandQueue_->post(std::make_unique<StopRecordingCommand>(true));
}

void Player::startAudioRecording() {
    commandQueue_->post(std::make_unique<StartRecordingCommand>(false));
}

void Player::stopAudioRecording() {
    commandQueue_->post(std::make_unique<StopRecordingCommand>(false));
}

bool Player::isVideoRecording() const {
    return session_.recordingService_ ? session_.recordingService_->isVideoRecording() : false;
}

bool Player::isAudioRecording() const {
    return session_.recordingService_ ? session_.recordingService_->isAudioRecording() : false;
}

double Player::getVideoRecordingTime() const {
    return session_.recordingService_ ? session_.recordingService_->getVideoRecordingTime() : 0.0;
}

double Player::getAudioRecordingTime() const {
    return session_.recordingService_ ? session_.recordingService_->getAudioRecordingTime() : 0.0;
}

int64_t Player::getVideoRecordingSize() const {
    return session_.recordingService_ ? session_.recordingService_->getVideoRecordingSize() : 0;
}

int64_t Player::getAudioRecordingSize() const {
    return session_.recordingService_ ? session_.recordingService_->getAudioRecordingSize() : 0;
}

bool Player::shouldDropFrameForSpeed(const AVFrame* avFrame, double rate) {
    if (rate <= 1.0 || !avFrame) return false;

    // 永不丢弃 I 帧（关键帧是解码基准，丢弃会导致后续帧无法正确解码）
    // FFmpeg 6.0+ 移除了 key_frame 字段，改用 AV_FRAME_FLAG_KEY 标志位
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 7, 100)
    if (avFrame->flags & AV_FRAME_FLAG_KEY) return false;
#else
    if (avFrame->key_frame) return false;
#endif

    // 判断是否启用高倍数抽帧：本地文件 + 硬件加速 + 高倍数（>=2x）
    const bool hwAccelEnabled = avFrame->format == AV_PIX_FMT_VIDEOTOOLBOX || avFrame->format == AV_PIX_FMT_D3D11;
    bool useHighSpeedSkip = isLocalFile_ && hwAccelEnabled && (rate >= 2.0);

    // 调试日志：首次8倍速时打印条件
    static bool logged8x = false;
    if (rate >= 8.0 && !logged8x) {
        LOG_INFO("🔍 High-speed drop check: isLocalFile=" + std::to_string(isLocalFile_) +
                 " hwAccel=" + std::to_string(hwAccelEnabled) +
                 " rate=" + std::to_string(rate) +
                 " useHighSpeedSkip=" + std::to_string(useHighSpeedSkip));
        logged8x = true;
    }

    if (useHighSpeedSkip) {
        // 高倍数智能抽帧：按固定间隔保留帧，保持原视频fps渲染
        // 例如：2x时每2帧保留1帧，4x时每4帧保留1帧，8x时每8帧保留1帧
        int skipInterval = static_cast<int>(std::floor(rate));
        frameRenderCounter_++;

        // B 帧：优先丢弃（双向预测帧不被其他帧依赖）
        if (avFrame->pict_type == AV_PICTURE_TYPE_B) {
            return (frameRenderCounter_ % skipInterval) != 0;
        }

        // P 帧：按间隔保留（前向预测帧，保留部分以保持画面连贯）
        if (avFrame->pict_type == AV_PICTURE_TYPE_P) {
            return (frameRenderCounter_ % skipInterval) != 0;
        }
    } else {
        // 低倍数（<2x）或网络流：原有概率丢帧逻辑
        // B 帧按概率丢弃（双向预测帧不被其他帧依赖，丢弃无副作用）
        // 丢弃概率 = (rate - 1.0) / rate：1.25x→20%, 1.5x→33%, 2.0x→50%
        if (avFrame->pict_type == AV_PICTURE_TYPE_B) {
            uint64_t threshold = static_cast<uint64_t>((rate - 1.0) / rate * 100);
            return (frameDropCounter_++ % 100) < threshold;
        }

        // P 帧仅在 2.0x 时以 25% 概率丢弃
        if (avFrame->pict_type == AV_PICTURE_TYPE_P && rate >= kPFrameDropMinRate) {
            return (frameDropCounter_++ % kPFrameDropInterval) == 0;
        }
    }

    return false;
}

bool Player::switchQuality(const std::string& formatId, double seekTime) {
    // 主线程入口；返回值只表示接单，完成结果由带请求 ID 的快照发布。
    const auto state = getState();
    if (lastPageUrl_.empty() || formatId.empty() || !std::isfinite(seekTime) ||
        seekTime < 0.0 || seekTime >= static_cast<double>(INT64_MAX / AV_TIME_BASE) ||
        shouldQuit_.load() || pausedForQualityInstall_ ||
        (state != PlayerState::PLAYING && state != PlayerState::PAUSED)) return false;
    const auto& qualities = lastExtractedInfo_.qualities;
    if (std::none_of(qualities.begin(), qualities.end(), [&](const auto& q) {
            return q.formatId == formatId;
        })) return false;
    if (qualitySwitch_.pending && qualitySwitch_.formatId == formatId) return true;
    cancelQualityCandidate(false);
    ++qualitySwitch_.requestId;
    qualitySwitch_.pending = true;
    qualitySwitch_.success = false;
    qualitySwitch_.formatId = formatId;
    qualitySwitch_.error.clear();
    commandQueue_->post(std::make_unique<SwitchQualityCommand>(
        formatId, seekTime, qualitySwitch_.requestId));
    return true;
}

/**
 * 纯音频模式：提取内嵌封面图并上传到渲染器
 * 优先使用 AV_DISPOSITION_ATTACHED_PIC，无封面时加载 source/pic2.png 兜底
 */
void Player::loadCoverImage() {
    if (!host_->ready() || !session_.demuxer_) return;

    int w = 0, h = 0;
    uint8_t* rgba = nullptr;

    // 遍历流，查找内嵌封面（MP3/FLAC 的 ID3 封面标记为 ATTACHED_PIC）
    AVFormatContext* fmtCtx = session_.demuxer_->getFormatContext();
    for (unsigned i = 0; i < fmtCtx->nb_streams && !rgba; i++) {
        AVStream* st = fmtCtx->streams[i];
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            AVPacket& pic = st->attached_pic;
            rgba = decodeImageToRGBA(pic.data, pic.size, st->codecpar->codec_id, &w, &h);
            if (rgba) LOG_INFO("Cover image loaded from embedded attached_pic");
        }
    }

    // 兜底：加载 pic2.png
    if (!rgba) {
        std::string fallbackPath = Config::getInstance().getResourcePath("pic2.png");
        rgba = loadImageFileToRGBA(fallbackPath, &w, &h);
        if (rgba) {
            LOG_INFO("Cover image loaded from fallback: " + fallbackPath);
        } else {
            LOG_WARN("No cover image available, audio-only mode will show black screen");
            return;
        }
    }

    host_->uploadCover(rgba, w, h);
    av_free(rgba);
}

// 命令队列与控制流

void Player::notifyRecordingErrors() {
    if (session_.recordingService_) {
        const unsigned errors = session_.recordingService_->takeErrors();
        if (errors & 12u) {
            const char* message = (errors & 12u) == 12u ? "写入过慢，录像和录音已停止，正在保存已接收的数据。" :
                (errors & 4u) ? "写入过慢，录像已停止，正在保存已接收的数据。" :
                                "写入过慢，录音已停止，正在保存已接收的数据。";
            triggerError(message);
            host_->notifyRecordingOverload(message);
        }
        if ((errors & 1u) != 0) {
            triggerError("录像启动、写入或封口失败");
            host_->notifyRecordingFailure(true);
        }
        if ((errors & 2u) != 0) {
            triggerError("录音启动、写入或封口失败");
            host_->notifyRecordingFailure(false);
        }
    }
}

void Player::pumpCommands() {
    notifyRecordingErrors();
    // 取走本帧投递的全部命令，锁外串行执行。
    if (!commandQueue_) return;
    auto commands = commandQueue_->drain();

    // 串行执行所有命令（锁外执行，避免持锁跑重活）
    for (size_t i = 0; i < commands.size(); ++i) {
        auto& cmd = commands[i];
        if (!cmd) continue;
        // 同一轮内连续的 Seek 只执行最后一次，不能跨越暂停、切源等命令合并。
        if (i + 1 < commands.size() && dynamic_cast<SeekCommand*>(cmd.get()) &&
            dynamic_cast<SeekCommand*>(commands[i + 1].get())) continue;
        // 剩余数量含当前条：执行体据此判断“后面是否还有更新的同类请求”。
        commandsRemainingInBatch_ = static_cast<int>(commands.size() - i);
        cmd->execute(*this);
    }
    commandsRemainingInBatch_ = 0;
    pollTrackCandidate();
    pollQualityCandidate();
    checkSeekProgress();
    const int failedSerial = failedDashSeekSerial_.exchange(-1);
    const auto& videoPackets = session_.queueManager_->videoPacketQueue();
    const auto& packets = videoPackets ? videoPackets : session_.queueManager_->audioPacketQueue();
    if (!shouldQuit_.load() && failedSerial >= 0 && packets && packets->serial() == failedSerial) {
        triggerError("DASH 流 seek 失败，请重试");
    }
    const int firstSerial = firstFrameSerial_.exchange(-1);
    if (!shouldQuit_.load() && firstSerial >= 0 && videoPackets && videoPackets->serial() == firstSerial &&
        !firstFrameSignaled_.exchange(true)) {
        if (firstFrameCallback_) firstFrameCallback_();
    }
    if (!shouldQuit_.load() && !pausedForQualityInstall_ && session_.audioOutput_ && session_.audioOutput_->hasFailed()) {
        handleAudioOutputFailure();
    }
}

// 命令 execute() 调用的内部执行方法
//
// 公开方法投递命令，命令 execute() 调用这些 *Internal() 方法真正落地。
// 后续阶段公开方法会改为「投递命令」，命令 execute() 调用 *Internal() 真正落地。

bool Player::isAudioPlaybackDrainedLocked() const {
    return audioDrainedEof_.load() &&
        (!session_.queueManager_->audioFrameQueue() || session_.queueManager_->audioFrameQueue()->numReadable() == 0) &&
        audioSubmittedFrames_ >= audioCoverageCount_ &&
        !session_.clockController_->avSync()->hasPendingAudioCoverage();
}

void Player::checkSeekProgress() {
    bool timedOut = false;
    {
        // 与 Seek 发布、解码完成及设备提交同锁，不能用上一代 EOF 解除新门控。
        std::lock_guard<std::mutex> lock(audioCallbackMutex_);
        auto* sync = session_.clockController_->avSync();
        // 同一次加锁内导出请求状态，避免逐字段读取时被 Worker 插队。
        // 其余播放侧字段在此快照内补齐，保持不变。
        auto state = seekState_.snapshot([&](SeekState::Snapshot& s) {
            s.shouldQuit = shouldQuit_.load();
            s.isLiveStream = isLiveStream_;
            s.hasVideoStream = hasVideoStream_;
            s.hasAudioStream = hasAudioStream_;
            s.videoEnded = videoDrainedEof_.load() &&
                (!session_.queueManager_->videoFrameQueue() ||
                 session_.queueManager_->videoFrameQueue()->numReadable() == 0);
            s.audioEnded = hasAudioStream_ && isAudioPlaybackDrainedLocked();
            s.isPaused = isPaused();
            s.audioBuffered =
                session_.queueManager_->audioFrameQueue() && session_.queueManager_->audioFrameQueue()->numReadable() > 0;
            s.audioPendingSubmit = audioSubmittedFrames_ < audioCoverageCount_;
            s.audioCoveragePending = sync->hasPendingAudioCoverage();
            s.audioClockActive = sync->getClockType() == ClockType::AUDIO_CLOCK;
            s.seekTimedOut = session_.clockController_->isSeekTimedOut(seekTimeoutSeconds());
        });

        if (state.demuxReady && state.videoEnded && !state.videoReady) {
            // 目标已越过视频尾部，没有可呈现的帧，不能让剩余音轨永久等待。
            seekState_.markVideoAligned(state.generation);
            seekState_.markPresented(state.generation);
            seekFirstFrameStartNs_.store(0);
            session_.clockController_->finishSeekToTarget();
        }
        if (state.demuxReady && state.audioEnded && !state.audioReady)
            seekState_.markAudioAligned(state.generation);
        if (audioPausedForSeek_.load() && audioDeviceFlushReady_.load() && SeekCoordinator::canResumeAudio(state)) {
            sync->updateAudioClock(currentAudioFramePTS_.load());
            releaseAudioSeekGateLocked();
            return;
        }

        // 完成判定规则集中在 SeekCoordinator，执行副作用仍留在本线程。
        const auto result = SeekCoordinator::evaluate(
            state, lastRenderedPTS_.load(), sync->getAudioClock());
        switch (result.decision) {
        case SeekCoordinator::Decision::Idle:
        case SeekCoordinator::Decision::Waiting:
            return;
        case SeekCoordinator::Decision::Completed:
            if (!hasVideoStream_) {
                const auto line = seekState_.finishTiming(state.generation, 0, steadyNowNs(), sync->getAudioClock());
                if (!line.empty()) LOG_INFO(line);
            }
            return;
        case SeekCoordinator::Decision::AudioDrained:
            // 不把 EOF 伪装成音频对齐。视频落点来自本代实际入队帧；普通尾部续播
            // 还保留已消费音频覆盖的尾端，避免回退。seekTo 保留暂停和倍速。
            sync->seekTo(result.externalPosition);
            sync->setClockType(ClockType::EXTERNAL_CLOCK);
            releaseAudioSeekGateLocked();
            LOG_INFO("Audio drained: continue video with external clock at " +
                     std::to_string(result.externalPosition));
            return;
        case SeekCoordinator::Decision::TimedOut:
            {
                // 没有 EOF 证据就不解除门控/发布对齐，也不让静音推进媒体时钟。
                audioPausedForSeek_.store(hasAudioStream_);
                audioResumePending_.store(false);
                shouldQuit_.store(true, std::memory_order_release);
                session_.queueManager_->abortAll();
                timedOut = true;
            }
            break;  // 退出 switch，释放回调锁后再暂停设备并发布错误。
        }
    }
    if (timedOut) {
        // 设备及外部回调不能在 audioCallbackMutex_ 内调用。
        if (session_.audioOutput_ && !session_.audioOutput_->pause())
            LOG_WARN("Audio device pause failed after Seek timeout");
        session_.clockController_->avSync()->pause();
        setState(PlayerState::ERRORED);
        triggerError("Seek alignment timed out: required media data did not arrive");
    }
}

bool Player::markSeekVideoAligned(uint64_t requestId, double pts) {
    if (!seekState_.markVideoAligned(requestId, pts)) return false;
    if (std::isfinite(pts)) lastRenderedPTS_.store(pts);
    return true;
}

void Player::markSeekAudioAligned(double pts) {
    seekState_.markAudioAligned(audioSeekId_, pts);
}

void Player::cancelSeekAlignment() {
    seekFirstFrameStartNs_.store(0);
    seekState_.cancelAll();
}

bool Player::releaseAudioSeekGate() {
    // Worker 只解除门控，设备恢复统一留给主线程（含画质安装事务后的安全边界）。
    std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);
    return releaseAudioSeekGateLocked();
}

bool Player::releaseAudioSeekGateLocked() {
    if (!audioDeviceFlushReady_.load(std::memory_order_acquire)) return false;
    if (!audioPausedForSeek_.exchange(false, std::memory_order_acq_rel)) return false;
    audioResumePending_.store(true, std::memory_order_release);
    return true;
}

void Player::seekInternal(double seconds, int64_t requestNs, bool retry) {
    const auto commandNs = steadyNowNs();
    if (stateManager_->current() == PlayerState::IDLE || stateManager_->current() == PlayerState::ERRORED) {
        LOG_WARN("Cannot seek: invalid state");
        return;
    }

    // 实时流不支持 seek 操作
    if (isLiveStream_) {
        LOG_WARN("Cannot seek: live stream does not support seek operation");
        return;
    }

    // 非有限输入不能进入微秒整数转换，也不能污染 UI/时钟目标。
    if (!std::isfinite(seconds) || seconds >= static_cast<double>(INT64_MAX) / 1000000.0) {
        LOG_WARN("Cannot seek: non-finite or out-of-range target");
        return;
    }
    // 先按时长钳制再判重：否则“拖到末尾外再拖回”会被钳成同一目标而整体丢弃。
    seconds = SeekCoordinator::clampTarget(seconds, duration_);

    // 同一批里后面还有命令：它代表更新的用户意图，当前这条不能因为“目标与上一条
    // 相同”而被丢弃（拖动末尾外→→中间的中间值可能正好等于钳制后的端点）。
    // 用本批剩余计数判断，不能查队列——命令 drain 后已离开队列。
    const bool superseded = commandsRemainingInBatch_ > 1;
    LOG_DEBUG("Seek accepted: " + std::to_string(seconds) + " batch=" +
              std::to_string(commandsRemainingInBatch_));

    // Slider release can repeat the last dispatched target. While alignment is
    // pending, that duplicate must not flush the new queues or interrupt HLS I/O.
    // 落在时长端点的目标除外：上一条被钳制到末尾时，拖回中间的中间值会与端点重合。
    const bool recoverDash = session_.demuxWorker_ && session_.demuxWorker_->needsDashRecovery();
    if (!recoverDash && !retry && !superseded && seekState_.shouldIgnoreDuplicate(seconds, duration_)) {
        LOG_DEBUG("Ignoring duplicate pending seek: " + std::to_string(seconds));
        return;
    }

    if (qualitySwitch_.pending) {
        // 只使旧位置候选失效，保留请求 ID/目标画质；退出后按最新 Seek 位置重建。
        cancelQualityCandidate(false);
        LOG_INFO("Seek retargets pending quality: " + qualitySwitch_.formatId);
    }
    LOG_INFO("Player::seekInternal() - seconds=" + std::to_string(seconds));
    const auto seekStarted = requestNs ? requestNs : commandNs;
    LOG_INFO("  lastRenderedPTS before=" + std::to_string(lastRenderedPTS_.load()));

    // 只复用已确认的连续前向窗口，包队列总时长不能证明两路均有可用落点。
    bool forwardDecode = false;
    const double current = getCurrentTime();
    bool reuse = !recoverDash && !retry && !superseded && session_.demuxWorker_ && hasVideoStream_ && !isImageMode_ &&
        (isPlaying() || isPaused()) && !qualitySwitch_.pending && !pausedForQualityInstall_ &&
        !prebuffering_.load() && !shouldQuit_.load() && !seekState_.pending() &&
        !seekFirstFrameStartNs_.load() && !session_.clockController_->isDecodingToTarget() &&
        !audioPausedForSeek_.load() && audioCatchupTargetPTS_.load() < 0.0 &&
        !isVideoRecording() && !isAudioRecording() &&
        playbackRate_.load() == 1.0 && seconds > current && seconds - current <= 2.0 &&
        seconds < duration_ && session_.queueManager_->videoPacketQueue() &&
        session_.queueManager_->videoFrameQueue() &&
        (!hasAudioStream_ || (session_.audioOutput_ && session_.queueManager_->audioFrameQueue()));
#ifdef FLUX_SEEK_PROBE
    reuse = reuse && !Probe::stallInput;
#endif
    {
        // 门控必须早于 pauseAndFlush 可见；否则 decode 线程可能在平台 Reset 尚未完成时
        // 恢复设备，随后 Reset 再把刚恢复的 AudioQueue 置空/暂停。
        std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);
        audioDeviceFlushReady_.store(false, std::memory_order_release);
        audioPausedForSeek_.store(hasAudioStream_, std::memory_order_release);
    }
#ifdef FLUX_SEEK_PROBE
    const auto beforeId = seekState_.generation();
    auto* packets = session_.queueManager_->audioPacketQueue();
    const int beforeSerial = packets ? packets->serial() : -1;
    const bool flushFailed = session_.audioOutput_ && (Probe::failFlush || !session_.audioOutput_->pauseAndFlush());
#else
    const bool flushFailed = session_.audioOutput_ && !session_.audioOutput_->pauseAndFlush();
#endif
    if (flushFailed) {
        // Reset 未确认成功时保持门控，绝不发布新目标/代际或恢复旧 PCM。
        setState(PlayerState::ERRORED);
        shouldQuit_.store(true);
        triggerError("Seek failed: audio device cache could not be cleared");
#ifdef FLUX_SEEK_PROBE
        Probe::flushRejected = Probe::failFlush && packets && packets->serial() == beforeSerial &&
            seekState_.generation() == beforeId && audioPausedForSeek_.load() &&
            !audioDeviceFlushReady_.load();
#endif
        return;
    }
    // 与音频回调串行化后再发布目标与清队列，保证所有 seek 前回调已经结束。
    {
        std::lock_guard<std::mutex> callbackLock(audioCallbackMutex_);

        // 旧 Seek 可能在设备清缓存期间完成；在发布新目标的同一临界区重建门控，
        // 并丢弃旧完成留下的设备恢复意图。
        audioPausedForSeek_.store(hasAudioStream_, std::memory_order_release);
        audioResumePending_.store(false, std::memory_order_release);
        double queuedPTS = 0.0;
        auto* video = session_.queueManager_->videoFrameQueue();
        const bool canAdvance = reuse && !shouldQuit_.load();
        reuse = canAdvance && seconds - current <= 0.250;
#ifdef FLUX_SEEK_PROBE
        reuse = reuse && !Probe::checkSeekPixels;
#endif
        reuse = reuse && video->trySeekForward(seconds, queuedPTS,
            hasAudioStream_ ? session_.queueManager_->audioFrameQueue() : nullptr,
            audioSampleRate_, audioChannels_);
        // 先发布目标，再投递 pending seek，随后建立 packet serial 边界并清 frame queue。
        // 顺序不能反过来：若先 flush、后 postSeek，demux 正好在两者之间读完一个旧 packet，
        // pending 仍为 false，它会把旧 packet 按 flush 后的新 serial 入队。
        lastRenderedPTS_.store(seconds);
        seekFirstFrameStartNs_.store(hasVideoStream_ ? seekStarted : 0);
        // 发布目标与分支就绪状态，并拿到本次请求的代际；Worker 的完成通知需对它核对。
        audioSeekId_ = seekState_.begin(seconds, hasVideoStream_, hasAudioStream_, seekStarted, commandNs, retry);
        if (canAdvance && !reuse && (!currentSourceIsNetwork_ || lastExtractedInfo_.isDash || cachedInput())) {
            auto* v = session_.queueManager_->videoPacketQueue();
            auto* a = session_.queueManager_->audioPacketQueue();
            forwardDecode = v->coversForward(current, seconds, lastExtractedInfo_.isDash) &&
                (!hasAudioStream_ || (a && a->coversForward(current, seconds)));
        }
#ifdef FLUX_SEEK_PROBE
        if (!retry) Probe::begin(seekStarted, commandNs, seconds);
#endif
        currentAudioFramePTS_.store(seconds);
        samplesPlayedInFrame_.store(0);
        session_.clockController_->avSync()->setClockType(
            hasAudioStream_ ? ClockType::AUDIO_CLOCK : ClockType::EXTERNAL_CLOCK);
        if (reuse) {
            seekState_.setTimingPath(audioSeekId_, "frame-cache");
            // 不进入 decodingToTarget，避免在途解码帧误认自己是本次定位首帧。
            session_.clockController_->avSync()->seekTo(seconds);
            session_.clockController_->resetSeekTimer();
            seekState_.markDemuxReady(audioSeekId_);
            markSeekVideoAligned(audioSeekId_, queuedPTS);
            if (hasAudioStream_) seekState_.markAudioPrerolled(audioSeekId_);
#ifdef FLUX_SEEK_PROBE
            if (auto* s = Probe::current) {
                s->t2 = s->t3 = steadyNowNs();
                s->queued = queuedPTS;
                s->serial = session_.queueManager_->videoPacketQueue()->serial();
                s->epoch = video->outputTag(s->serial).epoch;
                if (hasAudioStream_) s->preroll = s->t3;
            }
#endif
        } else if (forwardDecode) {
            seekState_.setTimingPath(audioSeekId_, "packet-cache");
            // 目标包尚未出队。只作废解码输出，保留包序号、解码参考链和源游标。
            session_.clockController_->avSync()->seekTo(seconds);
            session_.clockController_->startSeekToTarget(seconds);
            video->flush();
            if (hasAudioStream_) session_.queueManager_->audioFrameQueue()->flush();
            // 在发布 demuxReady 前启用音频裁剪，否则刚唤醒的生产者可能提交旧 PCM。
            audioDeviceFlushReady_.store(true, std::memory_order_release);
            seekState_.markDemuxReady(audioSeekId_);
#ifdef FLUX_SEEK_PROBE
            if (Probe::current) Probe::current->t2 = steadyNowNs();
#endif
        } else {
            session_.clockController_->startSeekToTarget(seconds);
            if (session_.demuxWorker_) {
                // postSeek 在 seekMutex 内原子发布 pending、推进 serial 并清 frame queue。
                session_.demuxWorker_->postSeek(seconds, audioSeekId_);
            }
        }
        audioDeviceFlushReady_.store(true, std::memory_order_release);
        pendingAudioOffset_.store(0);
        audioCoverageCount_ = audioSubmittedFrames_ = 0;
        audioCatchupTargetPTS_.store(-1.0);
        allowAudioClockRebase_.store(reuse && hasAudioStream_, std::memory_order_release);
        audioUnderrunCount_.store(0);
    }

    if (!session_.demuxWorker_) {
        session_.clockController_->finishSeekToTarget();
        cancelSeekAlignment();
        releaseAudioSeekGate();
        LOG_ERROR("Cannot seek: demux worker is unavailable");
        return;
    }

    LOG_INFO("  lastRenderedPTS after=" + std::to_string(lastRenderedPTS_.load()));
    LOG_INFO("  seekTarget=" + std::to_string(seconds));
    if (reuse) {
        LOG_INFO("  seek reused decoded frames, packet serial unchanged");
    } else if (forwardDecode) {
        LOG_INFO("  seek reused packet queues, decoder references preserved");
    } else {
        LOG_INFO("  seek frame queues flushed, audio output gated until target audio frame");
    }
}

void Player::pauseInternal() {
    if (pausedForQualityInstall_) { qualityInstallWantsPlaying_ = false; return; }
    if (stateManager_->current() != PlayerState::PLAYING) {
        return;
    }

    LOG_INFO("Pausing playback");
    if (session_.audioOutput_ && !session_.audioOutput_->pause()) {
        triggerError("Audio device could not pause while preserving queued audio");
        return;
    }
    session_.clockController_->avSync()->pause();
    if (session_.demuxWorker_) session_.demuxWorker_->pausePlayback();
    setState(PlayerState::PAUSED);
}

void Player::resumeInternal() {
    if (pausedForQualityInstall_) { qualityInstallWantsPlaying_ = true; return; }
    if (stateManager_->current() != PlayerState::PAUSED) {
        return;
    }

    LOG_INFO("Resuming playback");
    if (session_.demuxWorker_ && session_.demuxWorker_->beginResume()) {
        if (session_.audioOutput_ && !session_.audioOutput_->pauseAndFlush()) {
            triggerError("Could not discard paused live audio");
            return;
        }
        std::lock_guard<std::mutex> lock(audioCallbackMutex_);
        audioCoverageCount_ = audioSubmittedFrames_ = 0;
        pendingAudioOffset_.store(0);
        audioCatchupTargetPTS_.store(-1.0);
        allowAudioClockRebase_.store(true);
        rebaseLiveVideo_ = !hasAudioStream_;
        session_.demuxWorker_->resumeAtLiveEdge();
    }
    {
        std::lock_guard<std::mutex> lock(audioCallbackMutex_);
        if (seekState_.demuxReady() && (!seekState_.videoAligned() || !seekState_.audioAligned()))
            session_.clockController_->resetSeekTimer(); // 暂停中未消费的目标 PCM 在恢复后获得完整提交窗口。
    }
    session_.clockController_->avSync()->resume();
    // 新画质在暂停中安装时设备只 init，首次恢复需要 start 而非 resume。
    if (session_.audioOutput_ && !audioPausedForSeek_.load(std::memory_order_acquire)) {
        if (!activateAudioOutput()) return;
    }
    session_.clockController_->avSync()->resume(); // 设备降级可能重建时钟，确保最新 Resume 意图生效。
    setState(PlayerState::PLAYING);
}

void Player::stopInternal() {
    cancelQualityCandidate(false);
    qualitySwitch_.pending = false;
    if (stateManager_->current() == PlayerState::IDLE || stateManager_->current() == PlayerState::STOPPED) {
        return;
    }

    LOG_INFO("Stopping playback");

    userStopped_.store(true);
    shouldQuit_.store(true);

    // 停止音频输出
    if (session_.audioOutput_) {
        session_.audioOutput_->stop();
    }

    // abort 队列唤醒阻塞线程，join demux + video/audio decode 线程，再清空队列
    joinWorkerThreads(/*abortQueues=*/true);

    setState(PlayerState::STOPPED);
}

void Player::setPlaybackSpeedInternal(double speed) {
    if (!std::isfinite(speed)) return;
    // 与设备回调串行发布速率、追赶目标和帧代际；Seek 的设备调用不能持此锁。
    std::unique_lock<std::mutex> callbackLock(audioCallbackMutex_);
    double requestedSpeed = speed;
    int maxSpeed = HardwareInfo::maxSupportedPlaybackSpeed(videoWidth_, videoHeight_);
    speed = std::max(0.5, std::min(speed, static_cast<double>(maxSpeed)));
    if (std::abs(requestedSpeed - speed) > 0.001) {
        LOG_WARN("Playback speed " + std::to_string(requestedSpeed) +
                 "x exceeds hardware estimate, clamped to " + std::to_string(speed) + "x");
    }

    playbackRate_.store(speed);
    frameRenderCounter_ = 0;
    // 不 flush、不跳 Seek、不按视频时钟丢音频；队列相位和已提交覆盖保持连续。
    if (session_.clockController_) session_.clockController_->avSync()->setPlaybackRate(speed);

    // 释放旧的重采样器（如有）
    if (speedSwrContext_) {
        swr_free(reinterpret_cast<SwrContext**>(&speedSwrContext_));
        speedSwrContext_ = nullptr;
    }

    LOG_INFO("Playback speed set to " + std::to_string(speed) + "x");
}

void Player::cancelQualityCandidate(bool wait) {
    qualityPrepareGeneration_.fetch_add(1, std::memory_order_acq_rel);
    if (qualityCandidate_) qualityCandidate_->cancel.store(true, std::memory_order_release);
    if (wait) qualityCandidate_.reset();
}

void Player::switchQualityInternal(const std::string& formatId, double seekTime, uint64_t requestId) {
    if (!qualitySwitch_.pending || requestId != qualitySwitch_.requestId) return;
    // 一次只运行一个候选；新请求取消旧候选，等它异步退出再启动最新目标。
    if (qualityCandidate_ || shouldQuit_.load()) return;
    auto candidate = std::make_unique<QualityCandidate>();
    candidate->requestId = requestId;
    candidate->seekTime = isLiveStream_ ? 0.0 : seekTime;
    candidate->info = getDownloadSession(); // 主线程复制，后台不访问活跃会话数据。
    auto* task = candidate.get();
    const auto page = lastPageUrl_;
    const uint64_t generation = qualityPrepareGeneration_.load();
    try {
        task->worker = std::thread([this, task, page, formatId, generation] {
            try {
                const auto qualities = task->info.qualities;
                bool reused = false;
                for (const auto& quality : qualities) {
                    if (quality.formatId != formatId || quality.videoUrl.empty()) continue;
                    task->info.videoUrl = quality.videoUrl;
                    task->info.audioUrl = quality.audioUrl;
                    task->info.headers = quality.headers;
                    task->info.isDash = !quality.audioUrl.empty();
                    task->info.height = quality.height;
                    task->info.width = quality.width;
                    task->info.filesize = 0;
                    reused = true;
                    break;
                }
                auto prepare = [&]() {
                    if (task->cancel.load()) return false;
                    task->input = std::make_unique<Demuxer>(&task->cancel);
                    std::string url = task->info.videoUrl;
                    if (task->info.isDash) {
                        task->merger = std::make_unique<DashMerger>();
                        if (task->info.canCacheDashSeek()) task->merger->prepareSeekCache(nullptr);
                        if (!task->merger->start(url, task->info.audioUrl, task->info.headers,
                                task->seekTime, &qualityPrepareGeneration_, generation, nullptr, true, task->info.httpCookies) ||
                            !task->merger->waitReady() || task->cancel.load()) {
                            task->error = "DASH 候选准备失败";
                            return false;
                        }
                    }
                    const bool opened = task->info.isDash
                        ? task->input->openDash(*task->merger, task->info.duration)
                        : task->input->open(url, task->info.headers, task->info.duration, task->info.httpCookies, task->info.cctvProtection);
                    if (!opened || task->cancel.load()) { task->error = "候选输入打开失败"; return false; }
                    if (task->input->getVideoStreamIndex() < 0 && task->input->getAudioStreamIndex() < 0) {
                        task->error = "候选输入没有音视频轨道"; return false;
                    }
                    if (!task->info.isDash && task->seekTime > 0.0 &&
                        !task->input->seek(static_cast<int64_t>(task->seekTime * AV_TIME_BASE))) {
                        task->error = "候选输入定位失败"; return false;
                    }
                    task->info.selectedFormatId = formatId;
                    if (task->info.qualities.empty()) task->info.qualities = qualities;
                    return !task->cancel.load();
                };
                if (reused) {
                    LOG_INFO("Quality candidate: reuse extracted URL, format=" + formatId);
                    task->success = prepare();
                }
                if (!task->success && !task->cancel.load()) {
                    // 过期直链/缺少缓存只重新提取一次；先回收候选读写端，不影响旧播放。
                    task->input.reset();
                    task->merger.reset();
                    task->error.clear();
                    if (task->info.resolver == StreamResolverKind::Browser || task->info.resolver == StreamResolverKind::YtDlp || !task->info.hlsSourceUrl.empty()) {
                        task->info.selectedFormatId = formatId;
                        LOG_INFO("Quality candidate: refresh current source session");
                        task->success = MediaSourceResolver::refresh(task->info, task->error, &task->cancel) && prepare();
                    } else {
                        task->error = "当前来源没有可用画质，请重新打开网页捕获";
                    }
                }
            } catch (const std::exception& error) {
                task->error = error.what();
            }
            if (!task->success || task->cancel.load()) {
                task->input.reset();
                task->merger.reset();
            }
            task->done.store(true, std::memory_order_release);
        });
        qualityCandidate_ = std::move(candidate);
    } catch (const std::exception& error) {
        qualitySwitch_.pending = false;
        qualitySwitch_.error = error.what();
    }
}

int Player::selectedAudioOrdinal() const {
    int ordinal = 0;
    for (const auto& track : tracks_) {
        if (track.type != TrackType::Audio) continue;
        if (track.index == selectedTracks_.audioIndex) return ordinal;
        ++ordinal;
    }
    return -1;
}

bool Player::requestTrackSwitch(TrackSelection selection) {
    trackError_.clear();
    if (trackCandidate_ || qualitySwitch_.pending || isVideoRecording() || isAudioRecording() ||
        (!isPlaying() && !isPaused()) || seekState_.pending()) {
        trackError_ = "Finish recording or wait for the current operation.";
        return false;
    }
    if (!canSeekMedia() || lastExtractedInfo_.isDash || duration_ <= 0 ||
        liveReopenPath_.empty() || !selectTracks(tracks_, selection, {}, {})) {
        trackError_ = "Track switching requires a seekable, single input.";
        return false;
    }
    auto candidate = std::make_unique<TrackCandidate>();
    candidate->selection = selection;
    candidate->position = getCurrentTime();
    candidate->generation = seekState_.generation();
    // 捕获打开参数的副本。后台只处理新输入，不能读取活跃 demux 的流表。
    candidate->worker = std::thread([task = candidate.get(), path = liveReopenPath_, headers = liveReopenHeaders_,
                                     duration = liveReopenDuration_, cookies = liveReopenCookies_,
                                     protection = liveReopenCctvProtection_]() {
        auto prepare = [&]() {
            auto input = std::make_unique<Demuxer>(&task->cancel);
            input->setTrackOverrides(task->selection.audioIndex, task->selection.subtitleIndex);
            if (!input->open(path, headers, duration, cookies, protection) || input->isLiveStream()) return;
            if (auto* stream = input->getAudioStream()) {
                task->audio = std::make_unique<AudioDecoder>();
                if (!task->audio->init(stream->codecpar, stream->time_base)) return;
            }
            if (auto* stream = input->getSubtitleStream()) {
                task->subtitle = std::make_unique<SubtitleDecoder>();
                if (!task->subtitle->init(stream->codecpar, stream->time_base)) return;
            }
            if (!input->seek(static_cast<int64_t>(task->position * AV_TIME_BASE))) return;
            task->input = std::move(input);
        };
        prepare();
        task->done.store(true, std::memory_order_release);
    });
    trackCandidate_ = std::move(candidate);
    return true;
}

void Player::pollTrackCandidate() {
    if (!trackCandidate_) return;
    if (shouldQuit_.load() || qualitySwitch_.pending || isVideoRecording() || isAudioRecording() ||
        trackCandidate_->generation != seekState_.generation() || (!isPlaying() && !isPaused())) {
        trackCandidate_->cancel.store(true);
    }
    if (!trackCandidate_->done.load(std::memory_order_acquire)) return;
    auto task = std::move(trackCandidate_);
    task->worker.join();
    if (task->cancel.load()) {
        trackError_ = "Track change cancelled by another operation.";
        return;
    }
    auto& input = task->input;
    if (!input || input->getAudioStreamIndex() != task->selection.audioIndex ||
        input->getSubtitleStreamIndex() != task->selection.subtitleIndex ||
        (input->getVideoStreamIndex() >= 0) != hasVideoStream_ ||
        (hasVideoStream_ && (input->getVideoCodecParams()->codec_id != videoCodecId_ ||
                            input->getWidth() != videoWidth_ || input->getHeight() != videoHeight_)) ||
        std::abs(input->getDuration() / 1e6 - duration_) > 1.0) {
        trackError_ = "Cannot open or seek the requested track. Original track retained.";
        return;
    }
    // 相同 PCM 格式复用设备（部分后端独占设备）。新格式必须先成功打开才能提交。
    const bool changeOutput = task->audio && (!hasAudioStream_ || task->audio->getSampleRate() != audioSampleRate_ ||
                                               task->audio->getChannels() != audioChannels_);
    std::unique_ptr<AudioOutput> output;
    if (changeOutput) {
        output = prepareAudioOutput(*task->audio);
        if (!output) {
            trackError_ = "Audio device rejected this format. Original track retained.";
            return;
        }
    }
    const auto position = getCurrentTime();
    const bool paused = isPaused();
    session_.clockController_->avSync()->pause();
    audioDeviceFlushReady_.store(false);
    audioPausedForSeek_.store(true);
    if (session_.audioOutput_) {
        if (changeOutput) session_.audioOutput_->stop();
        else if (!session_.audioOutput_->pauseAndFlush()) {
            trackError_ = "Audio device reset failed.";
            handleAudioOutputFailure();
            return;
        }
    }
    joinWorkerThreads(true);
    input->bindStopFlag(&shouldQuit_);
    if (session_.videoDecoder_) session_.videoDecoder_->flush();
    prevVideoFrame_ = nullptr;
    session_.audioDecoder_ = std::move(task->audio);
    session_.subtitleDecoder_ = std::move(task->subtitle);
    session_.subtitleManager_ = session_.subtitleDecoder_ ? std::make_unique<SubtitleManager>() : nullptr;
    session_.demuxer_ = std::move(input);
    if (changeOutput) {
        if (!hasAudioStream_) {
            session_.queueManager_->reset();
            session_.queueManager_->configure(hasVideoStream_, true, 4, 10);
            if (hasVideoStream_) session_.queueManager_->videoPacketQueue()->setTimeBase(session_.demuxer_->getVideoStream()->time_base);
        }
        initAudioOutput(std::move(output));
        session_.ptsNormalizer_->setHasAudioStream(true);
    }
    if (hasAudioStream_) session_.queueManager_->audioPacketQueue()->setTimeBase(session_.demuxer_->getAudioStream()->time_base);
    snapshotMediaInfo(session_.demuxer_->getFormatContext());
    // 候选在请求时刻已定位；旧轨在准备期间继续播放，按提交时的最新时钟裁剪预滚。
    session_.clockController_->resetSeekState();
    session_.clockController_->avSync()->seekTo(position);
    session_.clockController_->startSeekToTarget(position);
    const auto now = steadyNowNs();
    lastRenderedPTS_.store(position);
    lastEnqueuedVideoPTS_.store(0);
    currentAudioFramePTS_.store(position);
    samplesPlayedInFrame_.store(0);
    audioCoverageCount_ = audioSubmittedFrames_ = 0;
    pendingAudioToken_ = {};
    audioCatchupTargetPTS_.store(-1.0);
    allowAudioClockRebase_.store(false);
    audioPausedForSeek_.store(hasAudioStream_);
    audioDeviceFlushReady_.store(true);
    seekFirstFrameStartNs_.store(hasVideoStream_ ? now : 0);
    audioSeekId_ = seekState_.begin(position, hasVideoStream_, hasAudioStream_, now, now);
    seekState_.markDemuxReady(audioSeekId_);
    shouldQuit_.store(false);
    startWorkerThreads();
    if (paused) session_.demuxWorker_->pausePlayback();
    else session_.clockController_->avSync()->resume();
    if (isLocalFile_ && !saveTrackPreferences(filePath_, selectedTracks_.audioIndex, selectedTracks_.subtitleIndex))
        trackError_ = "Track changed, but the preference could not be saved.";
}

void Player::pollQualityCandidate() {
    if (shouldQuit_.load()) { cancelQualityCandidate(false); return; }
    if (qualityCandidate_ && qualityCandidate_->done.load(std::memory_order_acquire)) {
        auto task = std::move(qualityCandidate_);
        task->worker.join();
        if (!task->cancel.load() && qualitySwitch_.pending &&
            task->requestId == qualitySwitch_.requestId) {
            if (task->success && (isPlaying() || isPaused())) {
                // 准备期间旧流保持可控；安装使用当前播放意图，GL/设备仅在主线程操作。
                task->input->bindStopFlag(&shouldQuit_);
                if (task->merger) task->merger->commitPreparedStream();
                const double installTime = isLiveStream_ ? 0.0 : getCurrentTime();
                const bool ok = installQualityStream(task->info, installTime, isPlaying(),
                    std::move(task->merger), std::move(task->input));
                qualitySwitch_.success = ok;
                qualitySwitch_.error = ok ? "" : "新管线初始化失败";
            } else {
                qualitySwitch_.success = false;
                qualitySwitch_.error = task->error.empty() ? "候选已失效" : task->error;
            }
            qualitySwitch_.pending = false;
        }
    }
    if (!qualityCandidate_ && qualitySwitch_.pending && (isPlaying() || isPaused())) {
        switchQualityInternal(qualitySwitch_.formatId, getCurrentTime(), qualitySwitch_.requestId);
    }
}

bool Player::installQualityStream(const ExtractedStream& info, double seekTime, bool wasPlaying,
                                 std::unique_ptr<DashMerger> merger, std::unique_ptr<Demuxer> input) {
    // 控制线程事务：即使状态回调重入 Pause/Resume，也只改变恢复意图。
    pausedForQualityInstall_ = true;
    qualityInstallWantsPlaying_ = wasPlaying;
    // 候选不能借用旧管线退出标志，否则 join 旧 Worker 会取消最终定位。
    input->bindStopFlag(nullptr);
    session_.clockController_->avSync()->pause();
    shouldQuit_.store(true);
    // 门控先于设备 stop；不持回调锁调用平台 API。等待旧 Worker 后才销毁回调依赖。
    audioDeviceFlushReady_.store(false);
    audioPausedForSeek_.store(true);
    if (session_.audioOutput_) session_.audioOutput_->stop();
    joinWorkerThreads(true);
    // 冻结后真正重定位候选，不靠从准备起点解码追赶。定位失败进入错误态。
    seekTime = isLiveStream_ ? 0.0 : getCurrentTime();
    bool positioned = true;
    if (!isLiveStream_) {
        if (info.isDash) {
            input.reset();
            auto positionedMerger = std::make_unique<DashMerger>();
            if (info.canCacheDashSeek()) positionedMerger->prepareSeekCache(merger.get());
            merger = std::move(positionedMerger);
            input = std::make_unique<Demuxer>();
            positioned = merger->start(info.videoUrl, info.audioUrl, info.headers, seekTime, nullptr, 0, nullptr, true, info.httpCookies) &&
                merger->waitReady() && input->openDash(*merger, info.duration);
            if (positioned) merger->commitPreparedStream();
        } else {
            positioned = input->seek(static_cast<int64_t>(seekTime * AV_TIME_BASE));
        }
    }
    if (!positioned) {
        input.reset(); merger.reset();
        // 旧输入已被中断，不能以清标志方式回滚到不确定协议状态。
        pausedForQualityInstall_ = false;
        qualityInstallWantsPlaying_ = false;
        setState(PlayerState::ERRORED);
        triggerError("Quality switch: final input positioning failed");
        return false;
    }
    input->bindStopFlag(&shouldQuit_);
    session_.audioOutput_.reset();
    // 旧录制必须在旧输入销毁前封口；丢弃尚未执行的 Start，不能带到新会话。
    if (session_.recordingService_) {
        const bool wasRecording = isVideoRecording() || isAudioRecording();
        session_.recordingService_->finishForStreamReplacement();
        if (wasRecording) host_->notifyRecordingStopped();
    }
    host_->resetRenderer();
    session_.videoDecoder_.reset();
    session_.audioDecoder_.reset();
    session_.subtitleDecoder_.reset();
    session_.subtitleManager_.reset();
    session_.demuxer_.reset();
    session_.dashMerger_.reset();
    session_.demuxer_ = std::move(input);
    session_.dashMerger_ = std::move(merger);
    session_.queueManager_->reset();
    audioOnly_ = session_.demuxer_->getVideoStreamIndex() < 0;
    isLiveStream_ = session_.demuxer_->isLiveStream();
    duration_ = session_.demuxer_->getDuration() / 1000000.0;
    constexpr int kVideoFrames = 4, kAudioFrames = 10;
    constexpr int kLiveVideoFrames = 3, kLiveAudioFrames = 8; // 保持直播浅队列策略。
    session_.queueManager_->configure(!audioOnly_, session_.demuxer_->getAudioStreamIndex() >= 0,
        isLiveStream_ ? kLiveVideoFrames : kVideoFrames,
        isLiveStream_ ? kLiveAudioFrames : kAudioFrames);
    if (!initDecoders() || !host_->initRenderer() || !initAudioOutput()) {
        if (session_.audioOutput_) { session_.audioOutput_->stop(); session_.audioOutput_.reset(); }
        host_->resetRenderer();
        session_.videoDecoder_.reset(); session_.audioDecoder_.reset();
        session_.subtitleDecoder_.reset(); session_.subtitleManager_.reset();
        session_.demuxer_.reset(); session_.dashMerger_.reset();
        setState(PlayerState::ERRORED);
        triggerError("Quality switch: failed to initialize the new playback pipeline");
        pausedForQualityInstall_ = false;
        return false;
    }
    resetQualityPlayback(info, seekTime);
    shouldQuit_.store(false);
    startWorkerThreads();
    // 安装期设备操作仍在事务内执行，不能经通用 ResumeCommand 重入。
    if (qualityInstallWantsPlaying_) {
        session_.clockController_->avSync()->resume();
        if (session_.audioOutput_ && !audioPausedForSeek_.load(std::memory_order_acquire)) {
            if (!activateAudioOutput()) {
                qualityInstallWantsPlaying_ = false;
                pausedForQualityInstall_ = false;
                return false;
            }
        }
    }
    const bool resumeWanted = qualityInstallWantsPlaying_;
    if (!resumeWanted && session_.demuxWorker_) session_.demuxWorker_->pausePlayback();
    qualityInstallWantsPlaying_ = false;
    pausedForQualityInstall_ = false;
    setState(resumeWanted ? PlayerState::PLAYING : PlayerState::PAUSED);
    return true;
}

void Player::resetQualityPlayback(const ExtractedStream& info, double seekTime) {
    liveReopenPath_ = info.isDash ? "" : info.videoUrl;
    liveReopenHeaders_ = info.isDash ? "" : info.headers;
    liveReopenCookies_ = info.isDash ? "" : info.httpCookies;
    liveReopenCctvProtection_ = info.isDash ? CctvProtectionMode::None : info.cctvProtection;
    liveReopenDuration_ = info.duration;
    session_.ptsNormalizer_->setHasVideoStream(hasVideoStream_);
    session_.ptsNormalizer_->setHasAudioStream(hasAudioStream_);
    session_.ptsNormalizer_->reset();
    liveVideoLatency_.reset(); liveAudioLatency_.reset();
    prebuffering_.store(isLiveStream_);
    sawFirstKeyframe_.store(false);
    pendingAudioOffset_.store(0); pendingAudioToken_ = {};
    audioCatchupTargetPTS_.store(-1.0);
    audioUnderrunCount_.store(0);
    lastEnqueuedVideoPTS_.store(0.0);
    lastRenderedPTS_.store(seekTime);
    currentAudioFramePTS_.store(seekTime); samplesPlayedInFrame_.store(0);
    session_.clockController_->resetSeekState();
    session_.clockController_->avSync()->seekTo(seekTime);
    if (!isLiveStream_) session_.clockController_->startSeekToTarget(seekTime);
    cancelSeekAlignment();
    // 播放入口会先定位到 seekTime：直播不等待视频对齐（不支持精确 seek）。
    seekState_.begin(seekTime, hasVideoStream_ && !isLiveStream_, hasAudioStream_);
    seekState_.cancelAll();
    allowAudioClockRebase_.store(true);
    audioPausedForSeek_.store(hasAudioStream_);
    audioDeviceFlushReady_.store(true);
    failedDashSeekSerial_.store(-1);
    snapshotMediaInfo(session_.demuxer_->getFormatContext());
    if (audioOnly_) loadCoverImage();
    publishMediaSession(info);
    lastExtractedInfo_ = info; // DemuxWorker 启动前发布，不能与其读 isDash 竞争。
}

void Player::startVideoRecordingInternal() {
    if (getState() != PlayerState::PLAYING && getState() != PlayerState::PAUSED) return;
    if (!session_.recordingService_) {
        LOG_WARN("RecordingService not available");
        return;
    }
    // 确定输出扩展名
    std::string ext;
    if (isLiveStream_) {
        ext = "mp4";
    } else {
        std::string src = filePath_;
        auto dotPos = src.rfind('.');
        ext = (dotPos != std::string::npos) ? src.substr(dotPos + 1) : "mp4";
    }

    // 生成文件名
    auto now = std::chrono::system_clock::now();
    auto timeT = std::chrono::system_clock::to_time_t(now);
    std::tm tm;
#ifdef _WIN32
    localtime_s(&tm, &timeT);
#else
    localtime_r(&timeT, &tm);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm);
    std::string outputPath = Config::getInstance().read(&Config::Settings::recordDir) + "/FluxPlayer_" + buf + "." + ext;

    // P5 诊断：按配置开启写包耗时采集（默认关闭，不增加实时路径负担）。
    session_.recordingService_->setWriteLatencyEnabled(
        Config::getInstance().read(&Config::Settings::recordWriteLatencyStats));

    // 投递请求到 RecordingService，demux 线程串行处理
    session_.recordingService_->requestStartVideo(outputPath);
}

void Player::stopVideoRecordingInternal() {
    if (!session_.recordingService_) return;
    session_.recordingService_->requestStopVideo();
    // 统计放在写入线程封口之后输出（见 logRecordingWriteLatencyIfEnabled）。
}

void Player::startAudioRecordingInternal() {
    if (getState() != PlayerState::PLAYING && getState() != PlayerState::PAUSED) return;
    if (!session_.recordingService_) {
        LOG_WARN("RecordingService not available");
        return;
    }
    // 源轨道由 demux 消费请求时检查，不从 UI 线程访问活跃输入。

    auto now = std::chrono::system_clock::now();
    auto timeT = std::chrono::system_clock::to_time_t(now);
    std::tm tm;
#ifdef _WIN32
    localtime_s(&tm, &timeT);
#else
    localtime_r(&timeT, &tm);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm);
    std::string outputPath = Config::getInstance().read(&Config::Settings::recordDir) + "/FluxPlayer_" + buf + ".m4a";

    // 投递请求到 RecordingService
    session_.recordingService_->requestStartAudio(outputPath);
}

void Player::stopAudioRecordingInternal() {
    if (session_.recordingService_) {
        session_.recordingService_->requestStopAudio();
    }
}

// =============================================================================
// 静态图片查看
// =============================================================================

bool Player::isImageFile(const std::string& path) {
    // 检测扩展名（不区分大小写），支持常见图片和原始 YUV 格式
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    for (char& c : ext) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" ||
           ext == ".yuv" || ext == ".i420" || ext == ".nv12";
}

namespace {

// 限制静态图的解码/分配预算，包含 8K UHD；FFmpeg 另行检查 stride 和地址范围。
constexpr int64_t kMaxImagePixels = 64LL * 1024 * 1024;

bool validImageSize(int w, int h) {
    return w > 0 && h > 0 && int64_t(w) * h <= kMaxImagePixels &&
           av_image_check_size(w, h, 0, nullptr) >= 0;
}

std::string_view trimImageField(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    return first == s.npos ? std::string_view{} :
           s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

bool readImageMetadata(const std::string& path, bool nv12, int& w, int& h) {
    // sidecar 通常只有几百字节；一次有界读取，避免损坏的超长行撑大内存。
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::string buffer(64 * 1024 + 1, '\0');
    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    if (!file.eof() || file.bad()) return false;
    std::string_view text(buffer.data(), static_cast<size_t>(file.gcount()));
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = trimImageField(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == line.npos) return false;
        const auto key = trimImageField(line.substr(0, eq));
        const auto value = trimImageField(line.substr(eq + 1));
        if (key == "width" || key == "height") {
            int& dimension = key == "width" ? w : h;
            if (dimension || value.empty()) return false;
            const auto last = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), last, dimension);
            if (parsed.ec != std::errc{} || parsed.ptr != last || dimension <= 0) return false;
        } else if (key == "format") {
            if (nv12 ? value != "nv12" : (value != "yuv" && value != "i420" && value != "yuv420p"))
                return false;
        }
    }
    return validImageSize(w, h);
}

bool readRawImage(const std::string& path, bool nv12, AVFrame* frame) {
    std::ifstream raw(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = raw.tellg();
    if (size <= 0 || !raw.seekg(0)) return false;

    const std::string metaPath = path + ".txt";
    int w = 0, h = 0;
    std::error_code ec;
    if (std::filesystem::exists(metaPath, ec)) {
        if (!readImageMetadata(metaPath, nv12, w, h)) return false;
    } else {
        if (ec) return false;
        // 仅无 sidecar 时推断：优先精确单帧，其次匹配常见尺寸的整数帧。
        static constexpr std::pair<int,int> kCommonRes[] = {
            {176,144},{352,288},{640,360},{640,480},{720,480},{720,576},
            {800,600},{1024,576},{1024,768},{1280,720},{1280,800},{1280,960},
            {1280,1080},{1440,1080},{1920,1080},{1920,1088},{2048,1080},
            {2560,1440},{3840,2160},{4096,2160}
        };
        for (int pass = 0; pass < 2 && !w; ++pass) {
            for (auto [rw, rh] : kCommonRes) {
                const int64_t bytes = int64_t(rw) * rh * 3 / 2;
                if (pass == 0 ? size == bytes : size % bytes == 0) {
                    w = rw;
                    h = rh;
                    break;
                }
            }
        }
    }
    if (!validImageSize(w, h)) return false;
    const int cw = chroma420Extent(w), ch = chroma420Extent(h);
    if (size < int64_t(w) * h + 2LL * cw * ch) return false;
    frame->width = w;
    frame->height = h;
    frame->format = nv12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
    if (av_frame_get_buffer(frame, 0) < 0) return false;
    auto readPlane = [&](int plane, int rows, int bytes) {
        if (!frame->data[plane] || frame->linesize[plane] < bytes) return false;
        for (int y = 0; y < rows; ++y) {
            auto* row = frame->data[plane] + size_t(y) * frame->linesize[plane];
            if (!raw.read(reinterpret_cast<char*>(row), bytes)) return false;
        }
        return true;
    };
    return visitYuv420Planes(w, h, nv12, readPlane);
}

template<typename T, void (*Free)(T**)>
struct ImageResourceDeleter {
    void operator()(T* ptr) const { Free(&ptr); }
};

bool decodeImageFrame(AVFormatContext* fmt, AVFrame* output) {
    if (avformat_find_stream_info(fmt, nullptr) < 0) return false;
    const int index = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (index < 0) return false;
    const auto* params = fmt->streams[index]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(params->codec_id);
    if (!codec) return false;
    std::unique_ptr<AVCodecContext, ImageResourceDeleter<AVCodecContext, avcodec_free_context>>
        ctx(avcodec_alloc_context3(codec));
    if (!ctx || avcodec_parameters_to_context(ctx.get(), params) < 0) return false;
    ctx->max_pixels = kMaxImagePixels;
    if (avcodec_open2(ctx.get(), codec, nullptr) < 0) return false;
    std::unique_ptr<AVPacket, ImageResourceDeleter<AVPacket, av_packet_free>> pkt(av_packet_alloc());
    Frame decoded;
    AVFrame* raw = decoded.getAVFrame();
    if (!pkt || !raw) return false;
    for (;;) {
        const int ret = av_read_frame(fmt, pkt.get());
        if (ret == AVERROR_EOF) {
            if (avcodec_send_packet(ctx.get(), nullptr) < 0 ||
                avcodec_receive_frame(ctx.get(), raw) < 0) return false;
            break;
        }
        if (ret < 0) return false;
        if (pkt->stream_index == index) {
            if (avcodec_send_packet(ctx.get(), pkt.get()) < 0) return false;
            const int received = avcodec_receive_frame(ctx.get(), raw);
            if (received == 0) break;
            if (received != AVERROR(EAGAIN)) return false;
        }
        av_packet_unref(pkt.get());
    }
    if (!validImageSize(raw->width, raw->height) || raw->decode_error_flags ||
        (raw->flags & AV_FRAME_FLAG_CORRUPT)) return false;
    const auto srcFmt = static_cast<AVPixelFormat>(raw->format);
    if (srcFmt == AV_PIX_FMT_YUV420P || srcFmt == AV_PIX_FMT_YUVJ420P || srcFmt == AV_PIX_FMT_NV12) {
        av_frame_move_ref(output, raw); // 保留解码器设置的 color_range 等属性。
        if (srcFmt == AV_PIX_FMT_YUVJ420P) {
            // 内存布局相同，只需用渲染器支持的格式标记并显式保留全范围。
            output->format = AV_PIX_FMT_YUV420P;
            output->color_range = AVCOL_RANGE_JPEG;
        }
        return true;
    }
    std::unique_ptr<SwsContext, decltype(&sws_freeContext)> sws(
        sws_getContext(raw->width, raw->height, srcFmt, raw->width, raw->height,
                       AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr), sws_freeContext);
    output->width = raw->width;
    output->height = raw->height;
    output->format = AV_PIX_FMT_YUV420P;
    return sws && av_frame_get_buffer(output, 0) >= 0 &&
           sws_scale(sws.get(), raw->data, raw->linesize, 0, raw->height,
                     output->data, output->linesize) == raw->height;
}

} // namespace

bool Player::openImageFile(const std::string& path) {
    LOG_INFO("Opening image: " + path);

    // 按扩展名区分 JPEG/PNG（FFmpeg 解码）和 YUV/NV12（原始字节读取）
    auto dot = path.rfind('.');
    std::string ext = (dot != std::string::npos) ? path.substr(dot) : "";
    for (char& c : ext) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    // 原始 YUV 格式按扩展名约定区分（裸字节无法区分平面布局，扩展名是业界标准信号）：
    //   .nv12        → NV12（Y + UV 半平面）
    //   .yuv / .i420 → I420（Y + U + V 平面，最常见的裸 YUV 约定）
    bool isRawNV12 = (ext == ".nv12");
    bool isRawYUV = (ext == ".yuv" || ext == ".i420");

    Frame prepared;
    AVFrame* imgFrame = prepared.getAVFrame();
    if (!imgFrame) return false;
    std::unique_ptr<AVFormatContext, ImageResourceDeleter<AVFormatContext, avformat_close_input>> fmt;

    if (isRawYUV || isRawNV12) {
        if (!readRawImage(path, isRawNV12, imgFrame)) {
            LOG_ERROR("openImageFile: invalid raw image or metadata: " + path);
            return false;
        }
    } else {
        // ── JPEG / PNG：FFmpeg image2 解复用器 + 解码器 ──
        AVFormatContext* input = nullptr;
        if (avformat_open_input(&input, path.c_str(), nullptr, nullptr) < 0) {
            LOG_ERROR("openImageFile: avformat_open_input failed: " + path);
            return false;
        }
        fmt.reset(input);
        if (!decodeImageFrame(fmt.get(), imgFrame)) {
            LOG_ERROR("openImageFile: decode failed: " + path);
            return false;
        }
    }

    // ── 初始化渲染器（window + GLRenderer）──
    videoWidth_  = imgFrame->width;
    videoHeight_ = imgFrame->height;

    if (!host_->initialize()) {
        LOG_ERROR("openImageFile: initWindowAndRenderer failed");
        return false;
    }

    // 图片无音频，使用外部时钟
    session_.clockController_->avSync()->setClockType(ClockType::EXTERNAL_CLOCK);

    // 创建视频帧队列（大小 2，keep-last 让暂停后继续复用 GPU 纹理）
    session_.queueManager_->configureImage();
    session_.queueManager_->videoFrameQueue()->start();

    // 图片也走私有帧提交，不暴露内部槽位。
    prepared.setPTS(0.0);
    prepared.setType(FrameType::VIDEO);
    auto* imageQueue = session_.queueManager_->videoFrameQueue();
    const auto result = imageQueue->trySubmit(prepared, imageQueue->outputTag(0));
    if (result != FrameQueue::SubmitResult::Committed) {
        LOG_ERROR("openImageFile: frame submission failed");
        return false;
    }

    // 设置标志：图片模式无 Worker 线程，EOF 判断需跳过
    if (fmt) snapshotMediaInfo(fmt.get());
    isImageMode_    = true;
    filePath_       = path;
    hasVideoStream_ = true;
    hasAudioStream_ = false;
    audioOnly_      = false;

    setState(PlayerState::STOPPED);
    LOG_INFO("Image loaded: " + path + " (" +
             std::to_string(videoWidth_) + "x" + std::to_string(videoHeight_) + ")");
    return true;
}

} // namespace FluxPlayer
