#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <mutex>
#include <vector>

#include "FluxPlayer/recorder/WriteLatencyStats.h"

// 前向声明 FFmpeg 类型
struct AVFormatContext;
struct AVPacket;

namespace FluxPlayer {

// 前向声明
class Recorder;

/**
 * 录制状态枚举
 */
enum class RecordingState {
    Idle,       // 空闲（未录制）
    Starting,   // 起录请求待处理或写入线程正在打开输出
    Recording,  // 正在录制（recorder 已创建且活跃）
    Stopping,   // 停止接收，等待已接收的包写完并封口
    Error       // 录制失败
};

/**
 * 录制状态快照（原子，UI 线程每帧读取）
 */
struct RecordingStatus {
    std::atomic<RecordingState> videoState{RecordingState::Idle};
    std::atomic<RecordingState> audioState{RecordingState::Idle};
    std::atomic<double> videoElapsedSec{0.0};
    std::atomic<double> audioElapsedSec{0.0};
    std::atomic<int64_t> videoFileSize{0};
    std::atomic<int64_t> audioFileSize{0};
};

/**
 * Demux 线程录制请求（由控制线程投递，demux 线程消费）
 */
struct DemuxRecordingRequest {
    enum class Action {
        StartVideo,
        StopVideo,
        StartAudio,
        StopAudio
    };

    Action action;
    std::string outputPath;  // StartVideo/StartAudio 时有效
    uint64_t inputGeneration; // 不保存裸输入地址；只允许消费已发布输入代际的请求。
};

/**
 * 每路独立写线程持有 Recorder，控制线程和读包线程均不执行文件 I/O。
 *
 * 方案：
 * - 控制线程：投递 DemuxRecordingRequest，更新原子状态块为 Starting/Stopping
 * - demux 线程：处理请求，复制流参数，提交独立包引用
 * - UI 线程：每帧读取原子状态块 query（isRecording/time/size），无需持锁
 *
 * Recorder 操作由所有者串行执行；请求容器及完成状态发布使用短临界区，I/O 不持请求锁。
 */
class RecordingService {
public:
    RecordingService();
    ~RecordingService();

    // 禁止拷贝
    RecordingService(const RecordingService&) = delete;
    RecordingService& operator=(const RecordingService&) = delete;

    // ===== 控制线程接口（投递请求，不直接操作 recorder）=====

    /**
     * 请求开始录像（控制线程）
     * @param outputPath 输出文件路径
     * @note 请求只捕获当前输入代际，流索引由 demux 消费时读取。
     */
    void requestStartVideo(const std::string& outputPath);

    /**
     * 请求停止录像（控制线程）
     */
    void requestStopVideo();

    /**
     * 请求开始录音（控制线程）
     */
    void requestStartAudio(const std::string& outputPath);

    /**
     * 请求停止录音（控制线程）
     */
    void requestStopAudio();
    /** 读包边界控制标志；不打断进行中的协议读，消费请求时同锁清除。 */
    const std::atomic<bool>* readWakeFlag() const { return &readWake_; }

    /** @brief 输入替换/退出前封口；仅由 demux 或其 join 后的控制线程调用，清除旧 Start。 */
    void finishForStreamReplacement();
    void joinWriters(); // 仅关闭会话后调用，不能在读包线程等待磁盘。
    bool acceptingPackets() const; // 仅 demux 线程查询
    bool backlogHigh() const;

    // ===== Demux 线程接口（消费请求，操作 recorder）=====

    /**
     * 处理所有待处理的录制请求（demux 线程，每轮读包前调用）
     */
    void processPendingRequests(AVFormatContext* currentInput, bool allowStart = true);

    /**
     * 写入录像所需的源包（视频或音频，demux 线程），不依赖播放分支是否启用
     * @param packet 待录制的包
     * @param inputStreamIdx 输入流索引
     */
    void writeVideoPacket(AVPacket* packet, int inputStreamIdx);

    /**
     * 写入音频包（demux 线程）
     * @param packet 待录制的包
     * @param inputStreamIdx 输入流索引
     */
    void writeAudioPacket(AVPacket* packet, int inputStreamIdx);

    // ===== UI 线程接口（query 原子状态块，无锁）=====

    /** @brief 包含 Starting/Stopping/Error 的录制状态，供控制层显示失败结果。 */
    RecordingState videoState() const { return status_.videoState.load(); }
    RecordingState audioState() const { return status_.audioState.load(); }
    /// bit 0/1: 录像/录音错误；bit 2/3: 录像/录音过载。
    unsigned takeErrors() { return pendingErrors_.exchange(0); }

    bool isVideoRecording() const {
        return status_.videoState.load() == RecordingState::Recording;
    }

    bool isAudioRecording() const {
        return status_.audioState.load() == RecordingState::Recording;
    }

    double getVideoRecordingTime() const {
        return status_.videoElapsedSec.load();
    }

    double getAudioRecordingTime() const {
        return status_.audioElapsedSec.load();
    }

    int64_t getVideoRecordingSize() const {
        return status_.videoFileSize.load();
    }

    int64_t getAudioRecordingSize() const {
        return status_.audioFileSize.load();
    }

    // P5 写包耗时测量：默认关闭，由 Player 在配置项打开时启用。
    // 在写入线程统计真实写盘耗时。
    WriteLatencyStats videoWriteLatency_;
    WriteLatencyStats audioWriteLatency_;

public:
    /// 开启/关闭写包耗时采集（需在开始录制前调用）。
    void setWriteLatencyEnabled(bool enabled) {
        videoWriteLatency_.setEnabled(enabled);
        audioWriteLatency_.setEnabled(enabled);
    }
    /// 当前采集的统计（无样本时全为 0）。
    WriteLatencyStats::Summary videoWriteLatencySummary() const {
        return videoWriteLatency_.summarize();
    }
    WriteLatencyStats::Summary audioWriteLatencySummary() const {
        return audioWriteLatency_.summarize();
    }
    /// 清空样本，保留启用状态。
    void resetWriteLatency() {
        videoWriteLatency_.reset();
        audioWriteLatency_.reset();
    }

private:
    struct Writer;
    void stopWriter(bool video);
    void startWriter(bool video, const std::string& path, AVFormatContext* input);

    void reportError(std::atomic<RecordingState>& state);
    void request(bool video, bool start, const std::string& path);
    /// 所有完成（含失败）不能覆盖排队中的新请求；锁不覆盖文件 I/O。
    void publishState(std::atomic<RecordingState>& state, RecordingState value);
    std::atomic<unsigned> pendingErrors_{0};
    std::atomic<bool> readWake_{false};
    // 原子状态块（控制线程发布请求，写入线程发布进度，UI 读取）
    RecordingStatus status_;

    // 请求队列（控制线程投递、demux 线程消费）
    std::mutex requestMutex_;
    uint64_t inputGeneration_ = 1; ///< requestMutex_ 保护；跨输入不复用身份。
    std::vector<DemuxRecordingRequest> pendingRequests_;

    std::unique_ptr<Writer> videoWriter_, audioWriter_;
};

} // namespace FluxPlayer
