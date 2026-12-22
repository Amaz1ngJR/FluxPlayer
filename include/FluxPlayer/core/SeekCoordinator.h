#pragma once

#include <cstdint>
#include <cmath>
#include <limits>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <string>
#include "FluxPlayer/core/TimeUtils.h"

/**
 * SeekCoordinator —— 一次 seek 的完成判定规则
 *
 * 只负责“按当前状态决定还能不能算完成”，不拥有线程、不触发副作用：
 * 发布目标、清设备缓存、换代、恢复音频、结束/失败仍由 Player 控制线程执行。
 * 规则集中于此，避免同一组标志散落在 seekInternal / checkSeekProgress / 各 Worker 中。
 */
class SeekCoordinator {
public:
    /// 一次判定所需的输入快照。
    /// 由调用方在 audioCallbackMutex_ 临界区内采集，保证同一代际的观察一致。
    struct Input {
        bool shouldQuit = false;      ///< 已请求退出/停止，不再判断
        bool demuxReady = false;      ///< demux 线程已完成输入定位
        bool isLiveStream = false;    ///< 直播不支持 seek 完成判定
        bool hasVideoStream = false;
        bool hasAudioStream = false;
        bool videoReady = false;      ///< 本代目标视频帧已提交
        bool videoPresented = true;   ///< 非定位或无视频时不需要等待交换缓冲区
        bool audioPrerolled = false;  ///< 目标 PCM 已入队，尚未必提交设备
        bool videoEnded = false;      ///< 视频已 drain 且帧队列消费干净
        bool audioReady = false;      ///< 本代有效 PCM 已提交
        bool audioEnded = false;      ///< 音频队列、未提交尾部与设备覆盖均耗尽
        bool isPaused = false;
        bool audioBuffered = false;   ///< 音频帧队列仍有可读帧
        bool audioPendingSubmit = false; ///< 已入队但未全部提交
        bool audioCoveragePending = false; ///< AVSync 仍持有有效覆盖
        bool audioClockActive = false;    ///< 当前主时钟为音频时钟
        bool seekTimedOut = false;    ///< ClockController 判定超时
    };

    enum class Decision {
        Idle,             ///< 未在等待（已退出或输入未就绪），保持现状
        Waiting,          ///< 尚未齐备，继续等待
        Completed,        ///< 视频与音频分支均已就绪
        AudioDrained,     ///< 音频尾部耗尽：视频继续，需切外部时钟并解除音频门控
        TimedOut          ///< 无 EOF 证据的超时：保持门控，通知上层失败
    };

    /// 目标落点计算信号：是否需要在音频耗尽时切换外部时钟。
    struct Result {
        Decision decision = Decision::Idle;
        /// 音频耗尽时用于切换外部时钟的参考位置（取最后呈现 PTS 与音频时钟较大者）。
        /// 仅当 decision == AudioDrained 时有效；由调用方自行调用 sync->seekTo/setClockType。
        double externalPosition = 0.0;
    };

    static Result evaluate(const Input& in, double lastRenderedPTS, double audioClock);

    /// 拖动松手会重复投递同一目标；对齐未完成时相同目标应忽略，避免打断 HLS I/O。
    static bool isDuplicatePending(const Input& in, double newTarget, double pendingTarget);

    /// 把用户目标钳制到 [0, duration]（duration<=0 表示时长未知，不做上界钳制）。
    /// 必须在判重之前调用：否则“拖到末尾外再拖回”会被钳成同一目标而整体丢弃。
    static double clampTarget(double target, double duration);

    /// 目标是否落在时长端点（含钳制后的端点）。端点目标的重复投递必须放行。
    static bool isAtDurationEdge(double target, double duration);

    /// 组合判定：这次投递是否应当被忽略（真重复且不在时长端点）。
    static bool shouldIgnoreDuplicate(const Input& in, double newTarget, double pendingTarget,
                                      double duration);

    /// 主循环是否应因“到达媒体末尾”而结束：只有没有待完成的定位时才结束，
    /// 否则越界钳制到末尾后、用户拖回中间的请求会被当成自然结束而丢掉。
    /// @param pendingSeek 是否仍有一次定位等待对齐
    /// @param atDuration  当前时间是否已到达时长（含钳制到的端点）
    static bool shouldStopAtEof(bool pendingSeek, bool atDuration) {
        return atDuration && !pendingSeek;
    }

    static int audioTrimSamples(double pts, double target, int rate, int samples);

    static bool canResumeAudio(const Input& in) {
        return !in.shouldQuit && !in.isPaused && !in.isLiveStream && in.hasAudioStream &&
               in.demuxReady && in.audioPrerolled &&
               (!in.hasVideoStream || in.videoEnded || (in.videoReady && in.videoPresented));
    }
};

/**
 * 一次 Seek 的请求状态：目标、身份与各分支就绪标志。
 *
 * 除本类型自身外，Worker 只应通过它读写这些字段（不再直接改 Player 私有成员）。
 * 所有方法内部加锁；判定所需的组合快照由 snapshot() 在同一次加锁中取得。
 */
class SeekState {
public:
    struct Snapshot : SeekCoordinator::Input {
        double uiTarget = 0.0;   ///< 当前请求目标（UI 显示与判重用）
        uint64_t generation = 0; ///< 请求代际，完成通知需携带它
    };

    /// 发布新请求：重置就绪标志，推进代际，返回新代际供调用方传递给 Worker。
    uint64_t begin(double target, bool hasVideo, bool hasAudio, int64_t requestNs = 0, int64_t commandNs = 0, bool retry = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        hlsRetry_ = retry ? Retry::Used : Retry::Off;
        uiTarget_ = target;
        demuxReady_ = false;
        videoAligned_ = !hasVideo;
        videoPresented_ = !hasVideo;
        audioPrerolled_ = false;
        audioAligned_ = !hasAudio;
        const int64_t originalCommand = retry ? timing_.command : commandNs;
        timing_ = {};
        timing_.originalCommand = originalCommand;
        timing_.request = requestNs;
        timing_.command = commandNs;
        timing_.published = FluxPlayer::steadyNowNs();
        timing_.target = target;
        timing_.hasVideo = hasVideo;
        timingActive_.store(requestNs != 0, std::memory_order_release);
        return ++generation_;
    }

    /// 结束对齐并使仍在途的完成通知失效。
    void cancelAll() {
        std::lock_guard<std::mutex> lock(mutex_);
        ++generation_;
        hlsRetry_ = Retry::Off;
        demuxReady_ = videoAligned_ = audioAligned_ = true;
        videoPresented_ = true;
        audioPrerolled_ = false;
        timingActive_.store(false, std::memory_order_release);
        timing_ = {};
    }

    bool timingActive() const { return timingActive_.load(std::memory_order_acquire); }

    void markDemuxStarted(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id == generation_ && timing_.request && !timing_.demuxStart)
            timing_.demuxStart = FluxPlayer::steadyNowNs();
    }

    void setTimingPath(uint64_t id, const char* path) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id == generation_ && timing_.request) timing_.path = path;
    }

    void recordPacketRead(uint64_t id, int64_t started, int64_t ended, bool primaryPacket) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || !timing_.request || !timing_.demuxReady ||
            timing_.frameReady || started < timing_.demuxReady) return;
        timing_.readIo += ended - started;
        if (primaryPacket && !timing_.firstPacket) timing_.firstPacket = ended;
    }

    // The seven consecutive stages sum to totalMs. readIoMs overlaps the
    // packet/decode stages and only measures completed demux reads.
    std::string finishTiming(uint64_t id, int64_t requestNs, int64_t completedNs, double actualPTS) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || !timing_.request || !timing_.demuxReady ||
            timing_.hasVideo != (requestNs != 0) ||
            (timing_.hasVideo ? !videoPresented_ : !audioAligned_) ||
            (requestNs && timing_.request != requestNs)) return {};
        const auto elapsed = [&](int64_t at) {
            return (std::clamp(at, timing_.request, completedNs) - timing_.request) / 1'000'000;
        };
        const auto total = elapsed(completedNs);
        const auto command = elapsed(timing_.command);
        const auto queued = std::min(command, elapsed(timing_.originalCommand));
        const auto published = std::max(command, elapsed(timing_.published));
        const auto demuxStart = std::max(published, elapsed(timing_.demuxStart ? timing_.demuxStart : timing_.published));
        const auto demuxReady = std::max(demuxStart, elapsed(timing_.demuxReady));
        const auto frameReady = std::max(demuxReady, elapsed(timing_.frameReady ? timing_.frameReady : completedNs));
        const auto firstPacket = timing_.firstPacket
            ? std::clamp(elapsed(timing_.firstPacket), demuxReady, frameReady) : demuxReady;
        std::string line = "Seek timing: id=" + std::to_string(id) +
            " path=" + timing_.path + " target=" + std::to_string(timing_.target) +
            " pts=" + std::to_string(actualPTS) + " totalMs=" + std::to_string(total) +
            " commandQueueMs=" + std::to_string(queued) +
            (hlsRetry_ == Retry::Used ? " priorAttemptMs=" + std::to_string(command - queued) : "") +
            " prepareMs=" + std::to_string(published - command) +
            " demuxWaitMs=" + std::to_string(demuxStart - published) +
            " demuxMs=" + std::to_string(demuxReady - demuxStart) +
            " firstPacketMs=" + std::to_string(firstPacket - demuxReady) +
            " decodeAlignMs=" + std::to_string(frameReady - firstPacket) +
            " presentMs=" + std::to_string(total - frameReady) +
            " readIoMs=" + std::to_string(timing_.readIo / 1'000'000);
        timingActive_.store(false, std::memory_order_release);
        timing_ = {};
        return line;
    }

    // A retry is owned by the same logical seek, but must pass through
    // the control thread to flush both codecs, packet serials and audio.
    enum class Corruption { NotSeeking, Retry, Exhausted };
    Corruption reportHlsCorruption(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || videoAligned_ || hlsRetry_ == Retry::Off)
            return Corruption::NotSeeking;
        if (hlsRetry_ == Retry::Used)
            return demuxReady_ ? Corruption::Exhausted : Corruption::NotSeeking;
        if (hlsRetry_ == Retry::Armed) {
            hlsRetry_ = Retry::Requested;
            demuxReady_ = false;
        }
        return Corruption::Retry;
    }
    bool takeHlsRetry(double& target, int64_t& started) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (hlsRetry_ != Retry::Requested) return false;
        hlsRetry_ = Retry::Restarting;
        target = timing_.target;
        started = timing_.request;
        return true;
    }
    bool isHlsRetry() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return hlsRetry_ == Retry::Used;
    }
    bool markDemuxReady(uint64_t id, bool hls = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_) return false;
        if (hls && hlsRetry_ == Retry::Off) hlsRetry_ = Retry::Armed;
        demuxReady_ = true;
        if (timing_.request && !timing_.demuxReady) timing_.demuxReady = FluxPlayer::steadyNowNs();
        return true;
    }
    // 请求校验、落点更新和就绪发布共用一次锁，不能先 retarget 再判代。
    bool markVideoAligned(uint64_t id, double pts = std::numeric_limits<double>::quiet_NaN()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || hlsRetry_ == Retry::Requested || hlsRetry_ == Retry::Restarting) return false;
        if (std::isfinite(pts)) {
            uiTarget_ = pts;
            if (timing_.request && !timing_.frameReady) timing_.frameReady = FluxPlayer::steadyNowNs();
        }
        videoAligned_ = true;
        return true;
    }
    bool markAudioPrerolled(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || !demuxReady_ || audioAligned_ || audioPrerolled_) return false;
        audioPrerolled_ = true;
        if (timing_.request && !timing_.hasVideo && !timing_.frameReady)
            timing_.frameReady = FluxPlayer::steadyNowNs();
        return true;
    }
    bool markPresented(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_ || !demuxReady_ || !videoAligned_ || videoPresented_) return false;
        videoPresented_ = true;
        return true;
    }
    bool markAudioAligned(uint64_t id, double pts = std::numeric_limits<double>::quiet_NaN()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id != generation_) return false;
        if (std::isfinite(pts)) uiTarget_ = pts;
        audioAligned_ = true;
        return true;
    }

    bool demuxReady() const { std::lock_guard<std::mutex> lock(mutex_); return demuxReady_; }
    bool videoAligned() const { std::lock_guard<std::mutex> lock(mutex_); return videoAligned_; }
    bool audioAligned() const { std::lock_guard<std::mutex> lock(mutex_); return audioAligned_; }
    bool audioPrerolled() const { std::lock_guard<std::mutex> lock(mutex_); return audioPrerolled_; }

    bool pending() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return !demuxReady_ || !videoPresented_ || !audioAligned_;
    }

    double uiTarget() const { std::lock_guard<std::mutex> lock(mutex_); return uiTarget_; }
    uint64_t generation() const { std::lock_guard<std::mutex> lock(mutex_); return generation_; }

    /// 忽略仍在对齐的重复目标，但允许再次请求时长端点。
    bool shouldIgnoreDuplicate(double target, double duration) const {
        std::lock_guard<std::mutex> lock(mutex_);
        SeekCoordinator::Input in;
        in.demuxReady = demuxReady_;
        in.videoReady = videoPresented_;
        in.audioReady = audioAligned_;
        return SeekCoordinator::shouldIgnoreDuplicate(in, target, uiTarget_, duration);
    }

    /// 同一次加锁内导出判定输入，避免逐字段读取时被 Worker 插队。
    template <typename Feed>
    Snapshot snapshot(Feed&& feed) const {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot s;
        s.uiTarget = uiTarget_;
        s.generation = generation_;
        s.demuxReady = demuxReady_;
        s.videoReady = videoAligned_;
        s.videoPresented = videoPresented_;
        s.audioPrerolled = audioPrerolled_;
        s.audioReady = audioAligned_;
        feed(s);
        return s;
    }

private:
    enum class Retry { Off, Armed, Requested, Restarting, Used };
    Retry hlsRetry_ = Retry::Off;
    struct Timing {
        int64_t request = 0, command = 0, originalCommand = 0, published = 0;
        int64_t demuxStart = 0, demuxReady = 0, firstPacket = 0, frameReady = 0, readIo = 0;
        double target = 0.0;
        bool hasVideo = false;
        const char* path = "demux";
    };
    Timing timing_;
    std::atomic<bool> timingActive_{false};
    mutable std::mutex mutex_;
    double uiTarget_ = 0.0;
    uint64_t generation_ = 0;
    bool demuxReady_ = false;
    bool videoAligned_ = true;
    bool videoPresented_ = true;
    bool audioPrerolled_ = false;
    bool audioAligned_ = true;
};
