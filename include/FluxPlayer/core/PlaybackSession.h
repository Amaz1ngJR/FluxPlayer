#pragma once
#include <memory>

namespace FluxPlayer {
class AudioDecoder;
class AudioOutput;
class ClockController;
class DashMerger;
class DecodeWorker;
class DemuxWorker;
class Demuxer;
class PTSNormalizer;
class QueueManager;
class RealtimeSubtitles;
class RecordingService;
class SubtitleDecoder;
class SubtitleManager;
class VideoDecoder;

// Replacement follows join. Reverse destruction releases workers and devices first.
struct PlaybackSession {
    PlaybackSession();
    ~PlaybackSession();
    PlaybackSession(const PlaybackSession&) = delete;
    PlaybackSession& operator=(const PlaybackSession&) = delete;

    std::unique_ptr<QueueManager> queueManager_;
    std::unique_ptr<ClockController> clockController_;
    std::unique_ptr<PTSNormalizer> ptsNormalizer_;
    std::unique_ptr<DashMerger> dashMerger_;  ///< DASH 流合并器（非 DASH 时为空）
    std::unique_ptr<Demuxer> demuxer_;
    std::unique_ptr<AudioDecoder> audioDecoder_;
    std::unique_ptr<VideoDecoder> videoDecoder_;
    std::unique_ptr<RecordingService> recordingService_;
    std::unique_ptr<SubtitleDecoder> subtitleDecoder_;
    std::unique_ptr<SubtitleManager> subtitleManager_;
    std::unique_ptr<RealtimeSubtitles> realtimeSubtitles_;
    std::unique_ptr<AudioOutput> audioOutput_;
    std::unique_ptr<DemuxWorker> demuxWorker_;        ///< Demux 工作线程（持有 demux 线程）
    std::unique_ptr<DecodeWorker> videoDecodeWorker_; ///< 视频解码工作线程（纯音频模式不创建）
    std::unique_ptr<DecodeWorker> audioDecodeWorker_; ///< 音频解码工作线程（无音频流时不创建）
};
} // namespace FluxPlayer
