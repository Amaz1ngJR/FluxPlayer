/**
 * @file VideoMerger.cpp
 * @brief 多视频合并器实现（智能模式）
 *
 * 后台线程用 libav* API 完成合并，分两条路径：
 * 1. 流拷贝 concat —— 输入参数完全一致时，逐文件读包、按累计时长平移时间戳后直接
 *    写入 Matroska，无重编码，极快无损。
 * 2. 统一转码 —— 参数不一致时，全部解码并缩放/重采样为 H.264 + AAC 写入 MP4。
 *
 * FFmpeg 版本适配：本项目 Windows 捆绑 7.x（新 ch_layout API），macOS 捆绑 4.x
 * （旧 channels/channel_layout API），故所有声道相关代码以 LIBAVUTIL/LIBAVCODEC
 * 版本宏分支，与 AudioDecoder.cpp 的处理保持一致。
 *
 * 资源管理：FFmpeg C 对象需手动 alloc/free，沿用项目既有写法（cleanup lambda +
 * 退出前显式释放），返回值全部检查并经 Logger 记录。
 */

#include "FluxPlayer/utils/VideoMerger.h"
#include "FluxPlayer/utils/HWAccelDevice.h"
#include "FluxPlayer/utils/Logger.h"
#include "SRFileCommit.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/imgutils.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#elif defined(__APPLE__)
#include <VideoToolbox/VideoToolbox.h>
#include <CoreVideo/CoreVideo.h>
extern "C" {
#include <libavutil/hwcontext_videotoolbox.h>
}
#endif

#include <filesystem>
#include <cmath>
#include <string>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <cstring>
#include <limits>
#include <system_error>
#include <random>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace FluxPlayer {

// ─────────────────────────────────────────────
// FFmpeg 双 API 适配宏（4.x 旧字段 vs 5.x+/7.x 新 ch_layout）
// ─────────────────────────────────────────────
#if LIBAVCODEC_VERSION_MAJOR >= 59
#define FLUX_PAR_CHANNELS(par) ((par)->ch_layout.nb_channels)
#else
#define FLUX_PAR_CHANNELS(par) ((par)->channels)
#endif

namespace {

// 保留现有显式 cleanup 出口，同时保证 C++ 异常展开时只回收一次。
template<class F> struct Cleanup {
    F fn;
    bool active = true;
    void operator()() noexcept { if (active) { active = false; fn(); } }
    ~Cleanup() { (*this)(); }
};
template<class F> Cleanup<F> onExit(F fn) { return {std::move(fn)}; }

/// 流拷贝合并的时间轴游标（输出时间基）。
///
/// 片段起点必须由上一片段**实际写出的末 DTS** 推导，不能用容器时长：容器时长是最后
/// 一包的结束时刻，比末 DTS 晚一帧/一个采样块，用它推进偏移会让下一片段的首包落在
/// 上一片段尾部之内。mp4 的 muxer 会静默重排掩盖这个错误，matroska 则直接以
/// "non monotonically increasing dts" 拒绝——所以问题只在 mkv 落地时暴露。
///
/// 末 DTS 只能在写完整个片段后由调用方给出（av_interleaved_write_frame 会接管并可能
/// 改写包，写完后再读 pkt->dts 已不可靠），因此游标只保留"下一起点"这一个状态。
struct StreamCursor {
    int64_t next = 0;  ///< 下一片段首包的 DTS（相对于合并起点）

    /// 把片段首包对齐到 next，返回该片段所有时间戳需要的位移
    int64_t alignTo(int64_t firstDts) const { return next - firstDts; }

    /// 片段写完后推进到其末 DTS 之后；maxDts 为 AV_NOPTS_VALUE 时保持不动
    void advancePast(int64_t maxDts) {
        if (maxDts != AV_NOPTS_VALUE) next = maxDts + 1;
    }
};

int interruptMerge(void* opaque) {
    return static_cast<std::atomic<bool>*>(opaque)->load() ? 1 : 0;
}
int openMergeInput(AVFormatContext** input, const std::string& path, std::atomic<bool>& cancel) {
    *input = avformat_alloc_context();
    if (!*input) return AVERROR(ENOMEM);
    (*input)->interrupt_callback = {interruptMerge, &cancel};
    return avformat_open_input(input, path.c_str(), nullptr, nullptr);
}

int openMergeOutput(AVIOContext** output, const std::string& path, std::atomic<bool>& cancel) {
    AVIOInterruptCB interrupt{interruptMerge, &cancel};
    return avio_open2(output, path.c_str(), AVIO_FLAG_WRITE, &interrupt, nullptr);
}

// 检查缓冲写错误与 close 错误后，才允许调用方提交文件。
int closeMergeOutput(AVFormatContext* output) {
    if (!output || !output->pb) return 0;
    avio_flush(output->pb);
    const int writeError = output->pb->error;
    const int closeError = avio_closep(&output->pb);
    return writeError < 0 ? writeError : closeError;
}

void syncMergeOutput(const std::filesystem::path& path) {
#ifdef _WIN32
    const int fd = _wopen(path.c_str(), _O_RDWR | _O_BINARY);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "Open completed output for sync");
    const int result = _commit(fd);
    const int error = errno;
    const int closed = _close(fd);
#else
    const int fd = ::open(path.c_str(), O_RDWR);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "Open completed output for sync");
    const int result = fsync(fd);
    const int error = errno;
    const int closed = ::close(fd);
#endif
    if (result < 0) throw std::system_error(error, std::generic_category(), "Sync completed output");
    if (closed < 0) throw std::system_error(errno, std::generic_category(), "Close completed output");
}

/// 转码目标音频格式：AAC 原生编码器要求平面浮点（FLTP），码率 128kbps
constexpr int    kAacBitRate     = 128000;
constexpr int    kAudioFrameSize = 1024;   ///< AAC 默认每帧采样数（编码器未给出时的回退值）
/// PCM 输出：s16le 交错。本合并器只做格式统一，不重采样到位深更高，故固定 16bit。
constexpr int    kPcmBitRate     = 4608000; ///< 48kHz 立体声 s16 的名义码率（仅作参数占位）
constexpr int    kPcmFrameSize   = 1024;    ///< PCM 每帧采样数（无编码器帧长，取 1024 与 AAC 对齐）
/// 转码目标视频码率回退（编码器主要由 CRF 控制质量，bit_rate 仅作上限提示）
constexpr int    kVideoBitRate   = 4000000;
/// x264 默认关键帧间隔也是 250 帧；源文件无法可靠探测 GOP 时使用该值，避免退回旧的 12 帧短 GOP。
constexpr int    kDefaultGopSize = 250;
constexpr int    kMinGopSize     = 1;
constexpr int    kMaxGopSize     = 1000;

/// 对 UI、自定义调用方和探测结果做统一保护，防止异常 GOP 让硬件编码器初始化失败。
int normalizeGopSize(int gopSize) {
    if (gopSize <= 0) return kDefaultGopSize;
    return std::clamp(gopSize, kMinGopSize, kMaxGopSize);
}

/**
 * 跨 FFmpeg 版本读取流索引条目。
 * macOS 使用的 FFmpeg 4.4 仍公开 AVStream 字段；Windows FFmpeg 7.x 必须通过
 * avformat_index_get_*() 访问。版本差异集中在这里，后续探测逻辑保持一致。
 */
int streamIndexEntryCount(const AVStream* stream) {
    if (!stream) return 0;
#if LIBAVFORMAT_VERSION_MAJOR >= 59
    return avformat_index_get_entries_count(stream);
#else
    return stream->nb_index_entries;
#endif
}

const AVIndexEntry* streamIndexEntryAt(AVStream* stream, int index) {
    if (!stream || index < 0) return nullptr;
#if LIBAVFORMAT_VERSION_MAJOR >= 59
    return avformat_index_get_entry(stream, index);
#else
    if (index >= stream->nb_index_entries) return nullptr;
    return &stream->index_entries[index];
#endif
}

/**
 * 优先从容器索引中的关键帧时间戳估算固定 GOP 帧数。
 * 最多采样四个间隔，既能平滑轻微的可变 GOP，又不会把探测成本放大到整个文件。
 */
int estimateGopFromIndex(AVStream* stream, double fps) {
    if (!stream || fps <= 0.0) return 0;

    constexpr int kMaxIntervals = 4;
    int intervalCount = 0;
    int64_t totalFrameInterval = 0;
    int64_t lastKeyframeTimestamp = AV_NOPTS_VALUE;
    const int entryCount = streamIndexEntryCount(stream);

    for (int i = 0; i < entryCount && intervalCount < kMaxIntervals; ++i) {
        const AVIndexEntry* entry = streamIndexEntryAt(stream, i);
        if (!entry || !(entry->flags & AVINDEX_KEYFRAME)) continue;

        if (lastKeyframeTimestamp != AV_NOPTS_VALUE &&
            entry->timestamp > lastKeyframeTimestamp) {
            const double seconds =
                (entry->timestamp - lastKeyframeTimestamp) * av_q2d(stream->time_base);
            const int frames = static_cast<int>(seconds * fps + 0.5);
            if (frames >= kMinGopSize && frames <= kMaxGopSize) {
                totalFrameInterval += frames;
                ++intervalCount;
            }
        }
        lastKeyframeTimestamp = entry->timestamp;
    }

    return intervalCount > 0
        ? static_cast<int>(totalFrameInterval / intervalCount)
        : 0;
}

/**
 * 索引没有足够关键帧标记时，从实际压缩包的 AV_PKT_FLAG_KEY 回退估算 GOP。
 * probeClip() 使用的是独立探测上下文，读取后马上关闭，因此 seek/扫描不会移动播放或
 * 转码线程的 demux 位置。包数上限用于避免损坏文件或无关键帧文件长期阻塞合并准备。
 */
int estimateGopFromPackets(AVFormatContext* formatCtx, int streamIndex, double fps) {
    if (!formatCtx || streamIndex < 0 ||
        streamIndex >= static_cast<int>(formatCtx->nb_streams) || fps <= 0.0) {
        return 0;
    }

    AVStream* stream = formatCtx->streams[streamIndex];
    if (!stream) return 0;

    if (av_seek_frame(formatCtx, streamIndex, 0, AVSEEK_FLAG_BACKWARD) >= 0) {
        avformat_flush(formatCtx);
    }

    AVPacket* packet = av_packet_alloc();
    if (!packet) return 0;

    constexpr int kMaxIntervals = 4;
    constexpr int kMaxVideoPackets = 5000;
    constexpr int kMaxTotalPackets = 25000;
    int videoPacketCount = 0;
    int totalPacketCount = 0;
    int intervalCount = 0;
    int64_t totalFrameInterval = 0;
    int64_t lastKeyframeTimestamp = AV_NOPTS_VALUE;

    while (intervalCount < kMaxIntervals &&
           videoPacketCount < kMaxVideoPackets &&
           totalPacketCount < kMaxTotalPackets &&
           av_read_frame(formatCtx, packet) >= 0) {
        ++totalPacketCount;
        if (packet->stream_index == streamIndex) {
            ++videoPacketCount;
            if (packet->flags & AV_PKT_FLAG_KEY) {
                const int64_t timestamp = packet->pts != AV_NOPTS_VALUE
                    ? packet->pts : packet->dts;
                if (timestamp != AV_NOPTS_VALUE &&
                    lastKeyframeTimestamp != AV_NOPTS_VALUE &&
                    timestamp > lastKeyframeTimestamp) {
                    const double seconds =
                        (timestamp - lastKeyframeTimestamp) * av_q2d(stream->time_base);
                    const int frames = static_cast<int>(seconds * fps + 0.5);
                    if (frames >= kMinGopSize && frames <= kMaxGopSize) {
                        totalFrameInterval += frames;
                        ++intervalCount;
                    }
                }
                if (timestamp != AV_NOPTS_VALUE) lastKeyframeTimestamp = timestamp;
            }
        }
        av_packet_unref(packet);
    }

    av_packet_free(&packet);
    return intervalCount > 0
        ? static_cast<int>(totalFrameInterval / intervalCount)
        : 0;
}

/// 单个片段的探测信息（含截取范围与校验后时长）
struct ClipInfo {
    MergeClip clip;              ///< 原始片段（path + start/end）
    bool ok = false;
    // 视频
    int       vIdx   = -1;
    AVCodecID vCodec = AV_CODEC_ID_NONE;
    int       width  = 0;
    int       height = 0;
    int       pixFmt = -1;
    AVRational frameRate{25, 1};
    int       gopSize = 0;          ///< 关键帧平均间隔（帧）；0 表示容器中无法可靠探测
    // 音频
    int       aIdx       = -1;
    AVCodecID aCodec     = AV_CODEC_ID_NONE;
    int       sampleRate = 0;
    int       channels   = 0;
    int       aSampleFmt = -1;
    double    sourceDuration = 0.0;  ///< 源文件总时长（秒）
    double    startSec  = 0.0;       ///< 校验后入点
    double    endSec    = 0.0;       ///< 校验后出点
    double    clipDuration = 0.0;    ///< endSec - startSec
    bool      fullClip  = true;      ///< 是否整段（决定能否流拷贝）
};

/// 片段最小长度（秒），防止 start>=end 导致空片段
constexpr double kMinClipDuration = 0.1;

/// 把秒数换算到指定 time_base 的整数刻度
int64_t secToTs(double sec, AVRational tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    return (int64_t)std::llround(sec / av_q2d(tb));
}

/// 探测单个片段的视频/音频参数与源时长，并校验截取范围（探测后立即关闭，不持有句柄）
ClipInfo probeClip(const MergeClip& clip, std::atomic<bool>& cancel) {
    ClipInfo info;
    info.clip = clip;

    AVFormatContext* fmt = nullptr;
    if (openMergeInput(&fmt, clip.path, cancel) < 0) {
        LOG_WARN("VideoMerger: 无法打开输入: " + clip.path);
        return info;
    }
    auto closeInput = onExit([&]() { avformat_close_input(&fmt); });
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        LOG_WARN("VideoMerger: 无法解析流信息: " + clip.path);
        avformat_close_input(&fmt);
        return info;
    }

    info.vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    info.aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

    if (info.vIdx >= 0) {
        AVStream* st = fmt->streams[info.vIdx];
        info.vCodec = st->codecpar->codec_id;
        info.width  = st->codecpar->width;
        info.height = st->codecpar->height;
        info.pixFmt = st->codecpar->format;
        AVRational fr = st->avg_frame_rate.num > 0 ? st->avg_frame_rate
                       : (st->r_frame_rate.num > 0 ? st->r_frame_rate : AVRational{25, 1});
        info.frameRate = fr;
        info.gopSize = estimateGopFromIndex(st, av_q2d(fr));
    }
    if (info.aIdx >= 0) {
        AVStream* st = fmt->streams[info.aIdx];
        info.aCodec     = st->codecpar->codec_id;
        info.sampleRate = st->codecpar->sample_rate;
        info.channels   = FLUX_PAR_CHANNELS(st->codecpar);
        info.aSampleFmt = st->codecpar->format;
    }

    if (fmt->duration > 0) {
        info.sourceDuration = (double)fmt->duration / AV_TIME_BASE;
    }

    // 某些 MP4 索引只标记首个关键帧，索引法无法形成间隔；此时扫描少量实际视频包。
    if (info.vIdx >= 0 && info.gopSize <= 0) {
        info.gopSize = estimateGopFromPackets(fmt, info.vIdx, av_q2d(info.frameRate));
    }
    if (info.vIdx >= 0) {
        LOG_INFO("VideoMerger: source parameters: " +
                 std::to_string(info.width) + "x" + std::to_string(info.height) +
                 ", fps=" + std::to_string(av_q2d(info.frameRate)) +
                 ", gop=" + std::to_string(normalizeGopSize(info.gopSize)) +
                 (info.gopSize > 0 ? " (detected)" : " (fallback)"));
    }
    avformat_close_input(&fmt);

    if (info.vIdx < 0) return info;  // 无有效视频流，ok 保持 false

    // —— 校验并规范化截取范围 ——
    double src = info.sourceDuration;
    double start = clip.startSec > 0.0 ? clip.startSec : 0.0;
    double end   = clip.endSec;
    if (end < 0.0) end = src > 0.0 ? src : 0.0;          // -1 → 源末尾
    if (src > 0.0 && end > src) end = src;               // 截断到源时长
    if (src > 0.0 && start > src) start = src;
    // 源时长未知（src==0）时无法精确校验 end，保留用户输入
    if (end > 0.0 && end - start < kMinClipDuration) {
        // 范围非法（start>=end 或过短）：标记失败
        LOG_WARN("VideoMerger: 片段范围非法 " + clip.path);
        return info;
    }
    info.startSec = start;
    info.endSec   = end;
    info.clipDuration = (end > 0.0) ? (end - start)
                                     : (src > 0.0 ? src - start : 0.0);
    info.fullClip = (start <= 0.0) && (src <= 0.0 || end >= src - 1e-6);
    info.ok = true;
    return info;
}

/// 判断能否走流拷贝：所有片段都是整段，且视频参数一致、音频要么全无、要么全一致
bool canStreamCopy(const std::vector<ClipInfo>& infos) {
    if (infos.empty()) return false;
    const ClipInfo& a = infos.front();
    bool audioUniformPresent = (a.aIdx >= 0);

    for (const auto& b : infos) {
        if (!b.fullClip) return false;  // 任一片段有截取 → 必须精确转码
        if (b.vCodec != a.vCodec || b.width != a.width ||
            b.height != a.height || b.pixFmt != a.pixFmt) {
            return false;
        }
        bool hasAudio = (b.aIdx >= 0);
        if (hasAudio != audioUniformPresent) return false;  // 有的有音频有的没有
        if (hasAudio) {
            if (b.aCodec != a.aCodec || b.sampleRate != a.sampleRate ||
                b.channels != a.channels) {
                return false;
            }
        }
    }
    return true;
}

/// 用户显式指定的视频格式对应的编解码器；KeepSource 返回 NONE 表示不干预
AVCodecID requestedVideoCodec(MergeOptions::VideoCodec codec) {
    switch (codec) {
        case MergeOptions::VideoCodec::H264: return AV_CODEC_ID_H264;
        case MergeOptions::VideoCodec::HEVC: return AV_CODEC_ID_HEVC;
        default:                             return AV_CODEC_ID_NONE;
    }
}

/// 用户显式指定的音频格式对应的编解码器；KeepSource 返回 NONE 表示不干预
AVCodecID requestedAudioCodec(MergeOptions::AudioCodec codec) {
    switch (codec) {
        case MergeOptions::AudioCodec::AAC: return AV_CODEC_ID_AAC;
        case MergeOptions::AudioCodec::PCM: return AV_CODEC_ID_PCM_S16LE;
        default:                            return AV_CODEC_ID_NONE;
    }
}

/// 音频编码器能否接受指定采样格式（PCM 只吃 s16 等整数格式，AAC 只吃 fltp）。
/// 目标格式先按编解码器的首选采样格式探测，避免出现「编码器存在但打不开」。
struct AudioSampleFormats {
    const AVSampleFormat* values = nullptr;
    int count = 0;
    bool allSupported = false;
};

bool queryAudioSampleFormats(const AVCodec* codec, AudioSampleFormats& out) {
    if (!codec) return false;
#if LIBAVCODEC_VERSION_MAJOR >= 61
    const void* configs = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT,
                                     0, &configs, &count) < 0) {
        return false;
    }
    out.values = static_cast<const AVSampleFormat*>(configs);
    out.count = count;
    out.allSupported = configs == nullptr;
    return true;
#else
    // FFmpeg 4.x 尚无 avcodec_get_supported_config()，只能读取旧公开字段。
    out.values = codec->sample_fmts;
    if (!out.values) return false;
    while (out.values[out.count] != AV_SAMPLE_FMT_NONE) ++out.count;
    return out.count > 0;
#endif
}

bool audioEncoderAcceptsFormat(AVCodecID codecId, AVSampleFormat fmt) {
    const AVCodec* codec = avcodec_find_encoder(codecId);
    AudioSampleFormats formats;
    if (!queryAudioSampleFormats(codec, formats)) return false;
    if (formats.allSupported) return true;
    for (int i = 0; i < formats.count; ++i) {
        if (formats.values[i] == fmt) return true;
    }
    return false;
}

/// 从编码器声明的可用采样格式里挑一个（优先第一个，通常也是质量最高的）
AVSampleFormat pickAudioSampleFormat(AVCodecID codecId, AVSampleFormat fallback) {
    const AVCodec* codec = avcodec_find_encoder(codecId);
    AudioSampleFormats formats;
    if (!queryAudioSampleFormats(codec, formats) || formats.allSupported ||
        formats.count == 0) {
        return fallback;
    }
    return formats.values[0];
}

/// 源片段的视频格式是否已满足用户选择（KeepSource 视为始终满足）
bool videoMatchesRequest(const std::vector<ClipInfo>& infos, MergeOptions::VideoCodec codec) {
    const AVCodecID want = requestedVideoCodec(codec);
    if (want == AV_CODEC_ID_NONE) return true;
    return std::all_of(infos.begin(), infos.end(), [want](const ClipInfo& i) {
        return i.vCodec == want;
    });
}

/// 源片段的音频格式是否已满足用户选择（KeepSource 视为始终满足）
bool audioMatchesRequest(const std::vector<ClipInfo>& infos, MergeOptions::AudioCodec codec) {
    const AVCodecID want = requestedAudioCodec(codec);
    if (want == AV_CODEC_ID_NONE) return true;
    return std::all_of(infos.begin(), infos.end(), [want](const ClipInfo& i) {
        return i.aCodec == want;
    });
}

/// Unified 模式并非「必须转码」：分辨率、GOP 一致且所选编码格式与源一致时仍可流拷贝。
/// 仅当用户改动分辨率/GOP，或指定了与源不同的编码格式时，才需要真正重编码；
/// 否则界面上的设置只会被原压缩码流静默忽略。
bool optionsRequireTranscode(const std::vector<ClipInfo>& infos, const MergeOptions& options) {
    if (options.resolutionMode != MergeOptions::ResolutionMode::Unified) return false;
    if (!options.useFirstClipResolution) return true;
    if (!videoMatchesRequest(infos, options.videoCodec)) return true;
    if (!audioMatchesRequest(infos, options.audioCodec)) return true;
    return false;
}

} // anonymous namespace


// ─────────────────────────────────────────────
// 生命周期
// ─────────────────────────────────────────────

VideoMerger::~VideoMerger() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

bool VideoMerger::start(const std::vector<std::string>& inputs,
                        const std::string& outputPath,
                        const MergeOptions& options) {
    // 旧入口：把每个路径转换为「整段」片段后委托给 clip 版本，保证基础合并不回退
    std::vector<MergeClip> clips;
    clips.reserve(inputs.size());
    for (const auto& p : inputs) {
        MergeClip c;
        c.path = p;          // startSec=0, endSec=-1 即整段
        clips.push_back(std::move(c));
    }
    return start(clips, outputPath, options);
}

bool VideoMerger::start(const std::vector<MergeClip>& clips,
                        const std::string& outputPath,
                        const MergeOptions& options) {
    if (isRunning()) {
        LOG_WARN("VideoMerger: 已在运行");
        return false;
    }
    // 业务终态不代表线程已回收；复用前必须 join。
    if (thread_.joinable()) thread_.join();
    if (clips.size() < 2 || outputPath.empty()) {
        fail(outputPath.empty() ? "Output path is empty" : "Please select at least 2 clips");
        return false;
    }
    cancelRequested_.store(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pcmAudio_.store(false);
        transcoded_.store(false);
        audioDropped_.store(false);
        totalDuration_.store(0.0);
        processedDuration_.store(0.0);
        error_.clear();
        outputPath_ = outputPath;
        // 每次任务都从空的处理链路状态开始，避免“再次合并”时短暂显示上一次任务的
        // 解码器、编码器或零拷贝结果。后台线程打开编解码器后会逐项填充这些信息。
        hwAccelInfo_ = {};
        state_.store(State::Probing);
    }
    try {
        thread_ = std::thread([this, clips, outputPath, options]() mutable noexcept {
            try { mergeLoop(std::move(clips), std::move(outputPath), options); }
            catch (...) { state_.store(State::Failed); } // 连错误字符串分配失败也不能逃出线程
        });
    } catch (const std::exception& e) {
        try { fail(std::string("Cannot start merge worker: ") + e.what()); }
        catch (...) { state_.store(State::Failed); }
        return false;
    } catch (...) {
        fail("Cannot start merge worker");
        return false;
    }
    return true;
}

void VideoMerger::cancel() {
    std::lock_guard<std::mutex> lock(terminalMutex_);
    if (isRunning()) cancelRequested_.store(true);
}

VideoMerger::Status VideoMerger::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Status result;
    result.state = state_.load();
    result.totalDuration = totalDuration_.load();
    result.processedDuration = processedDuration_.load();
    result.outputPath = outputPath_;
    result.error = error_;
    result.transcoded = transcoded_.load();
    result.audioDropped = audioDropped_.load();
    result.pcmAudio = pcmAudio_.load();
    result.hardware = hwAccelInfo_;
    return result;
}

double VideoMerger::progress() const {
    double total = totalDuration_.load();
    if (total <= 0.0) return 0.0;
    double p = processedDuration_.load() / total;
    return p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p);
}

bool VideoMerger::isRunning() const {
    const auto phase = state_.load();
    return phase == State::Probing || phase == State::Merging;
}

std::string VideoMerger::outputPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return outputPath_;
}

std::string VideoMerger::error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

VideoMerger::HWAccelInfo VideoMerger::getHWAccelInfo() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hwAccelInfo_;
}

void VideoMerger::fail(const std::string& msg) noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = msg;
        state_.store(State::Failed);
    } catch (...) { state_.store(State::Failed); }
    try { LOG_ERROR("VideoMerger: " + msg); } catch (...) {}
}

void VideoMerger::updateHWAccelInfo(bool isHWDecoding, const std::string& decoderName,
                                     bool isHWEncoding, const std::string& encoderName,
                                     bool isZeroCopy, const std::string& hwDeviceType) {
    std::lock_guard<std::mutex> lock(mutex_);
    hwAccelInfo_.isHardwareDecoding = isHWDecoding;
    hwAccelInfo_.decoderName = decoderName;
    hwAccelInfo_.isHardwareEncoding = isHWEncoding;
    hwAccelInfo_.encoderName = encoderName;
    hwAccelInfo_.isZeroCopy = isZeroCopy;
    hwAccelInfo_.hwDeviceType = hwDeviceType;
}

// ─────────────────────────────────────────────
// 流拷贝路径（参数一致，零重编码）
// ─────────────────────────────────────────────

namespace {

/// 流拷贝 concat：infos 已保证全整段、视频参数一致、音频要么全无要么全一致
bool runStreamCopy(const std::vector<ClipInfo>& infos, const std::string& outputPath,
                   std::atomic<bool>& cancelFlag, std::atomic<double>& processed,
                   std::string& err) {
    bool keepAudio = (infos.front().aIdx >= 0);

    AVFormatContext* out = nullptr;
    if (avformat_alloc_output_context2(&out, nullptr, "matroska", outputPath.c_str()) < 0 || !out) {
        err = "Failed to create output context"; return false;
    }

    int outVIdx = -1, outAIdx = -1;
    bool headerWritten = false;
    StreamCursor cursor[2];  // 视频/音频各一条时间轴，均在各自输出流的时间基下

    auto cleanup = onExit([&]() {
        if (out) {
            if (!(out->oformat->flags & AVFMT_NOFILE) && out->pb) avio_closep(&out->pb);
            avformat_free_context(out);
            out = nullptr;
        }
    });

    for (size_t i = 0; i < infos.size(); ++i) {
        if (cancelFlag.load()) { cleanup(); return false; }

        AVFormatContext* in = nullptr;
        if (openMergeInput(&in, infos[i].clip.path, cancelFlag) < 0) {
            err = "Failed to open input: " + infos[i].clip.path; cleanup(); return false;
        }
        auto closeInput = onExit([&]() { avformat_close_input(&in); });
        if (avformat_find_stream_info(in, nullptr) < 0) {
            err = "Failed to probe input"; avformat_close_input(&in); cleanup(); return false;
        }
        int vIdx = infos[i].vIdx, aIdx = infos[i].aIdx;

        // 首文件：以其参数建立输出流并写文件头（后续文件参数一致，无需重建）
        if (i == 0) {
            AVStream* ov = avformat_new_stream(out, nullptr);
            avcodec_parameters_copy(ov->codecpar, in->streams[vIdx]->codecpar);
            ov->codecpar->codec_tag = 0;
            outVIdx = ov->index;
            if (keepAudio) {
                AVStream* oa = avformat_new_stream(out, nullptr);
                avcodec_parameters_copy(oa->codecpar, in->streams[aIdx]->codecpar);
                oa->codecpar->codec_tag = 0;
                outAIdx = oa->index;
            }
            if (!(out->oformat->flags & AVFMT_NOFILE)) {
                if (openMergeOutput(&out->pb, outputPath, cancelFlag) < 0) {
                    err = "Failed to open output file"; avformat_close_input(&in); cleanup(); return false;
                }
            }
            if (avformat_write_header(out, nullptr) < 0) {
                err = "Failed to write header"; avformat_close_input(&in); cleanup(); return false;
            }
            headerWritten = true;
        }

        // 逐包读取并平移时间戳：每流各自对齐到自己的游标，A/V 由各自的真实数据驱动
        int64_t fileFirst[2] = {AV_NOPTS_VALUE, AV_NOPTS_VALUE};
        int64_t segmentMax[2] = {AV_NOPTS_VALUE, AV_NOPTS_VALUE};
        AVPacket* pkt = av_packet_alloc();
        auto freePacket = onExit([&]() { av_packet_free(&pkt); });
        if (!pkt) { avformat_close_input(&in); cleanup(); err = "Cannot allocate packet"; return false; }
        int readRet = 0;
        while ((readRet = av_read_frame(in, pkt)) >= 0) {
            if (cancelFlag.load()) { av_packet_free(&pkt); avformat_close_input(&in); cleanup(); return false; }
            int outIdx = -1, slot = -1;
            if (pkt->stream_index == vIdx) { outIdx = outVIdx; slot = 0; }
            else if (keepAudio && pkt->stream_index == aIdx) { outIdx = outAIdx; slot = 1; }
            if (outIdx < 0) { av_packet_unref(pkt); continue; }

            AVRational inTb = in->streams[pkt->stream_index]->time_base;
            AVRational outTb = out->streams[outIdx]->time_base;
            av_packet_rescale_ts(pkt, inTb, outTb);
            if (pkt->dts == AV_NOPTS_VALUE) pkt->dts = pkt->pts;
            if (fileFirst[slot] == AV_NOPTS_VALUE)
                fileFirst[slot] = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : 0;
            const int64_t base = cursor[slot].alignTo(fileFirst[slot]);
            if (pkt->pts != AV_NOPTS_VALUE) pkt->pts += base;
            if (pkt->dts != AV_NOPTS_VALUE) pkt->dts += base;
            pkt->stream_index = outIdx;
            pkt->pos = -1;
            const int64_t sentDts = pkt->dts;  // muxer 会接管包，先留快照
            const int writeRet = av_interleaved_write_frame(out, pkt);
            if (writeRet >= 0 && sentDts > segmentMax[slot]) segmentMax[slot] = sentDts;
            av_packet_unref(pkt);
            if (writeRet < 0) {
                av_packet_free(&pkt); avformat_close_input(&in); cleanup();
                err = "Failed to write merged packet"; return false;
            }
        }
        av_packet_free(&pkt);
        if (readRet != AVERROR_EOF) {
            avformat_close_input(&in); cleanup(); err = "Failed to read input"; return false;
        }

        // 各流游标推进到本片段实际写出的末 DTS 之后，供下一片段对齐
        cursor[0].advancePast(segmentMax[0]);
        if (keepAudio) cursor[1].advancePast(segmentMax[1]);
        processed.store(processed.load() + (infos[i].clipDuration > 0 ? infos[i].clipDuration : 0.0));
        avformat_close_input(&in);
    }

    const int trailerRet = headerWritten ? av_write_trailer(out) : -1;
    const int closeRet = closeMergeOutput(out);
    cleanup();
    if (trailerRet < 0 || closeRet < 0) { err = "Failed to finalize merged video"; return false; }
    return true;
}

} // anonymous namespace

// ─────────────────────────────────────────────
// 转码路径辅助：编码器构建与帧编码
// ─────────────────────────────────────────────

namespace {

class PreparedVideo;

/// 转码会话：持有跨文件保持的输出与编码器状态（PTS 计数器连续递增）
struct TranscodeCtx {
    VideoMerger& merger;
    VideoMerger::HWAccelInfo hardware;  ///< 会话局部事实；并行 worker 不读共享 UI 发布块
    bool publishHardware = true;
    std::function<void(const VideoMerger::HWAccelInfo&)> hardwareChanged;
    void updateHardware(bool decoding, const std::string& decoder, bool encoding,
                        const std::string& encoder, bool zeroCopy, const std::string& device) {
        hardware = {decoding, decoder, encoding, encoder, zeroCopy, device};
        if (hardwareChanged) hardwareChanged(hardware);
        if (publishHardware)
            merger.updateHWAccelInfo(decoding, decoder, encoding, encoder, zeroCopy, device);
    }
    AVFormatContext* out  = nullptr;
    AVCodecContext*  vEnc = nullptr;
    AVCodecContext*  aEnc = nullptr;
    int   vStreamIdx = -1;
    int   aStreamIdx = -1;
    int64_t vLastPts = -1;  ///< 上一视频帧 PTS（90000 刻度）；保证跨文件 PTS 严格递增
    int64_t aNextPts = 0;   ///< 下一音频帧 PTS（采样数刻度，连续递增）
    AVAudioFifo* fifo = nullptr;
    bool keepAudio = false;
    PreparedVideo* preparedVideo = nullptr; // 并行路径最终复用视频，仅重新读取原始音频
    double preparedDuration = 0.0;
    int codecThreadLimit = 0;
    int targetSampleRate = 44100;
    int targetChannels   = 2;
    AVSampleFormat targetSampleFmt = AV_SAMPLE_FMT_FLTP; ///< 音频编码器/重采样器目标格式（AAC=FLTP，PCM=S16）
    int aFrameSize = kAudioFrameSize;                   ///< 音频每帧采样数（PCM 无编码器帧长，用固定值）
    AVCodecID aCodecId = AV_CODEC_ID_AAC;               ///< 本次音频编码格式
    AVCodecID vCodecId = AV_CODEC_ID_H264;              ///< 本次视频编码格式（KeepOriginal 重建编码器时沿用）
    AVRational targetFrameRate{25, 1}; ///< 当前片段源帧率；仅作编码器提示，输出 PTS 仍来自真实时间戳
    int targetGopSize = kDefaultGopSize; ///< 当前编码阶段使用的关键帧间隔（帧）

    // ── 硬件加速相关 ──
    std::unique_ptr<HWAccelDevice> hwDevice;  ///< 硬件设备上下文（解码+编码+缩放共享）
    AVPixelFormat hwPixFmt = AV_PIX_FMT_NONE; ///< 硬件像素格式（D3D11: d3d11，VideoToolbox: videotoolbox）
    bool useHardware = false;                 ///< 本次是否走硬件路径

    // KeepOriginal 模式：分辨率、帧率提示和 GOP 的编码阶段管理
    struct ResolutionPhase {
        int width = 0;
        int height = 0;
        AVRational frameRate{25, 1};
        int gopSize = kDefaultGopSize;
        AVBufferRef* framesCtx = nullptr;  ///< 该分辨率的 hw_frames_ctx（macOS pool=0，需手搓帧）
    };
    std::vector<ResolutionPhase> resPhases;  ///< 各分辨率阶段（KeepOriginal 模式填充）
    int currentPhaseIdx = -1;                ///< 当前所在阶段索引

#if defined(_WIN32)
    // Windows GPU 缩放：D3D11 VideoProcessor
    ID3D11VideoDevice*           d3d11VidDev = nullptr;
    ID3D11VideoContext*          d3d11VidCtx = nullptr;
    ID3D11VideoProcessor*        d3d11VProc  = nullptr;
    ID3D11VideoProcessorEnumerator* d3d11VPEnum = nullptr;
#elif defined(__APPLE__)
    // macOS GPU 缩放：VTPixelTransferSession
    void* vtTransferSession = nullptr;  ///< VTPixelTransferSessionRef，void* 避免头文件依赖
#endif
};

/// 通用：把一帧送编码器并把产出的包写入输出（frame==nullptr 表示 flush）
int encodeWriteFrame(AVFormatContext* out, AVCodecContext* enc, int streamIdx,
                     AVFrame* frame, AVPacket* pkt) {
    AVFrame* uploaded = nullptr;
    AVFrame* converted = nullptr;
    SwsContext* converter = nullptr;
    auto cleanupUpload = onExit([&]() {
        av_frame_free(&uploaded);
        av_frame_free(&converted);
        sws_freeContext(converter);
    });
    if (frame && enc->hw_frames_ctx && frame->format != enc->pix_fmt) {
        // NVENC opened with D3D11 input cannot accept CPU YUV pointers. This
        // occurs when a decoder falls back to software (e.g. AV1/libdav1d).
        const auto* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
        if (!desc || (desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) return AVERROR(ENOSYS);
        const auto* pool = reinterpret_cast<AVHWFramesContext*>(enc->hw_frames_ctx->data);
        AVFrame* source = frame;
        if (frame->format != pool->sw_format) {
            converted = av_frame_alloc();
            if (!converted) return AVERROR(ENOMEM);
            converted->format = pool->sw_format;
            converted->width = frame->width;
            converted->height = frame->height;
            int ret = av_frame_get_buffer(converted, 32);
            if (ret < 0) return ret;
            converter = sws_getContext(frame->width, frame->height,
                static_cast<AVPixelFormat>(frame->format), frame->width, frame->height,
                pool->sw_format, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!converter) return AVERROR(EINVAL);
            if (sws_scale(converter, frame->data, frame->linesize, 0, frame->height,
                          converted->data, converted->linesize) != frame->height) return AVERROR(EINVAL);
            source = converted;
        }
        uploaded = av_frame_alloc();
        if (!uploaded) return AVERROR(ENOMEM);
        int ret = av_hwframe_get_buffer(enc->hw_frames_ctx, uploaded, 0);
        if (ret >= 0) ret = av_hwframe_transfer_data(uploaded, source, 0);
        if (ret >= 0) ret = av_frame_copy_props(uploaded, frame);
        if (ret < 0) return ret;
        frame = uploaded;
    }
    int ret = avcodec_send_frame(enc, frame);
    if (ret < 0) return ret;
    while (ret >= 0) {
        ret = avcodec_receive_packet(enc, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) return 0;
        if (ret < 0) return ret;
        pkt->stream_index = streamIdx;
        av_packet_rescale_ts(pkt, enc->time_base, out->streams[streamIdx]->time_base);
        const int writeRet = av_interleaved_write_frame(out, pkt);
        av_packet_unref(pkt);
        if (writeRet < 0) return writeRet;
    }
    return 0;
}

// 前向声明（需要在 TranscodeCtx 定义之后）
bool setupVideoEncoder(TranscodeCtx& tc, int w, int h, AVRational frameRate,
                       AVCodecID codecId, std::string& err);
bool setupHardwareVideoEncoder(TranscodeCtx& tc, int w, int h, AVRational frameRate,
                                bool globalHeader, AVCodecID codecId, std::string& err);

/// 探测并返回可用的硬件编码器名称（优先级：NVENC > QSV > AMF > VideoToolbox）
/// 返回空字符串表示无可用硬件编码器
static std::string probeHardwareEncoder(AVCodecID codecId) {
    const bool hevc = (codecId == AV_CODEC_ID_HEVC);
#if defined(_WIN32)
    // Windows 优先级：NVENC（NVIDIA）> QSV（Intel）> AMF（AMD）
    const char* nvenc = hevc ? "hevc_nvenc" : "h264_nvenc";
    const char* qsv   = hevc ? "hevc_qsv"   : "h264_qsv";
    const char* amf   = hevc ? "hevc_amf"   : "h264_amf";
    const char* candidates[] = { nvenc, qsv, amf };
#elif defined(__APPLE__)
    // macOS：VideoToolbox（Apple Silicon / Intel Mac 都支持）
    const char* candidates[] = { hevc ? "hevc_videotoolbox" : "h264_videotoolbox" };
#else
    (void)hevc;
    return "";
#endif

    for (const char* name : candidates) {
        const AVCodec* codec = avcodec_find_encoder_by_name(name);
        if (codec) {
            LOG_INFO(std::string("VideoMerger: found hardware encoder: ") + name);
            return name;
        }
    }
    return "";
}

/// 构建硬件视频编码器（带 hw_device_ctx 和 hw_frames_ctx）
/// @param globalHeader KeepOriginal 模式下，阶段一需要 true（容器 extradata），阶段二需要 false（SPS/PPS in-band）
/// @param codecId      目标编码格式（H.264 或 HEVC），决定探测哪个硬件编码器
bool setupHardwareVideoEncoder(TranscodeCtx& tc, int w, int h, AVRational frameRate,
                                bool globalHeader, AVCodecID codecId, std::string& err) {
    std::string encName = probeHardwareEncoder(codecId);
    if (encName.empty()) {
        err = "No hardware encoder available";
        return false;
    }

    const AVCodec* codec = avcodec_find_encoder_by_name(encName.c_str());
    if (!codec) {
        err = "Hardware encoder disappeared after probe";
        return false;
    }

    tc.vEnc = avcodec_alloc_context3(codec);
    if (!tc.vEnc) { err = "Cannot allocate video encoder"; return false; }
    tc.vEnc->thread_count = tc.codecThreadLimit;
    tc.vEnc->width = w;
    tc.vEnc->height = h;
    tc.vEnc->pix_fmt = tc.hwPixFmt;  // 硬件像素格式（d3d11 或 videotoolbox）
    tc.vEnc->time_base = AVRational{1, 90000};
    tc.vEnc->framerate = frameRate;
    tc.vEnc->bit_rate = kVideoBitRate;
    tc.vEnc->gop_size = normalizeGopSize(tc.targetGopSize);

    // 硬件编码器和下面的硬件帧池必须引用同一个设备上下文。这样解码输出、GPU
    // 缩放输出和编码输入都属于同一块显存，D3D11/VideoToolbox 才能保持零拷贝。
    if (!tc.hwDevice || !tc.hwDevice->avDeviceContext()) {
        err = "Hardware device context is not available";
        avcodec_free_context(&tc.vEnc);
        return false;
    }
    tc.vEnc->hw_device_ctx = av_buffer_ref(tc.hwDevice->avDeviceContext());
    if (!tc.vEnc->hw_device_ctx) {
        err = "Failed to reference hardware device context";
        avcodec_free_context(&tc.vEnc);
        return false;
    }

    // 编码器接收的是 GPU 帧，因此仅设置 hw_device_ctx 不够，还必须提供描述输入
    // 帧格式、尺寸和分配方式的 hw_frames_ctx。NVENC 缺少它时会在 avcodec_open2()
    // 直接报 “hw_frames_ctx must be set when using GPU frames as input”。
#if defined(_WIN32) || defined(__APPLE__)
    AVBufferRef* framesCtx = av_hwframe_ctx_alloc(tc.hwDevice->avDeviceContext());
    if (!framesCtx) {
        err = "av_hwframe_ctx_alloc failed";
        avcodec_free_context(&tc.vEnc);
        return false;
    }
    AVHWFramesContext* fc = reinterpret_cast<AVHWFramesContext*>(framesCtx->data);
    fc->format = tc.hwPixFmt;
    fc->sw_format = AV_PIX_FMT_NV12;
    fc->width = w;
    fc->height = h;

#if defined(_WIN32)
    // D3D11 使用固定大小的数组纹理池。VideoProcessor 会把缩放结果直接写入这些
    // NV12 纹理，NVENC 再读取同一纹理；RENDER_TARGET 是创建输出视图的必要标志。
    // 16 个 surface 可覆盖解码、缩放和 NVENC 异步编码期间同时在途的帧。
    fc->initial_pool_size = 16;
    auto* d3d11Frames = reinterpret_cast<AVD3D11VAFramesContext*>(fc->hwctx);
    d3d11Frames->BindFlags = D3D11_BIND_RENDER_TARGET;
#else
    // macOS 的 VideoToolbox 帧由 CVPixelBufferPool/调用方按需创建；FFmpeg 4.4.6
    // 要求这里使用动态池（initial_pool_size=0），不能套用 D3D11 的固定纹理池。
    fc->initial_pool_size = 0;
#endif

    const int framesRet = av_hwframe_ctx_init(framesCtx);
    if (framesRet < 0) {
        char errBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(framesRet, errBuf, sizeof(errBuf));
        err = std::string("av_hwframe_ctx_init failed: ") + errBuf;
        av_buffer_unref(&framesCtx);
        avcodec_free_context(&tc.vEnc);
        return false;
    }
    // AVCodecContext 接管该引用；编码器关闭时会自动释放帧池。
    tc.vEnc->hw_frames_ctx = framesCtx;
#endif

    if (std::string(encName).find("_nvenc") != std::string::npos) {
        // Bound retained input frames; the encoder pool has 16 surfaces.
        const int delayRet = av_opt_set_int(tc.vEnc->priv_data, "delay", 4, 0);
        if (delayRet < 0) { err = "Cannot configure NVENC input delay"; avcodec_free_context(&tc.vEnc); return false; }
    }

    // GLOBAL_HEADER：KeepOriginal 阶段一必须设（容器 extradata），阶段二不设（SPS/PPS in-band）
    if (globalHeader || (tc.out->oformat->flags & AVFMT_GLOBALHEADER)) {
        tc.vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    // 打开编码器
    const int ret = avcodec_open2(tc.vEnc, codec, nullptr);
    if (ret < 0) {
        char errBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, errBuf, sizeof(errBuf));
        err = std::string("avcodec_open2(") + encName + ") failed: " + errBuf;
        avcodec_free_context(&tc.vEnc);
        return false;
    }

    // 挂流到输出容器
    AVStream* st = avformat_new_stream(tc.out, nullptr);
    if (!st) {
        err = "avformat_new_stream failed";
        avcodec_free_context(&tc.vEnc);
        return false;
    }
    avcodec_parameters_from_context(st->codecpar, tc.vEnc);
    // HEVC 在 MP4/MOV 中写 hvc1，理由同 setupVideoEncoder
    if (codecId == AV_CODEC_ID_HEVC) st->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    st->time_base = tc.vEnc->time_base;
    tc.vStreamIdx = st->index;

    LOG_INFO(std::string("VideoMerger: hardware video encoder opened: ") + encName +
             " " + std::to_string(w) + "x" + std::to_string(h) +
             ", fps=" + std::to_string(av_q2d(frameRate)) +
             ", gop=" + std::to_string(tc.vEnc->gop_size) +
             " (extradata=" + std::to_string(tc.vEnc->extradata_size) + " bytes)");
    return true;
}

// ─────────────────────────────────────────────
// GPU 硬件缩放（Unified 模式）
// ─────────────────────────────────────────────

#if defined(_WIN32)
/// 初始化 D3D11 VideoProcessor（Unified 模式缩放用）
bool initD3D11VideoProcessor(TranscodeCtx& tc, int srcW, int srcH, int dstW, int dstH, std::string& err) {
    if (!tc.hwDevice || !tc.hwDevice->nativeDevice()) {
        err = "D3D11 device not available";
        return false;
    }

    ID3D11Device* d3dDev = static_cast<ID3D11Device*>(tc.hwDevice->nativeDevice());

    // 获取 ID3D11VideoDevice
    HRESULT hr = d3dDev->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&tc.d3d11VidDev);
    if (FAILED(hr) || !tc.d3d11VidDev) {
        err = "QueryInterface(ID3D11VideoDevice) failed";
        return false;
    }

    // 获取 ID3D11DeviceContext 并查询 ID3D11VideoContext
    ID3D11DeviceContext* d3dCtx = nullptr;
    d3dDev->GetImmediateContext(&d3dCtx);
    if (d3dCtx) {
        hr = d3dCtx->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&tc.d3d11VidCtx);
        d3dCtx->Release();
        if (FAILED(hr) || !tc.d3d11VidCtx) {
            err = "QueryInterface(ID3D11VideoContext) failed";
            return false;
        }
    } else {
        err = "GetImmediateContext failed";
        return false;
    }

    // 创建 VideoProcessorEnumerator
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDesc = {};
    contentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    contentDesc.InputWidth = srcW;
    contentDesc.InputHeight = srcH;
    contentDesc.OutputWidth = dstW;
    contentDesc.OutputHeight = dstH;
    contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    hr = tc.d3d11VidDev->CreateVideoProcessorEnumerator(&contentDesc, &tc.d3d11VPEnum);
    if (FAILED(hr) || !tc.d3d11VPEnum) {
        err = "CreateVideoProcessorEnumerator failed";
        return false;
    }

    // 创建 VideoProcessor
    hr = tc.d3d11VidDev->CreateVideoProcessor(tc.d3d11VPEnum, 0, &tc.d3d11VProc);
    if (FAILED(hr) || !tc.d3d11VProc) {
        err = "CreateVideoProcessor failed";
        return false;
    }

    LOG_INFO("VideoMerger: D3D11 VideoProcessor initialized for " +
             std::to_string(srcW) + "x" + std::to_string(srcH) + " -> " +
             std::to_string(dstW) + "x" + std::to_string(dstH));
    return true;
}

/// 清理 D3D11 VideoProcessor 资源
void cleanupD3D11VideoProcessor(TranscodeCtx& tc) {
    if (tc.d3d11VProc) { tc.d3d11VProc->Release(); tc.d3d11VProc = nullptr; }
    if (tc.d3d11VPEnum) { tc.d3d11VPEnum->Release(); tc.d3d11VPEnum = nullptr; }
    if (tc.d3d11VidCtx) { tc.d3d11VidCtx->Release(); tc.d3d11VidCtx = nullptr; }
    if (tc.d3d11VidDev) { tc.d3d11VidDev->Release(); tc.d3d11VidDev = nullptr; }
}

#elif defined(__APPLE__)
/// 初始化 VTPixelTransferSession（Unified 模式缩放用）
bool initVTPixelTransferSession(TranscodeCtx& tc, std::string& err) {
    VTPixelTransferSessionRef session = nullptr;
    OSStatus status = VTPixelTransferSessionCreate(kCFAllocatorDefault, &session);
    if (status != noErr || !session) {
        err = "VTPixelTransferSessionCreate failed";
        return false;
    }
    tc.vtTransferSession = session;
    LOG_INFO("VideoMerger: VTPixelTransferSession initialized");
    return true;
}

/// 清理 VTPixelTransferSession 资源
void cleanupVTPixelTransferSession(TranscodeCtx& tc) {
    if (tc.vtTransferSession) {
        CFRelease((VTPixelTransferSessionRef)tc.vtTransferSession);
        tc.vtTransferSession = nullptr;
    }
}
#endif

/// GPU 硬件缩放：输入硬件帧 → 输出目标尺寸硬件帧（保持宽高比 + 黑边填充）
/// 返回 nullptr 表示失败（调用方应回退软件缩放）
AVFrame* scaleFrameHardware(TranscodeCtx& tc, AVFrame* srcFrame, int dstW, int dstH) {
    if (!srcFrame || !srcFrame->hw_frames_ctx) {
        return nullptr;
    }

#if defined(_WIN32)
    // Windows: D3D11 VideoProcessor 缩放
    if (!tc.d3d11VProc || !tc.d3d11VidCtx) {
        return nullptr;
    }

    // 从源帧提取 ID3D11Texture2D
    AVHWFramesContext* srcFramesCtx = (AVHWFramesContext*)srcFrame->hw_frames_ctx->data;
    ID3D11Texture2D* srcTexture = (ID3D11Texture2D*)srcFrame->data[0];
    int srcIdx = (int)(intptr_t)srcFrame->data[1];

    if (!srcTexture) {
        return nullptr;
    }

    // 分配目标帧（从编码器的 hw_frames_ctx 池）
    AVFrame* dstFrame = av_frame_alloc();
    if (!dstFrame) {
        return nullptr;
    }

    // Windows 可以用 av_hwframe_get_buffer（不像 macOS FFmpeg 4.4.6）
    int ret = av_hwframe_get_buffer(tc.vEnc->hw_frames_ctx, dstFrame, 0);
    if (ret < 0) {
        av_frame_free(&dstFrame);
        return nullptr;
    }

    ID3D11Texture2D* dstTexture = (ID3D11Texture2D*)dstFrame->data[0];
    int dstIdx = (int)(intptr_t)dstFrame->data[1];

    // 创建输入/输出视图
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inViewDesc = {};
    inViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    inViewDesc.Texture2D.ArraySlice = srcIdx;

    ID3D11VideoProcessorInputView* inView = nullptr;
    HRESULT hr = tc.d3d11VidDev->CreateVideoProcessorInputView(srcTexture, tc.d3d11VPEnum, &inViewDesc, &inView);
    if (FAILED(hr) || !inView) {
        av_frame_free(&dstFrame);
        return nullptr;
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outViewDesc = {};
    D3D11_TEXTURE2D_DESC dstTextureDesc = {};
    dstTexture->GetDesc(&dstTextureDesc);
    if (dstTextureDesc.ArraySize > 1) {
        // FFmpeg 的 D3D11 硬件帧通常共享一个纹理数组，data[1] 保存当前帧
        // 对应的 array slice。输出视图的 Texture2D 成员只有 MipSlice，
        // 数组下标必须通过 Texture2DArray.FirstArraySlice 指定。
        outViewDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY;
        outViewDesc.Texture2DArray.MipSlice = 0;
        outViewDesc.Texture2DArray.FirstArraySlice = static_cast<UINT>(dstIdx);
        outViewDesc.Texture2DArray.ArraySize = 1;
    } else {
        // 独立二维纹理没有 array slice，只需选择第 0 级 mip。
        outViewDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        outViewDesc.Texture2D.MipSlice = 0;
    }

    ID3D11VideoProcessorOutputView* outView = nullptr;
    hr = tc.d3d11VidDev->CreateVideoProcessorOutputView(dstTexture, tc.d3d11VPEnum, &outViewDesc, &outView);
    if (FAILED(hr) || !outView) {
        inView->Release();
        av_frame_free(&dstFrame);
        return nullptr;
    }

    // 计算保持宽高比的目标区域（letterbox/pillarbox）
    int srcW = srcFrame->width, srcH = srcFrame->height;
    float srcAspect = (float)srcW / srcH;
    float dstAspect = (float)dstW / dstH;
    RECT dstRect;
    if (srcAspect > dstAspect) {
        // 源更宽，上下黑边
        int scaledH = (int)(dstW / srcAspect);
        int offsetY = (dstH - scaledH) / 2;
        dstRect = {0, offsetY, dstW, offsetY + scaledH};
    } else {
        // 源更高，左右黑边
        int scaledW = (int)(dstH * srcAspect);
        int offsetX = (dstW - scaledW) / 2;
        dstRect = {offsetX, 0, offsetX + scaledW, dstH};
    }

    // 执行缩放
    D3D11_VIDEO_PROCESSOR_STREAM stream = {};
    stream.Enable = TRUE;
    stream.pInputSurface = inView;
    RECT srcRect = {0, 0, srcW, srcH};
    tc.d3d11VidCtx->VideoProcessorSetStreamSourceRect(tc.d3d11VProc, 0, TRUE, &srcRect);
    tc.d3d11VidCtx->VideoProcessorSetStreamDestRect(tc.d3d11VProc, 0, TRUE, &dstRect);

    hr = tc.d3d11VidCtx->VideoProcessorBlt(tc.d3d11VProc, outView, 0, 1, &stream);

    inView->Release();
    outView->Release();

    if (FAILED(hr)) {
        av_frame_free(&dstFrame);
        return nullptr;
    }

    dstFrame->pts = srcFrame->pts;
    dstFrame->pict_type = srcFrame->pict_type;
    return dstFrame;

#elif defined(__APPLE__)
    // macOS: VTPixelTransferSession 缩放
    if (!tc.vtTransferSession) {
        return nullptr;
    }

    CVPixelBufferRef srcPB = (CVPixelBufferRef)srcFrame->data[3];
    if (!srcPB) {
        return nullptr;
    }

    // 创建目标 CVPixelBuffer（IOSurface-backed NV12）
    CFDictionaryRef empty = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0,
                                               &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    const void* keys[] = { kCVPixelBufferIOSurfacePropertiesKey };
    const void* vals[] = { empty };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                               &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferRef dstPB = nullptr;
    CVReturn cvRet = CVPixelBufferCreate(kCFAllocatorDefault, dstW, dstH,
                                         kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                         attrs, &dstPB);
    CFRelease(attrs);
    CFRelease(empty);

    if (cvRet != kCVReturnSuccess || !dstPB) {
        return nullptr;
    }

    // 执行缩放（VTPixelTransferSession 自动保持宽高比 + 黑边）
    VTPixelTransferSessionRef session = (VTPixelTransferSessionRef)tc.vtTransferSession;
    OSStatus status = VTPixelTransferSessionTransferImage(session, srcPB, dstPB);
    if (status != noErr) {
        CFRelease(dstPB);
        return nullptr;
    }

    // 包装成 AVFrame（引用计数帧，buf[0] 析构时 CFRelease）
    AVFrame* dstFrame = av_frame_alloc();
    if (!dstFrame) {
        CFRelease(dstPB);
        return nullptr;
    }

    dstFrame->format = AV_PIX_FMT_VIDEOTOOLBOX;
    dstFrame->width = dstW;
    dstFrame->height = dstH;
    dstFrame->data[3] = (uint8_t*)dstPB;
    dstFrame->buf[0] = av_buffer_create((uint8_t*)dstPB, 1,
        [](void* opaque, uint8_t*) { if (opaque) CFRelease((CVPixelBufferRef)opaque); },
        dstPB, 0);

    if (tc.vEnc && tc.vEnc->hw_frames_ctx) {
        dstFrame->hw_frames_ctx = av_buffer_ref(tc.vEnc->hw_frames_ctx);
    }

    dstFrame->pts = srcFrame->pts;
    dstFrame->pict_type = srcFrame->pict_type;
    return dstFrame;
#else
    return nullptr;
#endif
}

// ─────────────────────────────────────────────
// KeepOriginal 模式：编码参数分段管理
// ─────────────────────────────────────────────

/// 检测并切换编码器分辨率、源帧率提示和 GOP（KeepOriginal 模式）
/// 返回 true 表示发生了切换（编码器已重建），false 表示无需切换
bool switchEncoderParametersIfNeeded(TranscodeCtx& tc, int newW, int newH,
                                     AVPacket* pkt, std::string& err) {
    // 首次编码：编码器已经按首个片段建好，这里只登记供后续片段比较的参数快照。
    if (tc.currentPhaseIdx < 0) {
        tc.currentPhaseIdx = 0;
        TranscodeCtx::ResolutionPhase phase;
        phase.width = newW;
        phase.height = newH;
        phase.frameRate = tc.targetFrameRate;
        phase.gopSize = normalizeGopSize(tc.targetGopSize);
#if defined(__APPLE__)
        // macOS 需要预建 frames_ctx（pool=0）
        if (tc.useHardware && tc.hwDevice) {
            AVBufferRef* framesCtx = av_hwframe_ctx_alloc(tc.hwDevice->avDeviceContext());
            if (framesCtx) {
                AVHWFramesContext* fc = (AVHWFramesContext*)framesCtx->data;
                fc->format = AV_PIX_FMT_VIDEOTOOLBOX;
                fc->sw_format = AV_PIX_FMT_NV12;
                fc->width = newW;
                fc->height = newH;
                fc->initial_pool_size = 0;
                if (av_hwframe_ctx_init(framesCtx) == 0) {
                    phase.framesCtx = framesCtx;
                } else {
                    av_buffer_unref(&framesCtx);
                }
            }
        }
#endif
        tc.resPhases.push_back(phase);
        return false;
    }

    // GOP 和 framerate 都是编码器初始化参数，不能在 avcodec_open2() 后直接改写。
    // 任一参数发生变化时先 flush，再按当前源片段的参数重建编码器。
    const auto& curPhase = tc.resPhases[tc.currentPhaseIdx];
    const int newGopSize = normalizeGopSize(tc.targetGopSize);
    const bool sameFrameRate = av_cmp_q(curPhase.frameRate, tc.targetFrameRate) == 0;
    if (curPhase.width == newW && curPhase.height == newH &&
        curPhase.gopSize == newGopSize && sameFrameRate) {
        return false;  // 无需切换
    }

    LOG_INFO("VideoMerger: encoder parameter switch: " +
             std::to_string(curPhase.width) + "x" + std::to_string(curPhase.height) + " -> " +
             std::to_string(newW) + "x" + std::to_string(newH) +
             ", fps=" + std::to_string(av_q2d(curPhase.frameRate)) + " -> " +
             std::to_string(av_q2d(tc.targetFrameRate)) +
             ", gop=" + std::to_string(curPhase.gopSize) + " -> " +
             std::to_string(newGopSize));

    // flush 当前编码器
    encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, nullptr, pkt);

    // 释放旧编码器
    avcodec_free_context(&tc.vEnc);

    // 重建编码器（阶段二不设 GLOBAL_HEADER，让 SPS/PPS in-band）
    bool success = false;
    if (tc.useHardware) {
        success = setupHardwareVideoEncoder(tc, newW, newH, tc.targetFrameRate, false, tc.vCodecId, err);
    } else {
        success = setupVideoEncoder(tc, newW, newH, tc.targetFrameRate, tc.vCodecId, err);
    }

    if (!success) {
        return false;
    }

    // 记录新分辨率阶段
    tc.currentPhaseIdx = static_cast<int>(tc.resPhases.size());
    TranscodeCtx::ResolutionPhase phase;
    phase.width = newW;
    phase.height = newH;
    phase.frameRate = tc.targetFrameRate;
    phase.gopSize = newGopSize;
#if defined(__APPLE__)
    if (tc.useHardware && tc.hwDevice) {
        AVBufferRef* framesCtx = av_hwframe_ctx_alloc(tc.hwDevice->avDeviceContext());
        if (framesCtx) {
            AVHWFramesContext* fc = (AVHWFramesContext*)framesCtx->data;
            fc->format = AV_PIX_FMT_VIDEOTOOLBOX;
            fc->sw_format = AV_PIX_FMT_NV12;
            fc->width = newW;
            fc->height = newH;
            fc->initial_pool_size = 0;
            if (av_hwframe_ctx_init(framesCtx) == 0) {
                phase.framesCtx = framesCtx;
            } else {
                av_buffer_unref(&framesCtx);
            }
        }
    }
#endif
    tc.resPhases.push_back(phase);

    LOG_INFO("VideoMerger: encoder rebuilt at " +
             std::to_string(newW) + "x" + std::to_string(newH) +
             ", fps=" + std::to_string(av_q2d(tc.targetFrameRate)) +
             ", gop=" + std::to_string(newGopSize) +
             " (phase " + std::to_string(tc.currentPhaseIdx) +
             ", extradata=" + std::to_string(tc.vEnc->extradata_size) + " bytes)");
    return true;
}

// ─────────────────────────────────────────────
// 硬件解码器
// ─────────────────────────────────────────────

/// 硬件解码器像素格式回调（get_format）：选择硬件像素格式
static enum AVPixelFormat hwGetFormat(AVCodecContext* ctx, const enum AVPixelFormat* pixFmts) {
    // 优先选择硬件格式
    for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
#if defined(_WIN32)
        if (*p == AV_PIX_FMT_D3D11) {
            return *p;
        }
#elif defined(__APPLE__)
        if (*p == AV_PIX_FMT_VIDEOTOOLBOX) {
            return *p;
        }
#endif
    }
    // 回退软件格式
    for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
        const auto* desc = av_pix_fmt_desc_get(*p);
        if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return AV_PIX_FMT_NONE;
}

/// 尝试以硬件加速打开视频解码器
/// 成功返回解码器上下文，失败返回 nullptr（调用方应回退软件解码）
AVCodecContext* openHardwareDecoder(AVStream* st, TranscodeCtx& tc, std::string& err) {
    if (!tc.hwDevice || !tc.hwDevice->avDeviceContext()) {
        err = "Hardware device not initialized";
        return nullptr;
    }

    const AVCodec* dec = nullptr;
    void* iterator = nullptr;
    const AVCodec* candidate;
    while ((candidate = av_codec_iterate(&iterator))) {
        if (!av_codec_is_decoder(candidate) || candidate->id != st->codecpar->codec_id) continue;
        for (int i = 0; ; ++i) {
            const auto* config = avcodec_get_hw_config(candidate, i);
            if (!config) break;
            if (config->pix_fmt == tc.hwPixFmt &&
                (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
                dec = candidate;
                break;
            }
        }
        if (dec) break;
    }
    if (!dec) {
        err = "No decoder supports the selected hardware pixel format";
        return nullptr;
    }

    AVCodecContext* ctx = avcodec_alloc_context3(dec);
    if (!ctx) {
        err = "avcodec_alloc_context3 failed";
        return nullptr;
    }

    avcodec_parameters_to_context(ctx, st->codecpar);
    ctx->thread_count = tc.codecThreadLimit;
    // D3D11 decoder reference/thread surfaces plus in-flight output. AV1's
    // default fixed pool (12) leaves no room for downstream consumers.
#if defined(_WIN32)
    ctx->extra_hw_frames = 32;
#endif
    ctx->hw_device_ctx = av_buffer_ref(tc.hwDevice->avDeviceContext());
    ctx->get_format = hwGetFormat;

    int ret = avcodec_open2(ctx, dec, nullptr);
    if (ret < 0) {
        char errBuf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, errBuf, sizeof(errBuf));
        err = std::string("avcodec_open2(hardware) failed: ") + errBuf;
        avcodec_free_context(&ctx);
        return nullptr;
    }

    LOG_INFO(std::string("VideoMerger: hardware-capable video decoder opened: ") + dec->name +
             " (" + std::to_string(st->codecpar->width) + "x" + std::to_string(st->codecpar->height) + ")");
    return ctx;
}

// ─────────────────────────────────────────────
// 视频帧处理：硬件/软件分支
// ─────────────────────────────────────────────

#if defined(_WIN32)
// Do not lend decoder surfaces to an asynchronous encoder. A GPU copy into
// the encoder-owned pool releases the decoder's small fixed pool immediately.
AVFrame* copyFrameToEncoderPool(TranscodeCtx& tc, AVFrame* source, std::string& err) {
    auto* sourcePool = reinterpret_cast<AVHWFramesContext*>(source->hw_frames_ctx->data);
    auto* targetPool = reinterpret_cast<AVHWFramesContext*>(tc.vEnc->hw_frames_ctx->data);
    if (sourcePool->sw_format != targetPool->sw_format) {
        if (!tc.d3d11VidDev && !initD3D11VideoProcessor(tc, source->width, source->height,
                                                      tc.vEnc->width, tc.vEnc->height, err)) return nullptr;
        auto* converted = scaleFrameHardware(tc, source, tc.vEnc->width, tc.vEnc->height);
        if (!converted) err = "Cannot convert GPU frame into encoder pool";
        return converted;
    }
    AVFrame* target = av_frame_alloc();
    if (!target) { err = "Cannot allocate GPU output frame"; return nullptr; }
    int ret = av_hwframe_get_buffer(tc.vEnc->hw_frames_ctx, target, 0);
    if (ret < 0) { av_frame_free(&target); err = "Encoder GPU surface pool exhausted"; return nullptr; }
    auto* srcTexture = reinterpret_cast<ID3D11Texture2D*>(source->data[0]);
    auto* dstTexture = reinterpret_cast<ID3D11Texture2D*>(target->data[0]);
    const auto srcSlice = static_cast<UINT>(reinterpret_cast<uintptr_t>(source->data[1]));
    const auto dstSlice = static_cast<UINT>(reinterpret_cast<uintptr_t>(target->data[1]));
    D3D11_TEXTURE2D_DESC srcDesc{}, dstDesc{};
    srcTexture->GetDesc(&srcDesc); dstTexture->GetDesc(&dstDesc);
    if (srcDesc.Format != dstDesc.Format || srcSlice >= srcDesc.ArraySize || dstSlice >= dstDesc.ArraySize ||
        source->width > static_cast<int>(srcDesc.Width) || source->height > static_cast<int>(srcDesc.Height) ||
        source->width > static_cast<int>(dstDesc.Width) || source->height > static_cast<int>(dstDesc.Height)) {
        av_frame_free(&target); err = "Incompatible decoder/encoder GPU surfaces"; return nullptr;
    }
    auto* device = reinterpret_cast<AVD3D11VADeviceContext*>(targetPool->device_ctx->hwctx);
    D3D11_BOX box{0, 0, 0, static_cast<UINT>(source->width), static_cast<UINT>(source->height), 1};
    device->lock(device->lock_ctx);
    device->device_context->CopySubresourceRegion(dstTexture, dstSlice, 0, 0, 0, srcTexture, srcSlice, &box);
    device->unlock(device->lock_ctx);
    ret = av_frame_copy_props(target, source);
    if (ret < 0) { av_frame_free(&target); err = "Cannot copy GPU frame properties"; return nullptr; }
    return target;
}
#endif

/// 处理一个解码后的视频帧（硬件或软件路径）
/// 返回处理后的编码器输入帧（nullptr 表示跳过或失败）
AVFrame* processVideoFrame(TranscodeCtx& tc, AVFrame* srcFrame, int targetW, int targetH,
                            SwsContext*& sws, AVFrame*& swDstFrame,
                            const MergeOptions& options, AVPacket* pkt, std::string& err) {
    if (!srcFrame) return nullptr;

    int srcW = srcFrame->width;
    int srcH = srcFrame->height;
    AVFrame* downloaded = nullptr;
    auto cleanupDownload = onExit([&]() { av_frame_free(&downloaded); });
    auto downloadSource = [&]() {
        downloaded = av_frame_alloc();
        if (!downloaded) { err = "Cannot allocate hardware download frame"; return false; }
        const int ret = av_hwframe_transfer_data(downloaded, srcFrame, 0);
        if (ret < 0) { err = "Cannot download hardware frame for software conversion"; return false; }
        srcFrame = downloaded;
        return true;
    };
    const bool gpuFrame = srcFrame->hw_frames_ctx && srcFrame->format == tc.hwPixFmt;
    const bool zeroCopy = gpuFrame && tc.hardware.isHardwareEncoding &&
        (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal ||
         (srcW == targetW && srcH == targetH) || tc.hardware.isZeroCopy);
    if (tc.hardware.isHardwareDecoding != gpuFrame || tc.hardware.isZeroCopy != zeroCopy) {
        const auto info = tc.hardware;
        tc.updateHardware(gpuFrame, info.decoderName, info.isHardwareEncoding,
                          info.encoderName, zeroCopy, info.hwDeviceType);
    }
    if (srcFrame->hw_frames_ctx && !tc.hardware.isHardwareEncoding && !downloadSource()) return nullptr;

    // KeepOriginal 模式：检测分辨率、源帧率提示或 GOP 是否需要切换。
    if (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal) {
        if (tc.useHardware) {
            // 硬件路径：检测并重建编码器
            if (switchEncoderParametersIfNeeded(tc, srcW, srcH, pkt, err)) {
                // 编码器已重建，继续使用新编码器
            }
        } else {
            // 软件路径：KeepOriginal 同样按当前片段参数切换编码器。
            switchEncoderParametersIfNeeded(tc, srcW, srcH, pkt, err);
        }
        // KeepOriginal 不缩放，直接返回源帧（或克隆）
        if (srcFrame->hw_frames_ctx) {
#if defined(_WIN32)
            return copyFrameToEncoderPool(tc, srcFrame, err);
#else
            return av_frame_clone(srcFrame);  // 硬件帧必须克隆（解码器帧池会复用）
#endif
        } else {
            // 软件帧：需要转换为编码器输入格式（YUV420P）
            if (!sws) {
                sws = sws_getContext(srcW, srcH, (AVPixelFormat)srcFrame->format,
                                     srcW, srcH, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                                     nullptr, nullptr, nullptr);
                swDstFrame = av_frame_alloc();
                swDstFrame->format = AV_PIX_FMT_YUV420P;
                swDstFrame->width = srcW;
                swDstFrame->height = srcH;
                av_frame_get_buffer(swDstFrame, 0);
            }
            if (av_frame_make_writable(swDstFrame) < 0) return nullptr;
            sws_scale(sws, srcFrame->data, srcFrame->linesize, 0, srcH,
                      swDstFrame->data, swDstFrame->linesize);
            return swDstFrame;  // 返回缓存帧指针（调用方不释放）
        }
    }

    // Unified 模式：缩放到目标分辨率
    if (srcW == targetW && srcH == targetH) {
        // 尺寸已匹配，无需缩放
        if (srcFrame->hw_frames_ctx) {
#if defined(_WIN32)
            return copyFrameToEncoderPool(tc, srcFrame, err);
#else
            return av_frame_clone(srcFrame);
#endif
        } else {
            if (!sws) {
                sws = sws_getContext(srcW, srcH, (AVPixelFormat)srcFrame->format,
                                     targetW, targetH, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                                     nullptr, nullptr, nullptr);
                swDstFrame = av_frame_alloc();
                swDstFrame->format = AV_PIX_FMT_YUV420P;
                swDstFrame->width = targetW;
                swDstFrame->height = targetH;
                av_frame_get_buffer(swDstFrame, 0);
            }
            if (av_frame_make_writable(swDstFrame) < 0) return nullptr;
            sws_scale(sws, srcFrame->data, srcFrame->linesize, 0, srcH,
                      swDstFrame->data, swDstFrame->linesize);
            return swDstFrame;
        }
    }

    // 需要缩放
    if (tc.useHardware && srcFrame->hw_frames_ctx) {
        // 硬件路径：GPU 缩放
        AVFrame* scaledFrame = scaleFrameHardware(tc, srcFrame, targetW, targetH);
        if (scaledFrame) {
            const auto info = tc.hardware;
            if (!info.isZeroCopy)
                tc.updateHardware(info.isHardwareDecoding, info.decoderName, info.isHardwareEncoding,
                                  info.encoderName, true, info.hwDeviceType);
            return scaledFrame;  // 新分配的帧，调用方需释放
        }
        // GPU 缩放失败，回退软件（需先下载到 CPU）
        LOG_WARN("VideoMerger: GPU scaling failed, falling back to software");
        if (!downloadSource()) return nullptr;
        const auto info = tc.hardware;
        tc.updateHardware(info.isHardwareDecoding, info.decoderName, info.isHardwareEncoding,
                          info.encoderName, false, info.hwDeviceType);
    }

    // 软件路径：sws_scale
    if (!sws || swDstFrame->width != targetW || swDstFrame->height != targetH) {
        if (sws) sws_freeContext(sws);
        sws = sws_getContext(srcW, srcH, (AVPixelFormat)srcFrame->format,
                             targetW, targetH, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                             nullptr, nullptr, nullptr);
        if (swDstFrame) av_frame_free(&swDstFrame);
        swDstFrame = av_frame_alloc();
        swDstFrame->format = AV_PIX_FMT_YUV420P;
        swDstFrame->width = targetW;
        swDstFrame->height = targetH;
        av_frame_get_buffer(swDstFrame, 0);
    }

    if (av_frame_make_writable(swDstFrame) < 0) return nullptr;
    sws_scale(sws, srcFrame->data, srcFrame->linesize, 0, srcH,
              swDstFrame->data, swDstFrame->linesize);
    return swDstFrame;
}

/// 构建软件视频编码器并挂到输出（H.264 或 HEVC）
/// time_base 取细粒度 1/90000：视频 PTS 由各帧真实时间戳驱动（见 transcodeFile），
/// 以兼容「不同输入文件帧率不一致」——若按固定帧率计数摆放，帧率不同的片段会
/// 出现快放/慢放并与音频失步。framerate 仅作 x264/x265 码控提示。
bool setupVideoEncoder(TranscodeCtx& tc, int w, int h, AVRational frameRate,
                       AVCodecID codecId, std::string& err) {
    const AVCodec* codec = avcodec_find_encoder(codecId);
    if (!codec) {
        err = std::string(avcodec_get_name(codecId)) + " encoder not found";
        return false;
    }
    tc.vEnc = avcodec_alloc_context3(codec);
    tc.vEnc->width = w;
    tc.vEnc->height = h;
    tc.vEnc->pix_fmt = AV_PIX_FMT_YUV420P;
    tc.vEnc->thread_count = tc.codecThreadLimit;
    tc.vEnc->time_base = AVRational{1, 90000};
    tc.vEnc->framerate = frameRate;
    tc.vEnc->bit_rate = kVideoBitRate;
    tc.vEnc->gop_size = normalizeGopSize(tc.targetGopSize);
    av_opt_set(tc.vEnc->priv_data, "crf", "23", 0);
    av_opt_set(tc.vEnc->priv_data, "preset", "medium", 0);
    if (tc.out->oformat->flags & AVFMT_GLOBALHEADER)
        tc.vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    const int openRet = avcodec_open2(tc.vEnc, codec, nullptr);
    if (openRet < 0) {
        err = std::string("Failed to open ") + avcodec_get_name(codecId) + " encoder";
        avcodec_free_context(&tc.vEnc);
        return false;
    }

    AVStream* st = avformat_new_stream(tc.out, nullptr);
    if (!st) {
        err = "avformat_new_stream failed";
        avcodec_free_context(&tc.vEnc);
        return false;
    }
    avcodec_parameters_from_context(st->codecpar, tc.vEnc);
    // MP4/MOV 的 HEVC 默认写成 hev1（参数集 in-band），QuickTime/AVFoundation 只认 hvc1。
    // 本合并器的编码器都带 GLOBAL_HEADER，参数集在 extradata 中，写 hvc1 是正确且兼容的选择。
    if (codecId == AV_CODEC_ID_HEVC) st->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    st->time_base = tc.vEnc->time_base;
    tc.vStreamIdx = st->index;
    LOG_INFO(std::string("VideoMerger: software video encoder opened: ") + codec->name +
             " " + std::to_string(w) + "x" + std::to_string(h) +
             ", fps=" + std::to_string(av_q2d(frameRate)) +
             ", gop=" + std::to_string(tc.vEnc->gop_size));
    return true;
}

/// 构建音频编码器并挂到输出（AAC 平面浮点 / PCM s16 交错）
/// PCM 无编码器内部帧长概念，因此每帧长度、采样格式与 FIFO 格式都随 codecId 切换。
bool setupAudioEncoder(TranscodeCtx& tc, AVCodecID codecId, std::string& err) {
    const AVCodec* codec = avcodec_find_encoder(codecId);
    if (!codec) {
        err = std::string(avcodec_get_name(codecId)) + " encoder not found";
        return false;
    }
    const bool isPcm = (codecId == AV_CODEC_ID_PCM_S16LE);
    tc.aFrameSize   = isPcm ? kPcmFrameSize : kAudioFrameSize;
    tc.targetSampleFmt = pickAudioSampleFormat(codecId, AV_SAMPLE_FMT_FLTP);

    tc.aEnc = avcodec_alloc_context3(codec);
    tc.aEnc->sample_fmt  = tc.targetSampleFmt;
    tc.aEnc->sample_rate = tc.targetSampleRate;
    tc.aEnc->bit_rate    = isPcm ? kPcmBitRate : kAacBitRate;
    tc.aEnc->time_base   = AVRational{1, tc.targetSampleRate};
#if LIBAVUTIL_VERSION_MAJOR >= 57
    av_channel_layout_default(&tc.aEnc->ch_layout, tc.targetChannels);
#else
    tc.aEnc->channels       = tc.targetChannels;
    tc.aEnc->channel_layout = av_get_default_channel_layout(tc.targetChannels);
#endif
    if (tc.out->oformat->flags & AVFMT_GLOBALHEADER)
        tc.aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    const int openRet = avcodec_open2(tc.aEnc, codec, nullptr);
    if (openRet < 0) {
        err = std::string("Failed to open ") + avcodec_get_name(codecId) + " encoder";
        avcodec_free_context(&tc.aEnc);
        return false;
    }

    AVStream* st = avformat_new_stream(tc.out, nullptr);
    if (!st) {
        err = "avformat_new_stream failed";
        avcodec_free_context(&tc.aEnc);
        return false;
    }
    avcodec_parameters_from_context(st->codecpar, tc.aEnc);
    st->time_base = tc.aEnc->time_base;
    tc.aStreamIdx = st->index;
    // PCM 交给 mov/mp4 复用器时需要显式 lpcm 标签；matroska 会自动识别，无需设置
    if (isPcm && st->codecpar->codec_tag == 0) {
        st->codecpar->codec_tag = MKTAG('l', 'p', 'c', 'm');
    }
    tc.fifo = av_audio_fifo_alloc(tc.targetSampleFmt, tc.targetChannels, 1);
    LOG_INFO(std::string("VideoMerger: audio encoder opened: ") + codec->name +
             ", rate=" + std::to_string(tc.targetSampleRate) +
             ", channels=" + std::to_string(tc.targetChannels) +
             ", frame=" + std::to_string(tc.aFrameSize));
    return tc.fifo != nullptr;
}

/// 从 FIFO 取出整帧送音频编码；drainAll=true 时把不足一帧的尾部也编码
bool drainAudioFifo(TranscodeCtx& tc, AVPacket* pkt, bool drainAll) {
    int frameSize = tc.aEnc->frame_size > 0 ? tc.aEnc->frame_size : tc.aFrameSize;
    while (av_audio_fifo_size(tc.fifo) >= frameSize ||
           (drainAll && av_audio_fifo_size(tc.fifo) > 0)) {
        int n = std::min(frameSize, av_audio_fifo_size(tc.fifo));
        AVFrame* f = av_frame_alloc();
        f->nb_samples = n;
        f->format = tc.targetSampleFmt;
        f->sample_rate = tc.targetSampleRate;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&f->ch_layout, tc.targetChannels);
#else
        f->channels = tc.targetChannels;
        f->channel_layout = av_get_default_channel_layout(tc.targetChannels);
#endif
        av_frame_get_buffer(f, 0);
        av_audio_fifo_read(tc.fifo, (void**)f->data, n);
        f->pts = tc.aNextPts;
        tc.aNextPts += n;
        const int ret = encodeWriteFrame(tc.out, tc.aEnc, tc.aStreamIdx, f, pkt);
        av_frame_free(&f);
        if (ret < 0) return false;
        if (!drainAll && av_audio_fifo_size(tc.fifo) < frameSize) break;
    }
    return true;
}

} // anonymous namespace

// ─────────────────────────────────────────────
// 转码路径：逐文件解码 → 缩放/重采样 → 编码
// ─────────────────────────────────────────────

namespace {

// 视频包始终由最终写出线程独占；音频沿用跨片段 FIFO 和单个编码器。
class PreparedVideo {
public:
    ~PreparedVideo() {
        av_packet_free(&packet_);
        avformat_close_input(&input_);
    }

    bool open(const std::string& path, AVFormatContext* output, int streamIndex,
              double baseSec, int64_t& lastDts, std::string& err, std::atomic<bool>& cancel) {
        output_ = output;
        streamIndex_ = streamIndex;
        baseSec_ = baseSec;
        lastDts_ = &lastDts;
        if (openMergeInput(&input_, path, cancel) < 0 ||
            avformat_find_stream_info(input_, nullptr) < 0) {
            err = "Failed to open prepared video: " + path;
            return false;
        }
        videoIndex_ = av_find_best_stream(input_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (videoIndex_ < 0 || !(packet_ = av_packet_alloc())) {
            err = "Prepared segment has no video or packet allocation failed";
            return false;
        }
        return true;
    }

    bool copyUntil(double relativeSec, const std::atomic<bool>& cancelled, std::string& err) {
        const AVRational sourceTb = input_->streams[videoIndex_]->time_base;
        const AVRational outputTb = output_->streams[streamIndex_]->time_base;
        while (!eof_) {
            if (cancelled.load()) { err = "Cancelled"; return false; }
            if (!pending_) {
                const int ret = av_read_frame(input_, packet_);
                if (ret == AVERROR_EOF) {
                    if (!wroteVideo_) { err = "Prepared video contains no frames"; return false; }
                    eof_ = true;
                    break;
                }
                if (ret < 0) { err = "Failed to read prepared video"; return false; }
                if (packet_->stream_index != videoIndex_) { av_packet_unref(packet_); continue; }
                pending_ = true;
            }
            const int64_t dts = packet_->dts != AV_NOPTS_VALUE ? packet_->dts : packet_->pts;
            if (dts == AV_NOPTS_VALUE || packet_->pts == AV_NOPTS_VALUE) {
                err = "Prepared video has no timestamps";
                return false;
            }
            if (dts * av_q2d(sourceTb) > relativeSec) break;
            if (!wroteVideo_ && !(packet_->flags & AV_PKT_FLAG_KEY)) {
                err = "Prepared segment does not start at a keyframe";
                return false;
            }
            av_packet_rescale_ts(packet_, sourceTb, outputTb);
            const int64_t offset = secToTs(baseSec_, outputTb);
            packet_->pts += offset;
            packet_->dts = av_rescale_q(dts, sourceTb, outputTb) + offset;
            if (*lastDts_ != AV_NOPTS_VALUE && packet_->dts <= *lastDts_) {
                err = "Prepared video DTS overlaps at a segment boundary";
                return false;
            }
            *lastDts_ = packet_->dts;
            packet_->stream_index = streamIndex_;
            packet_->pos = -1;
            const int ret = av_interleaved_write_frame(output_, packet_);
            av_packet_unref(packet_);
            pending_ = false;
            if (ret < 0) { err = "Failed to write prepared video"; return false; }
            wroteVideo_ = true;
        }
        return true;
    }

private:
    AVFormatContext* input_ = nullptr;
    AVFormatContext* output_ = nullptr;
    AVPacket* packet_ = nullptr;
    int videoIndex_ = -1;
    int streamIndex_ = -1;
    int64_t* lastDts_ = nullptr;
    double baseSec_ = 0.0;
    bool pending_ = false;
    bool eof_ = false;
    bool wroteVideo_ = false;
};

/// 转码单个片段：seek 到入点 → 丢弃入点前帧 → 解码/缩放/重采样/编码 → 出点截断
/// @param timelineBaseSec 本片段在合并时间轴上的起始秒数（前序片段累计裁剪时长）
/// @param outConsumedSec  输出参数：本片段实际消耗时长（供调用方推进 timelineBaseSec）
bool transcodeClip(const ClipInfo& info, TranscodeCtx& tc, int targetW, int targetH,
                   const MergeOptions& options,
                   std::atomic<bool>& cancelFlag, std::atomic<double>& processed,
                   double timelineBaseSec, double& outConsumedSec, std::string& err) {
    AVFormatContext* in = nullptr;
    AVCodecContext* vDec = nullptr;
    bool videoDecoderProducedFrame = false;
    AVCodecContext* aDec = nullptr;
    SwrContext* swr = nullptr;
    auto closeSource = onExit([&]() {
        swr_free(&swr);
        avcodec_free_context(&aDec);
        avcodec_free_context(&vDec);
        avformat_close_input(&in);
    });
    if (openMergeInput(&in, info.clip.path, cancelFlag) < 0) {
        err = "Failed to open input: " + info.clip.path; return false;
    }
    if (avformat_find_stream_info(in, nullptr) < 0) {
        err = "Failed to inspect input: " + info.clip.path;
        avformat_close_input(&in);
        return false;
    }

    // —— 视频解码器 ——
    if (!tc.preparedVideo) {
        AVStream* st = in->streams[info.vIdx];
        std::string decErr;
        if (tc.useHardware) {
            vDec = openHardwareDecoder(st, tc, decErr);
            if (!vDec) {
                LOG_WARN(std::string("VideoMerger: hardware decoder failed (") + decErr + "), falling back to software");
                tc.useHardware = false;
            }
        }
        if (!vDec) {
            // 软件解码器回退
            const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
            vDec = avcodec_alloc_context3(dec);
            if (vDec) vDec->thread_count = tc.codecThreadLimit;
            if (!dec || !vDec || avcodec_parameters_to_context(vDec, st->codecpar) < 0 ||
                avcodec_open2(vDec, dec, nullptr) < 0) {
                err = "Failed to open video decoder"; avcodec_free_context(&vDec); avformat_close_input(&in); return false;
            }
        }

        // 填充解码器���息（仅首个片段，供 UI 显示）
        {
            std::string decoderName = vDec->codec ? vDec->codec->name : "";
            // 获取当前编码器信息
            auto currentInfo = tc.hardware;
            tc.updateHardware(false, decoderName,
                                        currentInfo.isHardwareEncoding, currentInfo.encoderName,
                                        false, currentInfo.hwDeviceType);
        }
    }

    // —— 音频解码器 + 重采样器（仅在保留音轨时）——
    if (tc.keepAudio && info.aIdx >= 0) {
        AVStream* st = in->streams[info.aIdx];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        aDec = avcodec_alloc_context3(dec);
        if (dec && aDec && avcodec_parameters_to_context(aDec, st->codecpar) >= 0 &&
            avcodec_open2(aDec, dec, nullptr) == 0) {
#if LIBAVUTIL_VERSION_MAJOR >= 57
            AVChannelLayout outLayout;
            av_channel_layout_default(&outLayout, tc.targetChannels);
            swr_alloc_set_opts2(&swr, &outLayout, tc.targetSampleFmt, tc.targetSampleRate,
                                &aDec->ch_layout, aDec->sample_fmt, aDec->sample_rate, 0, nullptr);
#else
            swr = swr_alloc_set_opts(nullptr,
                    av_get_default_channel_layout(tc.targetChannels), tc.targetSampleFmt, tc.targetSampleRate,
                    av_get_default_channel_layout(aDec->channels), aDec->sample_fmt, aDec->sample_rate, 0, nullptr);
#endif
            if (swr && swr_init(swr) < 0) swr_free(&swr);
        }
    }
    if (tc.keepAudio && !swr) {
        err = "Failed to initialize source audio decoder or resampler";
        if (aDec) avcodec_free_context(&aDec);
        if (vDec) avcodec_free_context(&vDec);
        avformat_close_input(&in);
        return false;
    }

    // —— seek 到入点（startSec>0 时）——
    // 用 AVSEEK_FLAG_BACKWARD 跳到入点前最近关键帧，随后解码并丢弃入点前的帧，
    // 保证裁剪边界尽量贴合用户选取的画面。
    const double startSec = info.startSec;
    const double endSec   = info.endSec;       // <=0 表示无出点限制（取到末尾）
    const bool   hasEnd   = endSec > 0.0;

    AVRational vInTb = in->streams[info.vIdx]->time_base;  // 输入视频流时间基
    AVRational aInTb = (info.aIdx >= 0) ? in->streams[info.aIdx]->time_base : AVRational{1, 1};
    // 0 基准归一化：部分 MP4/MOV 的流 start_time 非 0（含 edit list 偏移）。
    // 关键：视频与音频用「同一基准」（视频流 start_time）归零，而非各自归零——
    // 否则会抹掉源文件中音频相对视频的原始 A/V 偏移，导致片段轻微不同步。
    double baseOffset = (in->streams[info.vIdx]->start_time != AV_NOPTS_VALUE)
        ? in->streams[info.vIdx]->start_time * av_q2d(vInTb) : 0.0;

    if (startSec > 0.0) {
        // seek 目标按文件绝对时间轴（含基准偏移）计算
        int64_t seekTarget = (int64_t)((startSec + baseOffset) * AV_TIME_BASE);
        avformat_seek_file(in, -1, INT64_MIN, seekTarget, seekTarget, AVSEEK_FLAG_BACKWARD);
        if (vDec) avcodec_flush_buffers(vDec);
        if (aDec) avcodec_flush_buffers(aDec);
    }

    SwsContext* sws = nullptr;
    AVFrame* dstV = nullptr;       // 缩放后的目标视频帧（YUV420P, targetWxH）
    AVFrame* frame = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();
    double maxRelSec = 0.0;            // 本片段已写出视频的最大相对时间（推进 timelineBase）
    double lastSrcSec = startSec;      // 缺时间戳时用于递推
    double frameDurSec = (info.frameRate.num > 0)
        ? av_q2d(av_inv_q(info.frameRate)) : 1.0 / 25.0;  // 缺时间戳时的回退步长

    auto cleanup = onExit([&]() {
        if (sws) sws_freeContext(sws);
        if (dstV) av_frame_free(&dstV);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (swr) swr_free(&swr);
        if (aDec) avcodec_free_context(&aDec);
        if (vDec) avcodec_free_context(&vDec);
        if (in) avformat_close_input(&in);
    });

    bool videoEnd = tc.preparedVideo != nullptr;   // 已转码的视频在最终线程直接复用
    bool audioEnd = !(swr);   // 无音频时直接视为音频已完成
    bool copyFailed = false;

    // 音频对齐状态：每个片段首个保留的音频帧需对齐到「时间轴目标采样位置」，
    // 以真正保留源文件的 A/V 偏移（正偏移补静音、负偏移 sample-level 丢弃），
    // 同时把全局 FIFO 漂移钉回视频时间轴，避免跨片段累积失步。
    bool    audioAligned = false;   // 本片段首帧是否已完成对齐
    int64_t pendingDrop  = 0;       // 待丢弃的前导采样数（负偏移裁剪，可能跨帧）
    double  lastAudioSrcSec = startSec;  // 音频帧缺时间戳时的递推兜底（按采样数估算时间）

    // 把一帧重采样后的 FLTP 数据按对齐规则写入 FIFO（aSrcSec 为该帧 0 基准源时间）
    auto writeAlignedAudio = [&](uint8_t** buf, int got, double aSrcSec) {
        int offset = 0;
        if (!audioAligned) {
            // 该帧首样本相对片段入点的偏移（秒）；正=音频比视频晚，负=早
            double onsetSec = aSrcSec - startSec;
            // 目标输出采样位置（绝对，基于编码器采样率）= 时间轴基准 + onset
            int64_t desiredPos = (int64_t)((timelineBaseSec + onsetSec) * tc.targetSampleRate + 0.5);
            int64_t curPos = tc.aNextPts + av_audio_fifo_size(tc.fifo);
            int64_t diff = desiredPos - curPos;
            if (diff > 0) {
                // 音频应更晚：补静音对齐（分块写，避免一次分配过大）
                int64_t remain = diff;
                while (remain > 0) {
                    int chunk = (int)std::min<int64_t>(remain, 4096);
                    uint8_t** sil = nullptr;
                    av_samples_alloc_array_and_samples(&sil, nullptr, tc.targetChannels,
                                                       chunk, tc.targetSampleFmt, 0);
                    av_samples_set_silence(sil, 0, chunk, tc.targetChannels, tc.targetSampleFmt);
                    av_audio_fifo_write(tc.fifo, (void**)sil, chunk);
                    if (sil) { av_freep(&sil[0]); av_freep(&sil); }
                    remain -= chunk;
                }
            } else if (diff < 0) {
                pendingDrop = -diff;  // 音频偏早：丢弃前导采样（可能跨多帧）
            }
            audioAligned = true;
        }
        // 应用待丢弃的前导采样（sample-level trim）
        if (pendingDrop > 0) {
            int drop = (int)std::min<int64_t>(pendingDrop, got);
            offset += drop;
            pendingDrop -= drop;
            got -= drop;
            if (got <= 0) return;  // 整帧被丢
        }
        // AAC 等平面格式按声道偏移；PCM 等交错格式仅偏移一个平面。
        const bool planar = av_sample_fmt_is_planar(tc.targetSampleFmt);
        const int planes = planar ? tc.targetChannels : 1;
        const int stride = av_get_bytes_per_sample(tc.targetSampleFmt) *
                           (planar ? 1 : tc.targetChannels);
        std::vector<uint8_t*> chans(planes);
        for (int ch = 0; ch < planes; ++ch)
            chans[ch] = buf[ch] + (size_t)offset * stride;
        av_audio_fifo_write(tc.fifo, (void**)chans.data(), got);
    };

    // 处理一帧已解码音频：裁剪过滤 → 重采样 → 对齐写入 FIFO → drain。返回是否到出点
    auto handleAudioFrame = [&](AVFrame* af) -> bool {
        int64_t ats = (af->best_effort_timestamp != AV_NOPTS_VALUE)
                      ? af->best_effort_timestamp : af->pts;
        double aFrameDur = (aDec->sample_rate > 0)
            ? (double)af->nb_samples / aDec->sample_rate : 0.0;
        // 缺时间戳时用递推兜底（上一帧时间 + 帧时长），保证 OUT 裁剪仍能触发，
        // 否则无时间戳的音频流会一直读到 EOF，audioEnd 永不触发
        double aSrcSec = (ats != AV_NOPTS_VALUE) ? ats * av_q2d(aInTb) - baseOffset
                                                 : lastAudioSrcSec;
        lastAudioSrcSec = aSrcSec + aFrameDur;  // 推进兜底基准（下一帧用）
        if (tc.preparedVideo && !tc.preparedVideo->copyUntil(
                std::max(0.0, aSrcSec - startSec), cancelFlag, err)) {
            copyFailed = true;
            return true;
        }
        if (aSrcSec + aFrameDur <= startSec) return false;          // 整帧在入点前
        if (hasEnd && aSrcSec >= endSec)     return true;           // 整帧在出点后
        int outSamples = (int)av_rescale_rnd(
            swr_get_delay(swr, aDec->sample_rate) + af->nb_samples,
            tc.targetSampleRate, aDec->sample_rate, AV_ROUND_UP);
        uint8_t** buf = nullptr;
        av_samples_alloc_array_and_samples(&buf, nullptr, tc.targetChannels,
                                           outSamples, tc.targetSampleFmt, 0);
        int got = swr_convert(swr, buf, outSamples,
                              (const uint8_t**)af->data, af->nb_samples);

        // 尾部 sample-level 裁剪：若本帧跨过 endSec，只保留 endSec 之前的有效采样，
        // 避免 A 片段尾部音频越界覆盖到 B 片段开头
        bool reachedOut = false;
        if (got > 0 && hasEnd && aSrcSec < endSec) {
            int64_t keep = (int64_t)((endSec - aSrcSec) * tc.targetSampleRate + 0.5);
            if (keep < got) { got = (int)std::max<int64_t>(0, keep); reachedOut = true; }
        }

        if (got > 0) writeAlignedAudio(buf, got, aSrcSec);
        if (buf) { av_freep(&buf[0]); av_freep(&buf); }
        if (!drainAudioFifo(tc, pkt, false)) {
            err = "Failed to encode or write merged audio";
            copyFailed = true;
            return true;
        }
        return reachedOut;
    };

    // 读包直到视频与音频都到出点（仅视频到点不停止音频，避免片段尾部音频被提前截断）
    int readRet = 0;
    while (!copyFailed && !(videoEnd && audioEnd) && (readRet = av_read_frame(in, pkt)) >= 0) {
        if (cancelFlag.load()) { cleanup(); err = "Cancelled"; return false; }

        // ── 视频包 ──
        if (pkt->stream_index == info.vIdx && !videoEnd) {
            int sendResult = avcodec_send_packet(vDec, pkt);
            if (sendResult < 0 && vDec->hw_device_ctx && !videoDecoderProducedFrame) {
                // Some devices reject a codec/profile only on the first
                // packet. Reopen the software decoder and retry that packet.
                const AVCodec* software = avcodec_find_decoder(in->streams[info.vIdx]->codecpar->codec_id);
                AVCodecContext* fallback = software ? avcodec_alloc_context3(software) : nullptr;
                if (!fallback) { err = "Cannot allocate fallback decoder"; cleanup(); return false; }
                fallback->thread_count = tc.codecThreadLimit;
                int ret = avcodec_parameters_to_context(fallback, in->streams[info.vIdx]->codecpar);
                if (ret >= 0) ret = avcodec_open2(fallback, software, nullptr);
                if (ret < 0) {
                    avcodec_free_context(&fallback); err = "Cannot open fallback decoder"; cleanup(); return false;
                }
                avcodec_free_context(&vDec);
                vDec = fallback;
                const auto hardware = tc.hardware;
                tc.updateHardware(false, software->name, hardware.isHardwareEncoding,
                    hardware.encoderName, false, hardware.hwDeviceType);
                LOG_WARN(std::string("VideoMerger: hardware decoder rejected input; using ") + software->name);
                sendResult = avcodec_send_packet(vDec, pkt);
            }
            if (sendResult < 0) { err = "Video decoder rejected a packet"; cleanup(); return false; }
            if (sendResult >= 0) {
                while (avcodec_receive_frame(vDec, frame) >= 0) {
                    videoDecoderProducedFrame = true;
                    // 帧源时间（0 基准秒）：绝对 PTS 减去统一基准偏移；缺时间戳按帧时长递推
                    int64_t ts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                                 ? frame->best_effort_timestamp : frame->pts;
                    double srcSec = (ts != AV_NOPTS_VALUE)
                                    ? ts * av_q2d(vInTb) - baseOffset : lastSrcSec + frameDurSec;
                    lastSrcSec = srcSec;

                    if (srcSec < startSec - 1e-6) { av_frame_unref(frame); continue; }       // 入点前丢弃
                    if (hasEnd && srcSec >= endSec) { videoEnd = true; av_frame_unref(frame); break; }  // 出点截断

                    // 处理帧（硬件/软件分支，缩放/KeepOriginal）
                    std::string procErr;
                    AVFrame* encFrame = processVideoFrame(tc, frame, targetW, targetH, sws, dstV,
                                                           options, pkt, procErr);
                    if (!encFrame) {
                        err = "Failed to process video frame: " + procErr;
                        cleanup(); return false;
                    }

                    // 输出 PTS = 片段内相对时间(srcSec-startSec) + 时间轴偏移，换算到 1/90000。
                    // 多片段拼接时输出时间轴连续，且每段从相对 0 开始；不同帧率也与真实时间对齐。
                    double relSec = srcSec - startSec;
                    if (relSec < 0.0) relSec = 0.0;
                    if (relSec > maxRelSec) maxRelSec = relSec;
                    int64_t pts = (int64_t)((timelineBaseSec + relSec) * 90000.0 + 0.5);
                    if (pts <= tc.vLastPts) pts = tc.vLastPts + 1;  // 保证严格递增
                    tc.vLastPts = pts;

                    // 设置 PTS（注意：processVideoFrame 可能返回缓存帧 dstV 或新分配的帧）
                    bool isNewFrame = (encFrame != dstV && encFrame != frame);
                    if (isNewFrame) {
                        encFrame->pts = pts;
                        const int ret = encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, encFrame, pkt);
                        av_frame_free(&encFrame);  // 释放新分配的帧
                        if (ret < 0) { err = "Failed to encode video"; cleanup(); return false; }
                    } else {
                        encFrame->pts = pts;
                        if (encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, encFrame, pkt) < 0) {
                            err = "Failed to encode video"; cleanup(); return false;
                        }
                    }

                    processed.store(timelineBaseSec + relSec);
                    av_frame_unref(frame);
                }
            }
        }
        // ── 音频包 ──
        else if (swr && pkt->stream_index == info.aIdx && !audioEnd) {
            if (avcodec_send_packet(aDec, pkt) >= 0) {
                while (avcodec_receive_frame(aDec, frame) >= 0) {
                    if (handleAudioFrame(frame)) { audioEnd = true; av_frame_unref(frame); break; }
                    av_frame_unref(frame);
                }
            }
        }
        av_packet_unref(pkt);
    }
    if (readRet < 0 && readRet != AVERROR_EOF) {
        err = "Failed to read source clip"; cleanup(); return false;
    }

    // flush 视频解码器残留帧（仅当视频未到出点；音频尾部留待全部片段处理完再 flush 保证 PTS 连续）
    if (!videoEnd) {
        avcodec_send_packet(vDec, nullptr);
        while (avcodec_receive_frame(vDec, frame) >= 0) {
            int64_t ts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                         ? frame->best_effort_timestamp : frame->pts;
            double srcSec = (ts != AV_NOPTS_VALUE)
                            ? ts * av_q2d(vInTb) - baseOffset : lastSrcSec + frameDurSec;
            lastSrcSec = srcSec;
            if (srcSec < startSec - 1e-6) { av_frame_unref(frame); continue; }
            if (hasEnd && srcSec >= endSec) { av_frame_unref(frame); break; }

            std::string procErr;
            AVFrame* encFrame = processVideoFrame(tc, frame, targetW, targetH, sws, dstV,
                                                   options, pkt, procErr);
            if (!encFrame) {
                err = "Failed to process video tail: " + procErr;
                cleanup(); return false;
            }

            double relSec = srcSec - startSec;
            if (relSec < 0.0) relSec = 0.0;
            if (relSec > maxRelSec) maxRelSec = relSec;
            int64_t pts = (int64_t)((timelineBaseSec + relSec) * 90000.0 + 0.5);
            if (pts <= tc.vLastPts) pts = tc.vLastPts + 1;
            tc.vLastPts = pts;

            bool isNewFrame = (encFrame != dstV && encFrame != frame);
            if (isNewFrame) {
                encFrame->pts = pts;
                const int ret = encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, encFrame, pkt);
                av_frame_free(&encFrame);
                if (ret < 0) { err = "Failed to encode video tail"; cleanup(); return false; }
            } else {
                encFrame->pts = pts;
                if (encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, encFrame, pkt) < 0) {
                    err = "Failed to encode video tail"; cleanup(); return false;
                }
            }

            av_frame_unref(frame);
        }
    }

    // flush 音频解码器残留帧：部分解码器内部缓存帧，不送 nullptr 会丢片段尾音。
    // 复用 handleAudioFrame 做同样的裁剪/对齐/写入；尾部 FIFO/编码器在所有片段后统一 drain。
    if (swr && aDec && !copyFailed && !audioEnd) {
        avcodec_send_packet(aDec, nullptr);
        while (avcodec_receive_frame(aDec, frame) >= 0) {
            if (handleAudioFrame(frame)) { av_frame_unref(frame); break; }
            av_frame_unref(frame);
        }
    }
    if (tc.preparedVideo && !copyFailed) {
        copyFailed = !tc.preparedVideo->copyUntil(
            std::numeric_limits<double>::infinity(), cancelFlag, err);
    }
    cleanup();
    if (copyFailed) return false;
    // 本片段消耗时长：优先用裁剪后实际写出的最大相对时间（+一帧），否则回退校验时长
    double consumed = tc.preparedVideo ? tc.preparedDuration
        : maxRelSec > 0.0 ? (maxRelSec + frameDurSec)
                                      : (info.clipDuration > 0 ? info.clipDuration : 0.0);
    outConsumedSec = consumed;
    processed.store(timelineBaseSec + consumed);
    return true;
}

/// 统一转码主流程：建立输出与编码器，逐文件转码，最后 flush
/// @param pcmOutput 输出音轨为 PCM：mp4 复用器不接受 lpcm，改用同族的 mov 复用器
bool runTranscode(VideoMerger& merger, const std::vector<ClipInfo>& infos, const std::string& outputPath,
                  bool keepAudio, bool pcmOutput, const MergeOptions& options,
                  std::atomic<bool>& cancelFlag, std::atomic<double>& processed,
                  std::string& err, const ClipInfo* outputPolicy = nullptr,
                  double* consumedDuration = nullptr, int codecThreadLimit = 0,
                  VideoMerger::HWAccelInfo* hardwareResult = nullptr,
                  std::function<void(const VideoMerger::HWAccelInfo&)> hardwareChanged = {}) {
    const ClipInfo& policy = outputPolicy ? *outputPolicy : infos.front();
    TranscodeCtx tc{merger};
    tc.publishHardware = hardwareResult == nullptr;
    tc.hardwareChanged = std::move(hardwareChanged);
    tc.codecThreadLimit = codecThreadLimit;
    tc.keepAudio = keepAudio;
    if (keepAudio) {
        tc.targetSampleRate = infos.front().sampleRate > 0 ? infos.front().sampleRate : 44100;
        tc.targetChannels   = infos.front().channels   > 0 ? infos.front().channels   : 2;
    }

    // 决定目标分辨率
    int targetW, targetH;
    if (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal) {
        // KeepOriginal：取首个 clip 分辨率作为初始编码器配置（后续会动态切换）
        targetW = infos.front().width;
        targetH = infos.front().height;
    } else {
        // Unified：使用配置的目标分辨率
        if (options.useFirstClipResolution) {
            targetW = infos.front().width;
            targetH = infos.front().height;
        } else {
            targetW = options.customWidth;
            targetH = options.customHeight;
        }
    }
    AVRational frameRate = policy.frameRate;
    if (frameRate.num <= 0 || frameRate.den <= 0) frameRate = AVRational{25, 1};
    tc.targetFrameRate = frameRate;

    // KeepOriginal 转码时从每个源片段动态更新；Unified 则在整个输出中固定为
    // 首片段探测值或用户指定值。探测失败统一回退 250 帧，不再生成 12 帧短 GOP。
    if (options.resolutionMode == MergeOptions::ResolutionMode::Unified &&
        !options.useFirstClipResolution) {
        tc.targetGopSize = normalizeGopSize(options.customGopSize);
    } else {
        tc.targetGopSize = normalizeGopSize(policy.gopSize);
    }
    LOG_INFO("VideoMerger: output video policy: resolution=" +
             std::to_string(targetW) + "x" + std::to_string(targetH) +
             ", fps=source timestamps" +
             ", gop=" + std::to_string(tc.targetGopSize) +
             (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal
                  ? " (per source clip)" : " (unified)"));

    // 目标视频编码格式：KeepSource 表示「不干预」，走到这里只可能是源格式不一致，
    // 此时按首个 clip 的格式对齐（HEVC 源合并 HEVC，H.264 源合并 H.264）。
    AVCodecID vCodecId = requestedVideoCodec(options.videoCodec);
    if (vCodecId == AV_CODEC_ID_NONE) {
        vCodecId = (policy.vCodec == AV_CODEC_ID_HEVC) ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    }

    // 目标音频编码格式：KeepSource 且各源不一致时按首个 clip 的格式对齐。
    // 探测必须连「能不能接受源采样格式」一起看：源是 8kHz 单声道 mulaw 时，编码器
    // 虽存在却只接受 s16，直接沿用会在 avcodec_open2 才失败（早期版本就是这样）。
    AVCodecID aCodecId = requestedAudioCodec(options.audioCodec);
    if (keepAudio && aCodecId == AV_CODEC_ID_NONE) {
        // KeepSource 且走到转码，说明各源格式不一致：按首个 clip 的格式对齐。
        // 采样率/声道数的差异可以靠重采样抹平，采样格式不能——编码器存在但不吃源
        // 采样格式时（如 8kHz 单声道 mulaw 源）必须在编码器打开前回退 AAC。
        const AVCodecID sourceCodec = infos.front().aCodec;
        const AVSampleFormat sourceFmt = static_cast<AVSampleFormat>(infos.front().aSampleFmt);
        if (audioEncoderAcceptsFormat(sourceCodec, sourceFmt)) {
            aCodecId = sourceCodec;
        } else {
            LOG_INFO(std::string("VideoMerger: cannot re-encode source audio (") +
                     avcodec_get_name(sourceCodec) + " / " + av_get_sample_fmt_name(sourceFmt) +
                     "), falling back to AAC");
            aCodecId = AV_CODEC_ID_AAC;
        }
    }
    tc.aCodecId = aCodecId;
    tc.vCodecId = vCodecId;

    LOG_INFO(std::string("VideoMerger: output codecs: video=") + avcodec_get_name(vCodecId) +
             (options.videoCodec == MergeOptions::VideoCodec::KeepSource ? " (from clip 1)" : " (requested)") +
             ", audio=" + avcodec_get_name(aCodecId) +
             (options.audioCodec == MergeOptions::AudioCodec::KeepSource ? " (from clip 1)" : " (requested)"));

    // 初始化硬件设备（如果启用）
    if (options.enableHardwareAccel) {
        std::string hwErr;
        tc.hwDevice = HWAccelDevice::create(HWAccelDevice::Type::Auto, &hwErr);
        if (tc.hwDevice && tc.hwDevice->isValid()) {
            tc.useHardware = true;
#if defined(_WIN32)
            tc.hwPixFmt = AV_PIX_FMT_D3D11;
#elif defined(__APPLE__)
            tc.hwPixFmt = AV_PIX_FMT_VIDEOTOOLBOX;
#endif
            LOG_INFO(std::string("VideoMerger: hardware acceleration enabled (") + tc.hwDevice->typeName() + ")");
        } else {
            LOG_WARN(std::string("VideoMerger: hardware device initialization failed (") + hwErr + "), using software");
            tc.useHardware = false;
        }
    }

    // 容器：PCM 音轨必须走 mov 复用器（mp4 拒绝 lpcm），其余交给扩展名自动判定
    if (avformat_alloc_output_context2(&tc.out, nullptr, pcmOutput ? "mov" : nullptr,
                                       outputPath.c_str()) < 0 || !tc.out) {
        err = "Failed to create output context"; return false;
    }

    auto cleanup = onExit([&]() {
        if (tc.fifo) av_audio_fifo_free(tc.fifo);
        if (tc.vEnc) avcodec_free_context(&tc.vEnc);
        if (tc.aEnc) avcodec_free_context(&tc.aEnc);
#if defined(_WIN32)
        cleanupD3D11VideoProcessor(tc);
#elif defined(__APPLE__)
        cleanupVTPixelTransferSession(tc);
#endif
        for (auto& phase : tc.resPhases) {
            if (phase.framesCtx) av_buffer_unref(&phase.framesCtx);
        }
        if (tc.out) {
            if (!(tc.out->oformat->flags & AVFMT_NOFILE) && tc.out->pb) avio_closep(&tc.out->pb);
            avformat_free_context(tc.out);
            tc.out = nullptr;
        }
    });

    // 构建编码器（硬件或软件）
    bool encoderOk = false;
    if (tc.useHardware) {
        // KeepOriginal 模式阶段一需要 GLOBAL_HEADER
        bool globalHeader = (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal);
        encoderOk = setupHardwareVideoEncoder(tc, targetW, targetH, frameRate, globalHeader, vCodecId, err);
        if (!encoderOk) {
            LOG_WARN(std::string("VideoMerger: hardware encoder setup failed (") + err + "), falling back to software");
            tc.useHardware = false;
        }
    }
    if (!encoderOk) {
        encoderOk = setupVideoEncoder(tc, targetW, targetH, frameRate, vCodecId, err);
    }
    if (!encoderOk) { cleanup(); return false; }

    if (keepAudio && !setupAudioEncoder(tc, aCodecId, err)) { cleanup(); return false; }

    // 填充硬件加速信息（供 UI 显示）- 编码器部分
    std::string encoderName = tc.vEnc ? tc.vEnc->codec->name : "";
    std::string hwDeviceType = tc.useHardware && tc.hwDevice ? tc.hwDevice->typeName() : "";
#if defined(_WIN32)
    bool isZeroCopy = tc.useHardware && tc.d3d11VidDev;
#elif defined(__APPLE__)
    bool isZeroCopy = tc.useHardware && tc.vtTransferSession;
#else
    bool isZeroCopy = false;
#endif
    // 解码器信息会在 transcodeClip 中首次打开输入时填充
    tc.updateHardware(false, "", tc.useHardware, encoderName, isZeroCopy, hwDeviceType);

    // 初始化 GPU 缩放器（Unified 模式 + 硬件路径）
    if (tc.useHardware && options.resolutionMode == MergeOptions::ResolutionMode::Unified) {
#if defined(_WIN32)
        if (!initD3D11VideoProcessor(tc, infos.front().width, infos.front().height, targetW, targetH, err)) {
            LOG_WARN(std::string("VideoMerger: D3D11 VideoProcessor init failed (") + err + "), will use software scaling");
        }
#elif defined(__APPLE__)
        if (!initVTPixelTransferSession(tc, err)) {
            LOG_WARN(std::string("VideoMerger: VTPixelTransferSession init failed (") + err + "), will use software scaling");
        }
#endif
    }

    // 更新零拷贝状态（Unified 或 KeepOriginal 都可能零拷贝）
#if defined(_WIN32)
    // KeepOriginal 不需要缩放器：解码 surface 可直接送给编码器，同样属于零拷贝。
    // Unified 需要 VideoProcessor 有效，才能确认缩放过程没有回落到 CPU。
    bool isZeroCopyFinal = tc.useHardware &&
        (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal || tc.d3d11VidDev);
    const std::string interopState =
        std::string("d3d11VideoDevice=") + (tc.d3d11VidDev ? "valid" : "null");
#elif defined(__APPLE__)
    bool isZeroCopyFinal = tc.useHardware &&
        (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal || tc.vtTransferSession);
    const std::string interopState =
        std::string("vtTransferSession=") + (tc.vtTransferSession ? "valid" : "null");
#else
    bool isZeroCopyFinal = false;
    const std::string interopState = "interop=unsupported";
#endif
    LOG_INFO(std::string("VideoMerger: Zero-copy status - useHardware=") +
             (tc.useHardware ? "true" : "false") +
             ", " + interopState +
             ", isZeroCopy=" + (isZeroCopyFinal ? "true" : "false"));
    auto currentInfo = tc.hardware;
    tc.updateHardware(currentInfo.isHardwareDecoding, currentInfo.decoderName,
                             currentInfo.isHardwareEncoding, currentInfo.encoderName,
                             isZeroCopyFinal, currentInfo.hwDeviceType);

    if (!(tc.out->oformat->flags & AVFMT_NOFILE)) {
        if (openMergeOutput(&tc.out->pb, outputPath, cancelFlag) < 0) {
            err = "Failed to open output file"; cleanup(); return false;
        }
    }
    if (avformat_write_header(tc.out, nullptr) < 0) { err = "Failed to write header"; cleanup(); return false; }

    // 时间轴起点：逐片段累计「裁剪后」消耗时长
    double timelineBaseSec = 0.0;
    for (const auto& info : infos) {
        if (cancelFlag.load()) { cleanup(); return false; }

        if (options.resolutionMode == MergeOptions::ResolutionMode::KeepOriginal) {
            // KeepOriginal 的含义不仅是尺寸不缩放：转码不可避免时，也应在进入每个
            // 片段前恢复它自己的 GOP 和帧率提示。真实 FPS 仍由下方逐帧 PTS 保留。
            tc.targetGopSize = normalizeGopSize(info.gopSize);
            tc.targetFrameRate = (info.frameRate.num > 0 && info.frameRate.den > 0)
                ? info.frameRate : AVRational{25, 1};
        }
        double consumed = 0.0;
        if (!transcodeClip(info, tc, targetW, targetH, options, cancelFlag, processed, timelineBaseSec, consumed, err)) {
            cleanup(); return false;
        }
        // 按实际消耗时长推进时间轴；为零（异常）时回退校验裁剪时长
        timelineBaseSec += consumed > 0.0 ? consumed
                                          : (info.clipDuration > 0 ? info.clipDuration : 0.0);
    }

    // flush 音频 FIFO 尾部与编码器
    AVPacket* pkt = av_packet_alloc();
    const bool audioOk = !keepAudio || !tc.fifo || drainAudioFifo(tc, pkt, true);
    int flushRet = audioOk ? encodeWriteFrame(tc.out, tc.vEnc, tc.vStreamIdx, nullptr, pkt) : -1;
    if (keepAudio && flushRet >= 0)
        flushRet = encodeWriteFrame(tc.out, tc.aEnc, tc.aStreamIdx, nullptr, pkt);
    av_packet_free(&pkt);

    const int trailerRet = flushRet < 0 ? flushRet : av_write_trailer(tc.out);
    if (hardwareResult) *hardwareResult = tc.hardware;
    const int closeRet = closeMergeOutput(tc.out);
    if (trailerRet >= 0 && closeRet >= 0 && consumedDuration) *consumedDuration = timelineBaseSec;
    cleanup();
    if (trailerRet < 0 || closeRet < 0) err = "Failed to finalize transcoded video";
    return trailerRet >= 0 && closeRet >= 0;
}

struct PreparedSegment {
    std::string path;
    std::string error;
    std::atomic<double> processed{0.0};
    double duration = 0.0;
    bool ok = false;
    VideoMerger::HWAccelInfo hardware;
};

struct SegmentDirectory {
    std::filesystem::path path;
    std::string cleanup() {
        if (path.empty()) return {};
        try {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
            if (ec) return "Cannot remove merge staging directory: " + path.u8string() + ": " + ec.message();
            path.clear();
        } catch (...) {
            return "Cannot remove merge staging directory";
        }
        return {};
    }
    ~SegmentDirectory() {
        try {
            const auto warning = cleanup();
            if (!warning.empty()) LOG_WARN("VideoMerger: " + warning);
        } catch (...) {} // 析构不得打断 worker 的异常收尾
    }

    bool create(const std::string& output, std::string& err) {
        std::random_device random;
        const auto stamp = (static_cast<uint64_t>(random()) << 32) ^ random();
        for (int i = 0; i < 16; ++i) {
            auto candidate = std::filesystem::u8path(output).parent_path() /
                (".flux-merge-" + std::to_string(stamp) + "-" + std::to_string(i));
            std::error_code ec;
            if (std::filesystem::create_directory(candidate, ec)) {
                path = std::move(candidate);
                return true;
            }
            if (ec) { err = "Cannot create merge staging directory: " + ec.message(); return false; }
        }
        err = "Cannot allocate a unique merge staging directory";
        return false;
    }
};

// 不能把独立编码器的不同参数集强行拼成一条 MP4 视频流。
bool samePreparedEncoding(const AVCodecParameters* a, const AVCodecParameters* b) {
    return a->codec_id == b->codec_id && a->width == b->width && a->height == b->height &&
        a->format == b->format && a->profile == b->profile && a->level == b->level &&
        av_cmp_q(a->sample_aspect_ratio, b->sample_aspect_ratio) == 0 &&
        a->color_range == b->color_range && a->color_space == b->color_space &&
        a->color_primaries == b->color_primaries && a->color_trc == b->color_trc &&
        a->extradata_size == b->extradata_size &&
        (a->extradata_size == 0 || std::memcmp(a->extradata, b->extradata, a->extradata_size) == 0);
}

bool assemblePrepared(VideoMerger& merger, const std::vector<ClipInfo>& infos,
                      const std::vector<PreparedSegment>& segments, const std::string& outputPath,
                      bool keepAudio, bool pcmOutput, const MergeOptions& options,
                      std::atomic<bool>& cancelled, std::atomic<double>& processed,
                      double total, std::string& err) {
    TranscodeCtx tc{merger};
    tc.keepAudio = keepAudio;
    auto cleanup = onExit([&]() {
        if (tc.fifo) av_audio_fifo_free(tc.fifo);
        avcodec_free_context(&tc.aEnc);
        if (tc.out) {
            if (tc.out->pb) avio_closep(&tc.out->pb);
            avformat_free_context(tc.out);
            tc.out = nullptr;
        }
    });
    if (avformat_alloc_output_context2(&tc.out, nullptr, pcmOutput ? "mov" : nullptr,
                                       outputPath.c_str()) < 0 || !tc.out) {
        err = "Cannot create assembled output";
        return false;
    }
    AVStream* video = avformat_new_stream(tc.out, nullptr);
    if (!video) { err = "Cannot allocate assembled video stream"; cleanup(); return false; }
    tc.vStreamIdx = video->index;
    // 先校验所有片段，失败时尚未写最终文件。
    for (size_t i = 0; i < segments.size(); ++i) {
        if (cancelled.load()) { cleanup(); return false; }
        AVFormatContext* input = nullptr;
        auto closeInput = onExit([&]() { avformat_close_input(&input); });
        int ret = openMergeInput(&input, segments[i].path, cancelled);
        if (ret >= 0) ret = avformat_find_stream_info(input, nullptr);
        const int index = ret >= 0
            ? av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
        if (index < 0) {
            avformat_close_input(&input);
            err = "Cannot inspect prepared video"; cleanup(); return false;
        }
        const auto* params = input->streams[index]->codecpar;
        const bool compatible = i == 0 || samePreparedEncoding(video->codecpar, params);
        if (i == 0) {
            ret = avcodec_parameters_copy(video->codecpar, params);
            video->time_base = AVRational{1, 90000};
        }
        avformat_close_input(&input);
        if (!compatible || ret < 0) {
            err = "Independent video encoders produced incompatible stream parameters";
            cleanup(); return false;
        }
    }
    if (keepAudio) {
        tc.targetSampleRate = infos.front().sampleRate > 0 ? infos.front().sampleRate : 44100;
        tc.targetChannels = infos.front().channels > 0 ? infos.front().channels : 2;
        AVCodecID codec = requestedAudioCodec(options.audioCodec);
        if (codec == AV_CODEC_ID_NONE) {
            codec = audioEncoderAcceptsFormat(infos.front().aCodec,
                static_cast<AVSampleFormat>(infos.front().aSampleFmt))
                ? infos.front().aCodec : AV_CODEC_ID_AAC;
        }
        if (!setupAudioEncoder(tc, codec, err)) { cleanup(); return false; }
    }
    if (openMergeOutput(&tc.out->pb, outputPath, cancelled) < 0 ||
        avformat_write_header(tc.out, nullptr) < 0) {
        err = "Cannot write assembled output header"; cleanup(); return false;
    }
    double base = 0.0;
    int64_t lastDts = AV_NOPTS_VALUE;
    std::atomic<double> audioProgress{0.0};
    for (size_t i = 0; i < infos.size(); ++i) {
        PreparedVideo copy;
        if (!copy.open(segments[i].path, tc.out, tc.vStreamIdx, base, lastDts, err, cancelled)) {
            cleanup(); return false;
        }
        tc.preparedVideo = &copy;
        tc.preparedDuration = segments[i].duration;
        double consumed = 0.0;
        if (!transcodeClip(infos[i], tc, 0, 0, options, cancelled, audioProgress,
                           base, consumed, err)) {
            cleanup(); return false;
        }
        base += consumed;
        processed.store(total * (0.9 + 0.09 * (i + 1) / infos.size()));
    }
    tc.preparedVideo = nullptr;
    AVPacket* packet = av_packet_alloc();
    if (!packet) { err = "Cannot allocate audio packet"; cleanup(); return false; }
    const bool audioOk = !keepAudio || drainAudioFifo(tc, packet, true);
    int ret = !audioOk ? -1 : keepAudio
        ? encodeWriteFrame(tc.out, tc.aEnc, tc.aStreamIdx, nullptr, packet) : 0;
    av_packet_free(&packet);
    if (ret >= 0 && !cancelled.load()) ret = av_write_trailer(tc.out);
    const int closeRet = closeMergeOutput(tc.out);
    cleanup();
    if (ret < 0 || closeRet < 0) err = "Cannot finalize assembled output";
    return ret >= 0 && closeRet >= 0 && !cancelled.load();
}

bool runParallelTranscode(VideoMerger& merger, const std::vector<ClipInfo>& infos,
                          const std::string& outputPath, bool keepAudio, bool pcmOutput,
                          const MergeOptions& options, std::atomic<bool>& cancelled,
                          std::atomic<double>& processed, std::string& err) {
    SegmentDirectory staging;
    if (!staging.create(outputPath, err)) return false;
    MergeOptions unified = options;
    unified.useFirstClipResolution = false;
    if (options.useFirstClipResolution) {
        unified.customWidth = infos.front().width;
        unified.customHeight = infos.front().height;
        unified.customGopSize = normalizeGopSize(infos.front().gopSize);
    }
    std::vector<PreparedSegment> segments(infos.size());
    double total = 0.0;
    for (size_t i = 0; i < infos.size(); ++i) {
        segments[i].path = (staging.path / (std::to_string(i) + ".mp4")).u8string();
        total += infos[i].clipDuration;
    }
    const size_t workers = std::min<size_t>(2, infos.size());
    const int codecThreads = std::max(1u, std::min(8u, std::thread::hardware_concurrency() / 2));
    std::atomic<size_t> next{0}, finished{0};
    std::atomic<bool> stop{false};
    std::mutex wakeMutex;
    std::condition_variable wake;
    std::vector<std::thread> threads;
    std::mutex hardwareMutex;
    std::vector<VideoMerger::HWAccelInfo> liveHardware(infos.size());
    std::vector<bool> hardwareReady(infos.size(), false);
    auto reportHardware = [&](size_t index, const VideoMerger::HWAccelInfo& info) {
        std::lock_guard<std::mutex> lock(hardwareMutex);
        liveHardware[index] = info;
        hardwareReady[index] = true;
        VideoMerger::HWAccelInfo combined;
        bool first = true;
        for (size_t i = 0; i < liveHardware.size(); ++i) {
            if (!hardwareReady[i]) continue;
            const auto& nextInfo = liveHardware[i];
            if (first) { combined = nextInfo; first = false; continue; }
            if (combined.decoderName != nextInfo.decoderName ||
                combined.isHardwareDecoding != nextInfo.isHardwareDecoding) combined.decoderName = "Mixed";
            if (combined.encoderName != nextInfo.encoderName ||
                combined.isHardwareEncoding != nextInfo.isHardwareEncoding) combined.encoderName = "Mixed";
            if (combined.hwDeviceType != nextInfo.hwDeviceType) combined.hwDeviceType = "Mixed";
            combined.isHardwareDecoding &= nextInfo.isHardwareDecoding;
            combined.isHardwareEncoding &= nextInfo.isHardwareEncoding;
            combined.isZeroCopy &= nextInfo.isZeroCopy;
        }
        merger.updateHWAccelInfo(combined.isHardwareDecoding, combined.decoderName,
            combined.isHardwareEncoding, combined.encoderName, combined.isZeroCopy, combined.hwDeviceType);
    };
    auto joinWorkers = onExit([&]() {
        stop.store(true);
        for (auto& thread : threads) if (thread.joinable()) thread.join();
    });
    LOG_INFO("VideoMerger: unified parallel video transcode, workers=" + std::to_string(workers) +
             "; continuous original-source audio, staging=" + staging.path.u8string());
    try {
        for (size_t worker = 0; worker < workers; ++worker) {
            threads.emplace_back([&]() {
                while (!stop.load()) {
                    const size_t i = next.fetch_add(1);
                    if (i >= infos.size()) break;
                    auto& result = segments[i];
                    try {
                        result.ok = runTranscode(merger, {infos[i]}, result.path, false, false,
                            unified, stop, result.processed, result.error, &infos.front(),
                            &result.duration, codecThreads, &result.hardware,
                            [&, i](const VideoMerger::HWAccelInfo& info) { reportHardware(i, info); });
                    } catch (const std::exception& e) {
                        result.error = e.what();
                    } catch (...) {
                        result.error = "Unknown parallel transcode failure";
                    }
                    if (!result.ok) stop.store(true);
                    finished.fetch_add(1);
                    wake.notify_one();
                }
            });
        }
    } catch (const std::exception& e) {
        err = e.what();
        stop.store(true);
    }
    while (!stop.load() && finished.load() < infos.size()) {
        if (cancelled.load()) { stop.store(true); break; }
        double done = 0.0;
        for (size_t i = 0; i < infos.size(); ++i)
            done += std::clamp(segments[i].processed.load(), 0.0, infos[i].clipDuration);
        processed.store(done * 0.9);
        std::unique_lock<std::mutex> lock(wakeMutex);
        wake.wait_for(lock, std::chrono::milliseconds(40));
    }
    for (auto& thread : threads) thread.join();
    if (cancelled.load()) return false;
    for (const auto& segment : segments) {
        if (!segment.ok || segment.duration <= 0.0) {
            if (err.empty()) err = segment.error.empty() ? "Parallel segment did not complete" : segment.error;
            return false;
        }
    }
    auto hardware = segments.front().hardware;
    for (const auto& segment : segments) {
        if (segment.hardware.decoderName != hardware.decoderName ||
            segment.hardware.isHardwareDecoding != hardware.isHardwareDecoding) hardware.decoderName = "Mixed";
        if (segment.hardware.encoderName != hardware.encoderName ||
            segment.hardware.isHardwareEncoding != hardware.isHardwareEncoding) hardware.encoderName = "Mixed";
        if (segment.hardware.hwDeviceType != hardware.hwDeviceType) hardware.hwDeviceType = "Mixed";
        hardware.isHardwareDecoding &= segment.hardware.isHardwareDecoding;
        hardware.isHardwareEncoding &= segment.hardware.isHardwareEncoding;
        hardware.isZeroCopy &= segment.hardware.isZeroCopy;
    }
    merger.updateHWAccelInfo(hardware.isHardwareDecoding, hardware.decoderName,
        hardware.isHardwareEncoding, hardware.encoderName, hardware.isZeroCopy, hardware.hwDeviceType);
    processed.store(total * 0.9);
    return assemblePrepared(merger, infos, segments, outputPath, keepAudio, pcmOutput,
                             options, cancelled, processed, total, err);
}

} // anonymous namespace

// ─────────────────────────────────────────────
// 后台线程主函数
// ─────────────────────────────────────────────

void VideoMerger::mergeLoop(std::vector<MergeClip> clips, std::string outputPath, MergeOptions options) {
    SegmentDirectory staging;
    std::string temporaryPath;
    bool completedFile = false;
    try {
        avformat_network_init();
        std::vector<ClipInfo> infos;
        infos.reserve(clips.size());
        double total = 0.0;
        for (const auto& clip : clips) {
            if (cancelRequested_.load()) { state_.store(State::Cancelled); return; }
            ClipInfo info = probeClip(clip, cancelRequested_);
            if (cancelRequested_.load()) { state_.store(State::Cancelled); return; }
            if (!info.ok) {
                fail("Invalid clip (no video stream or bad range): " + clip.path);
                return;
            }
            total += info.clipDuration;
            infos.push_back(std::move(info));
        }
        const bool streamCopy = canStreamCopy(infos) && !optionsRequireTranscode(infos, options);
        const bool keepAudio = std::all_of(infos.begin(), infos.end(),
            [](const ClipInfo& info) { return info.aIdx >= 0; });
        const bool pcmOutput = !streamCopy && keepAudio &&
            options.audioCodec == MergeOptions::AudioCodec::PCM;

        auto final = std::filesystem::u8path(outputPath);
        final.replace_extension(streamCopy ? ".mkv" : ".mp4");
        {
            std::lock_guard<std::mutex> lock(mutex_);
            outputPath_ = final.u8string();
        }
        // 校正扩展名之后检查；最终 commit 还会原子拒绝竞态创建的目标。
        if (std::filesystem::exists(std::filesystem::symlink_status(final))) {
            fail("Output already exists: " + final.u8string());
            return;
        }
        for (const auto& clip : clips) {
            if (std::filesystem::weakly_canonical(final) ==
                std::filesystem::weakly_canonical(std::filesystem::u8path(clip.path))) {
                fail("Output conflicts with input: " + clip.path);
                return;
            }
        }
        // 不抛异常的版本：路径来自配置/UI，含非法字符（如 U+FFFD 经 ANSI 转换后的 '?'）
        // 时只应回报可读错误，不该让 filesystem_error 冒到用户面前。
        if (!final.parent_path().empty()) {
            std::error_code dirEc;
            std::filesystem::create_directories(final.parent_path(), dirEc);
            if (dirEc) {
                fail("Cannot create output directory: " + final.parent_path().u8string() +
                     " (" + std::to_string(dirEc.value()) + ": " + dirEc.message() + ")");
                return;
            }
        }
        std::string err;
        if (!staging.create(final.u8string(), err)) { fail(err); return; }
        temporaryPath = (staging.path / (std::string("output") + final.extension().u8string())).u8string();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            totalDuration_.store(total);
            pcmAudio_.store(pcmOutput);
            transcoded_.store(!streamCopy);
            audioDropped_.store(!streamCopy && !keepAudio);
            state_.store(State::Merging);
        }
        bool ok = false;
        if (streamCopy) {
            ok = runStreamCopy(infos, temporaryPath, cancelRequested_, processedDuration_, err);
        } else {
            const bool parallel = options.resolutionMode == MergeOptions::ResolutionMode::Unified &&
                                  options.maxParallelClips > 1 && infos.size() > 1;
            if (parallel) {
                ok = runParallelTranscode(*this, infos, temporaryPath, keepAudio, pcmOutput, options,
                                          cancelRequested_, processedDuration_, err);
                if (!ok && !cancelRequested_.load()) {
                    LOG_WARN("VideoMerger: parallel path unavailable (" + err + "); retrying serially");
                    err.clear();
                    processedDuration_.store(0.0);
                }
            }
            if (!ok && !cancelRequested_.load())
                ok = runTranscode(*this, infos, temporaryPath, keepAudio, pcmOutput, options,
                                  cancelRequested_, processedDuration_, err);
        }
        if (ok && !cancelRequested_.load()) {
            completedFile = true;
            syncMergeOutput(std::filesystem::u8path(temporaryPath));
        }
        // cancel 和 commit 在唯一决策点排序；Done 后 cancel 无权清理已提交文件。
        std::lock_guard<std::mutex> terminalLock(terminalMutex_);
        if (cancelRequested_.load()) {
            const auto warning = staging.cleanup();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!warning.empty()) error_ = warning;
                state_.store(State::Cancelled);
            }
        } else if (!ok) {
            const auto warning = staging.cleanup();
            fail((err.empty() ? "Merge failed" : err) + (warning.empty() ? "" : "; " + warning));
        } else {
            completedFile = true;
            srExport::commitOutput(std::filesystem::u8path(temporaryPath), final);
            completedFile = false;
            const auto warning = staging.cleanup();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!warning.empty()) error_ = "Saved, but " + warning;
                processedDuration_.store(total);
                state_.store(State::Done);
            }
        }
    } catch (const std::exception& e) {
        if (completedFile) {
            // 已封口的完整文件不能按半成品删除，明确报告可恢复位置。
            staging.path.clear();
            fail(std::string(e.what()) + "; completed video preserved at: " + temporaryPath);
        } else {
            const auto warning = staging.cleanup();
            fail(std::string("Merge failed: ") + e.what() + (warning.empty() ? "" : "; " + warning));
        }
    } catch (...) {
        std::string warning;
        if (completedFile) staging.path.clear();
        else warning = staging.cleanup();
        fail(completedFile ? "Merge failed; completed video preserved at: " + temporaryPath
                           : "Unknown merge failure" + (warning.empty() ? std::string{} : "; " + warning));
    }
}

} // namespace FluxPlayer
