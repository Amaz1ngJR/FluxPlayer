#pragma once
#include "FluxPlayer/core/WorkerPorts.h"

#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/audio/AudioTempo.h"
#include "FluxPlayer/decoder/Frame.h"

#include <memory>
#include <thread>

namespace FluxPlayer {

class Frame;
class FrameQueue;
class PacketQueue;

/**
 * 解码流类型
 */
enum class StreamKind { Video, Audio };

/**
 * 解码工作线程封装
 *
 * 职责：持有 video 或 audio 解码线程，执行解码循环。
 * Video/Audio 解码逻辑通过 kind 区分，辅助方法（enqueue/normalize）内聚于本类。
 *
 * 线程安全约束：
 * - start/join 仅在控制线程调用
 * - run() 在解码线程执行
 */
class DecodeWorker {
public:
    DecodeWorker(PipelinePorts pipeline, DecodePorts ports, DecodeProgress& progress, StreamKind kind);
    ~DecodeWorker();

    DecodeWorker(const DecodeWorker&) = delete;
    DecodeWorker& operator=(const DecodeWorker&) = delete;

    void start();
    void join();

    bool isJoinable() const { return thread_ && thread_->joinable(); }
    StreamKind kind() const { return kind_; }

private:
    void run();           // 分发到 runVideo/runAudio
    void runVideo();      // 视频解码循环
    void runAudio();      // 音频解码循环

    // 解码辅助方法（从 Player 迁移）
    void checkPrebufferComplete();
    bool normalizeVideoPTS(Frame& rawFrame);
    bool normalizeAudioPTS(Frame& rawFrame);
    bool enqueueVideoFrame(Frame& rawFrame, int serial);
    void notePrerollProgress(double pts, int serial, uint64_t generation);
    bool enqueueAudioFrame(Frame& rawFrame, int serial, uint64_t requestId,
                           bool demuxReady);
    bool submitAudio(Frame& pcm, int serial, uint64_t requestId, bool align);
    bool submitPreparedFrame(Frame& frame, FrameQueue* queue, PacketQueue* packets, FrameQueue::Tag tag);
    AudioTempo tempo_;
    double lastPrerollPTS_ = -1.0;
    Frame preparedFrame_; ///< 仅本解码线程访问，格式转换不借用队列槽位。
    FrameQueue::Tag outputTag_; ///< 在 receive 前捕获，flush 后不可给旧输出重新贴标签。

    // 当前帧归一化前的源 PTS（秒），仅本解码线程访问；等待队列空位时仍以它判断积压。
    double sourcePTS_ = 0.0;
    int liveDropped_ = 0;  // 本轮追赶跳过的解码输出数，用于恢复时汇总日志。
    /// 等待视频首帧期间累计的音频帧数；达到阈值后允许音频单独完成预缓冲，
    /// 避免视频轨长期无帧时整条播放被门控住（VClock/AClock 恒为 0）。
    int audioFramesWhileWaitingVideo_ = 0;
    /// 音频单独完成预缓冲的阈值。
    /// 必须明显小于直播音频队列深度（10）：一旦队列填满，音频解码线程会阻塞在
    /// 等待空位上，再也不会调用预缓冲检查，形成「不解除预缓冲 → 不消费 → 队列满
    /// → 不再检查」的死锁。取 3 帧即可判定视频确实没有输出。
    static constexpr int kAudioPrebufferFallbackFrames = 3;
    bool dropLiveFrame(double sourcePTS);

    PipelinePorts pipeline_;
    DecodePorts ports_;
    DecodeProgress& progress_;
    StreamKind kind_;
    std::unique_ptr<std::thread> thread_;
};

} // namespace FluxPlayer
