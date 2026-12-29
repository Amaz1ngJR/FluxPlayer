#pragma once
#include <future>
#include "FluxPlayer/utils/HlsStreamResolver.h"
#include "FluxPlayer/core/WorkerPorts.h"

#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstdint>
#include "FluxPlayer/utils/MediaSource.h"

namespace FluxPlayer {

class Demuxer;
class DashMerger;

/**
 * Demux 工作线程封装
 *
 * 职责：
 * - 持有 demux 线程对象，执行读包分发循环
 * - 管理 seek 请求队列（seekRequest_），响应 SeekCommand
 * - 处理 DASH 流 seek（restartDashMerger）
 * - 背压控制（waitForPacketSpace）
 *
 * 线程安全约束：
 * - start() 仅在控制线程调用
 * - join() 仅在控制线程调用（joinWorkerThreads 路径）
 * - postSeek() 由控制线程调用（SeekCommand::execute）
 * - run() 在 demux 线程执行
 */
class DemuxWorker {
public:
    explicit DemuxWorker(PipelinePorts pipeline, DemuxPorts ports, DemuxProgress& progress);
    ~DemuxWorker();

    // 禁止拷贝
    DemuxWorker(const DemuxWorker&) = delete;
    DemuxWorker& operator=(const DemuxWorker&) = delete;

    /**
     * 启动 demux 线程
     */
    void start(bool restartDash = false);

    /**
     * Join 并重置线程对象
     * 调用方需在此之前确保队列已 abort（让阻塞的 get() 返回）
     */
    void join();

    std::shared_ptr<const struct PlaybackTraffic> traffic() const { return std::atomic_load(&traffic_); }
    std::shared_ptr<const struct WebPreviewSource> webPreviewSource() const {
        return std::atomic_load(&webPreview_);
    }
    bool isJoinable() const { return thread_ && thread_->joinable(); }
    std::shared_ptr<const class Mp4CacheData> cachedInput() const { return std::atomic_load(&cachedInput_); }

    /**
     * Seek 协议（由 SeekCommand::execute() 调用）
     * 原子地设置 seek 请求，demux 线程在下一轮循环处理
     */
    void postSeek(double targetPTS, uint64_t requestId);
    bool needsDashRecovery() const { return dashRecoveryPending_.load(); }

    /**
     * @brief 在播放器销毁/停止前使正在阻塞的 DASH I/O 尽快退出。
     *
     * 仅递增稳定存放于 Player 的原子代号，不访问 DashMerger 对象本身。
     */
    void cancelPendingDashIo();
    void pausePlayback() { paused_.store(true); }
    bool beginResume();
    void resumeAtLiveEdge();

private:
    /**
     * Demux 主循环
     */
    void run();
    bool reopeningDash_ = false; // 循环重播时旧输入已停止，首个跳转必须成功。
    bool forceSourceRefresh_ = false;
    std::atomic<bool> dashRecoveryPending_{false};
    ExtractedStream sourceSession_; // Worker-owned refreshed URLs; no mutation of UI metadata.
    std::future<HlsSeekIndex> hlsIndexFuture_;
    HlsSeekIndex hlsIndex_;
    double hlsTimelineStart_ = 0.0;
    bool hlsIndexedInput_ = false;
    std::atomic<bool> hlsWindowInput_{false};
    bool deferredSeekFlush_ = false; // guarded by seekMutex_

    /**
     * 处理 seek 请求
     * @return true 表示处理了一个请求，false 表示无请求
     */
    bool processSeekRequest();

    /**
     * DASH 流 seek：停止旧 merger，用 -ss 参数重启。
     * @return true 表示本次目标已成功打开；false 表示被更新的 seek 抢占或重启失败。
     */
    bool restartDashMerger(double seekTime, uint64_t generation);

    /**
     * @brief 原子取走当前最新 seek 目标。
     *
     * 连续拖动时只保留最后一个目标，避免为中间位置反复冷启动两路 HTTP 连接。
     */
    bool takePendingSeek(double& targetPTS, uint64_t* generation = nullptr);

    /**
     * 背压控制：packet 队列过满时等待
     * 
     */
    void waitForPacketSpace();

    // ===== 内部状态 =====

    /**
     * Seek 请求结构（从 Player 迁移）
     */
    struct SeekRequest {
        std::atomic<bool> pending{false};
        std::atomic<double> target{0.0};
    };
    SeekRequest seekRequest_;
    std::atomic<uint64_t> seekGeneration_{0}; ///< 每次 postSeek 递增，用于抢占正在重启的旧目标
    int dashSubmitted_ = 0; ///< 已提交给视频解码器的前缀，仍须经过历史缓存和录制。
    uint64_t requestId_ = 0; ///< 与 seekGeneration_ 在 seekMutex_ 内成对发布、核对。
    std::mutex seekMutex_;
    std::atomic<bool> paused_{false};
    std::shared_ptr<const Mp4CacheData> cachedInput_; ///< 仅用 atomic_load/store 跨线程发布。
    std::shared_ptr<const PlaybackTraffic> traffic_;
    std::shared_ptr<const WebPreviewSource> webPreview_;
    void publishWebPreview();
    bool cachePublished_ = false; ///< 仅解复用线程访问，避免每包操作共享指针。
    void resetCachedInput() {
        cachePublished_ = false;
        std::atomic_store(&webPreview_, std::shared_ptr<const WebPreviewSource>{});
        std::atomic_store(&traffic_, std::shared_ptr<const PlaybackTraffic>{});
        std::atomic_store(&cachedInput_, std::shared_ptr<const Mp4CacheData>{});
    }
    bool skippedLive_ = false, waitForEdge_ = false; // protected by seekMutex_

    // ===== 依赖 =====

    PipelinePorts pipeline_;
    DemuxPorts ports_;
    DemuxProgress& progress_;
    std::unique_ptr<std::thread> thread_;
};

} // namespace FluxPlayer
