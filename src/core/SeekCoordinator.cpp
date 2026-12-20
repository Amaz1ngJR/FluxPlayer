#include "FluxPlayer/core/SeekCoordinator.h"

#include <algorithm>
#include <cmath>

int SeekCoordinator::audioTrimSamples(double pts, double target, int rate, int samples) {
    if (rate <= 0 || samples <= 0 || !std::isfinite(pts) || !std::isfinite(target) || pts >= target) return 0;
    const double discard = std::ceil((target - pts) * rate - 1e-6);
    return static_cast<int>(std::clamp(discard, 0.0, static_cast<double>(samples)));
}

SeekCoordinator::Result SeekCoordinator::evaluate(const Input& in, double lastRenderedPTS,
                                                 double audioClock) {
    Result result;
    if (in.shouldQuit || !in.demuxReady || in.isLiveStream) return result;

    // 音频尾部耗尽：视频分支已就绪且还在继续时，用外部时钟续播视频，不把 EOF 伪装成音频对齐。
    if (in.audioEnded && in.hasVideoStream && in.videoPresented && in.videoReady && !in.videoEnded && in.audioClockActive) {
        result.decision = Decision::AudioDrained;
        result.externalPosition = std::max(lastRenderedPTS, audioClock);
        return result;
    }

    // 无视频分支时（纯音频）不存在待对齐的视频帧，满足条件仅看音频。
    const bool videoReady = (in.videoReady && in.videoPresented) || in.videoEnded || !in.hasVideoStream;
    const bool audioReady = !in.hasAudioStream || in.audioReady || (in.hasVideoStream && in.audioEnded);
    if (videoReady && audioReady) {
        result.decision = Decision::Completed;
        return result;
    }

    // 暂停不消费 PCM，已入队/已提交未播完的音频不能当成缺包。
    if (in.isPaused && in.videoReady &&
        (in.audioBuffered || in.audioPendingSubmit || in.audioCoveragePending)) {
        result.decision = Decision::Waiting;
        return result;
    }

    if (in.seekTimedOut) {
        result.decision = Decision::TimedOut;
        return result;
    }

    result.decision = Decision::Waiting;
    return result;
}

bool SeekCoordinator::isDuplicatePending(const Input& in, double newTarget, double pendingTarget) {
    if (in.demuxReady && in.videoReady && in.audioReady) return false;
    return std::abs(newTarget - pendingTarget) < .001;
}

double SeekCoordinator::clampTarget(double target, double duration) {
    if (!std::isfinite(target)) return 0.0;
    double clamped = std::max(0.0, target);
    if (duration > 0.0 && std::isfinite(duration)) clamped = std::min(clamped, duration);
    return clamped;
}

bool SeekCoordinator::isAtDurationEdge(double target, double duration) {
    if (!(duration > 0.0) || !std::isfinite(duration)) return false;
    return target >= duration - 1e-3;
}

bool SeekCoordinator::shouldIgnoreDuplicate(const Input& in, double newTarget,
                                            double pendingTarget, double duration) {
    if (isAtDurationEdge(newTarget, duration)) return false;
    return isDuplicatePending(in, newTarget, pendingTarget);
}
