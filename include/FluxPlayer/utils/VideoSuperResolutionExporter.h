#pragma once
#include <cstdint>
#include <atomic>
#include <functional>
#include <vector>
#include <memory>
#include <string>

namespace FluxPlayer {
/// 缩小后的显示帧。由工作线程填充，UI 只读，不持有解码器或编码器资源。
struct SuperResolutionImage {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};
using SRImage = std::shared_ptr<const SuperResolutionImage>;

/// 单个离线任务的不可变配置；路径由 UI 在开始时复制，不在 Worker 读取 Config。
struct SuperResolutionJob {
    std::string input, outputDirectory, model, runtime;
    int scale = 4;
    bool nativeOutput = false; ///< Use the model's detected native dimensions after model validation.
    int outputWidth = 0, outputHeight = 0;
    bool cpu = false;
    bool externalModel = false;    ///< 用户明确选择的外部 ONNX；内置模型始终固定散列校验。
    bool hardwareDecode = true;    ///< Snapshot of settings.hwaccel when the task starts.
    bool preserveSourceSar = false; // 保持源/原生尺寸模式；自定义画布使用 SAR=1。
    bool transcodeAudio = false;    ///< 默认无损复制音轨；仅用户明确选择时转换为 AAC。
    bool hardwareEncode = true;    ///< 独立于解码和推理设备，仅在创建输出前允许回退到 libx264。
    bool displayFrames = false;  ///< 仅 UI 需要低频预览，命令行不承担此开销。
};
/// 由互斥锁保护后复制给 UI，媒体时长与墙钟用时分别记录。
struct SuperResolutionStatus {
    std::string phase = "idle", stage, error, output, temporary, device, encoder, audio;
    std::string audioRepairs, audioPreflight, color, decoder;
    int modelScale = 0; ///< Detected from the validated model output; zero before model load.
    double audioCheckedSeconds = 0;
    uint64_t frames = 0, bytes = 0;
    double progress = 0, elapsed = 0, sourceSeconds = 0, duration = 0;
    bool running = false;
    bool hardwareDecode = false, hardwareEncode = false;
    SRImage preview;
};
/// 单 Worker 的离线导出器，持有独立 FFmpeg/ORT 上下文；不访问播放器。
class VideoSuperResolutionExporter {
public:
    /// UI 和 CLI 共用平台运行库选择；不支持的平台返回空路径。
    static std::string defaultRuntimePath();
    /// 后台单帧对比。不创建输出文件，成片存在时读取对应时间的成片帧。
    static SRImage compare(SuperResolutionJob job, double seconds, const std::string& result,
                           std::atomic<bool>& cancelled, const std::function<void(SRImage)>& original,
                           int& detectedScale);
    VideoSuperResolutionExporter();
    ~VideoSuperResolutionExporter();
    VideoSuperResolutionExporter(const VideoSuperResolutionExporter&) = delete;
    VideoSuperResolutionExporter& operator=(const VideoSuperResolutionExporter&) = delete;
    /// 启动新任务；运行中拒绝，所有任务配置复制到工作线程。
    bool start(const SuperResolutionJob& job);
    /// 请求取消，不阻塞 UI；状态在文件清理后才成为 cancelled。
    void cancel();
    /// 获取线程安全状态快照。
    SuperResolutionStatus status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
