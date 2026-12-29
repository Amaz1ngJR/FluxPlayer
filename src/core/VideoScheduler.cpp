#include "FluxPlayer/core/VideoScheduler.h"

#include <algorithm>
#include <cmath>

namespace VideoScheduler {

Result decide(const Input& in) {
    Result out;
    const double pts = in.framePTS;
    if (!std::isfinite(pts)) {
        // 未归一化的 PTS 不能驱动调度，直接呈现（与既有“无时钟时尽量显示”行为一致）。
        out.decision = FrameDecision::Present;
        return out;
    }

    // 1) 直播追赶：落后过多时跳过中间画面，本轮最多丢 maxCatchupDrops 帧。
    if (!in.presentingSeek && in.isLive && pts < in.masterClock - in.catchupLag &&
        in.droppedThisTick < in.maxCatchupDrops) {
        out.decision = FrameDecision::DropCatchup;
        return out;
    }

    // 2) 纯视频直播：落后超过容忍度时建议把时钟重定位到新内容，
    //    避免仍等满已丢弃的数秒。有音频时保持音频主时钟，不在这里改写。
    if (in.isLive && !in.hasAudio && pts > in.masterClock + in.rebaseLag) {
        out.rebaseClockTo = pts;
    }

    // 3) 尚未到显示时间：等待。
    if (!in.presentingSeek && pts > in.masterClock + in.presentThreshold) {
        out.decision = FrameDecision::Wait;
        // 时间戳差是媒体时间，倍速播放时换算为真实等待时长。
        const double rate = in.playbackRate > 0.0 ? in.playbackRate : 1.0;
        out.waitSeconds = std::max(0.0, (pts - in.masterClock) / rate - 0.002);
        return out;
    }

    // 点播快放按主时钟合并已经到期的帧，下一帧未到时仍显示最后一张候选。
    if (!in.presentingSeek && !in.isLive && in.playbackRate > 1.0 && pts < in.masterClock &&
        in.droppedThisTick < in.maxCatchupDrops && !in.speedDrop) {
        out.decision = FrameDecision::DropCatchup;
        return out;
    }

    // 4) 高倍速：先按解码器给出的丢帧策略丢，且保证单轮工作量有上限。
    if (!in.presentingSeek && in.playbackRate > 1.0 && in.speedDrop &&
        in.droppedThisTick < in.maxSpeedDrops) {
        out.decision = FrameDecision::DropSpeed;
        return out;
    }

    // 5) 已到显示时间：提交。
    out.decision = FrameDecision::Present;
    return out;
}

}  // namespace VideoScheduler
