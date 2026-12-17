#pragma once
#include "FluxPlayer/core/PlaybackSession.h"
#include "FluxPlayer/core/LiveLatencyTracker.h"
#include "FluxPlayer/core/SeekCoordinator.h"
#include "FluxPlayer/utils/MediaSource.h"
#include <atomic>
#include <mutex>

namespace FluxPlayer {
// Borrowed until join. Neither interface exposes device or window control.
struct WorkerProgress {
    virtual bool isAudioGatedForSeek() const = 0;
    virtual bool releaseAudioSeekGateLocked() = 0;
    virtual double seekTimeoutSeconds() const = 0;
protected:
    ~WorkerProgress() = default;
};
struct DecodeProgress : WorkerProgress {
    virtual void reportStreamDrained(bool video, bool drained) = 0;
    virtual void reportStreamResumed(bool video) = 0;
    virtual bool markSeekVideoAligned(uint64_t requestId, double pts) = 0;
};
struct DemuxProgress : WorkerProgress {
    virtual ExtractedStream getDownloadSession() const = 0;
    virtual void publishMediaSession(const ExtractedStream&) = 0;
    virtual void resetDrainAfterSeek() = 0;
    virtual void cancelSeekAlignment() = 0;
    virtual bool seek(double seconds) = 0;
};

// Ports are bound before start; only the demux worker may replace active input.

struct PipelinePorts {
    std::mutex& audioCallbackMutex_;
    const std::unique_ptr<ClockController>& clockController_;
    std::atomic<double>& currentAudioFramePTS_;
    std::atomic<int>& inputReadFailure_;
    const bool& isLiveStream_;
    LiveLatencyTracker& liveAudioLatency_;
    LiveLatencyTracker& liveVideoLatency_;
    std::atomic<bool>& prebuffering_;
    const std::unique_ptr<QueueManager>& queueManager_;
    std::atomic<int>& samplesPlayedInFrame_;
    std::atomic<int64_t>& seekFirstFrameStartNs_;
    SeekState& seekState_;
    std::atomic<bool>& shouldQuit_;
};

struct DemuxPorts {
    std::atomic<bool>& audioDeviceFlushReady_;
    std::unique_ptr<DashMerger>& dashMerger_;
    std::atomic<uint64_t>& dashSeekGeneration_;
    std::atomic<bool>& decodingFinished_;
    std::atomic<bool>& demuxFinished_;
    std::unique_ptr<Demuxer>& demuxer_;
    std::atomic<int>& failedDashSeekSerial_;
    const ExtractedStream& lastExtractedInfo_;
    std::atomic<double>& lastRenderedPTS_;
    CctvProtectionMode& liveReopenCctvProtection_;
    std::string& liveReopenCookies_;
    double& liveReopenDuration_;
    std::string& liveReopenHeaders_;
    std::string& liveReopenPath_;
    std::atomic<size_t>& pendingAudioOffset_;
    const std::unique_ptr<RecordingService>& recordingService_;
    std::atomic<bool>& sawFirstKeyframe_;
    std::unique_ptr<SubtitleDecoder>& subtitleDecoder_;
    std::unique_ptr<SubtitleManager>& subtitleManager_;
    std::atomic<size_t>& totalBytesRead_;
};

struct DecodePorts {
    std::atomic<bool>& allowAudioClockRebase_;
    std::atomic<double>& audioCatchupTargetPTS_;
    const std::unique_ptr<AudioDecoder>& audioDecoder_;
    int& audioSampleRate_;
    std::atomic<int>& droppedFrames_;
    std::atomic<int>& firstFrameSerial_;
    std::atomic<bool>& firstFrameSignaled_;
    bool& hasVideoStream_;
    std::atomic<double>& lastEnqueuedVideoPTS_;
    std::unique_ptr<PTSNormalizer>& ptsNormalizer_;
    std::unique_ptr<RealtimeSubtitles>& realtimeSubtitles_;
    const std::unique_ptr<VideoDecoder>& videoDecoder_;
    double& videoFrameInterval_;
    const std::atomic<double>& playbackRate_;
};

} // namespace FluxPlayer
