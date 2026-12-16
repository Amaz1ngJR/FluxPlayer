#include "FluxPlayer/core/RecordingService.h"
#include "FluxPlayer/core/RecordingPolicy.h"
#include "FluxPlayer/core/TimeUtils.h"
#include "FluxPlayer/recorder/Recorder.h"
#include "FluxPlayer/utils/Logger.h"
#include <condition_variable>
#include <deque>
#include <thread>
#ifdef FLUX_RECORD_PROBE
#include "RecordMetrics.h"
#endif

namespace FluxPlayer {
using Action = DemuxRecordingRequest::Action;

// One lifetime per output file. No borrowed stream or packet survives the demux call.
struct RecordingService::Writer {
    struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
    struct Item {
        std::unique_ptr<AVPacket, FreePacket> packet;
        uint64_t bytes, us;
        bool video;
    };
    RecordingService& owner;
    const bool video;
    std::atomic<RecordingState>& state;
    std::unique_ptr<AVFormatContext, decltype(&avformat_free_context)> input{
        avformat_alloc_context(), avformat_free_context};
    int vi = -1, ai = -1;
    std::mutex mutex;
    std::condition_variable ready;
    RecordingBudget budget;
    std::deque<Item> queue;
    std::atomic<bool> closing{false}, done{false};
    std::atomic<bool> highWater{false};
    std::atomic<int64_t> exitDeadline{0};
    static constexpr int64_t stallNs = 5'000'000'000LL;
    void noteProgress() {
        if (exitDeadline.load()) exitDeadline.store(steadyNowNs() + stallNs);
    }
    std::thread thread;

    static int interrupted(void* opaque) {
        const auto deadline = static_cast<Writer*>(opaque)->exitDeadline.load();
        return deadline && steadyNowNs() >= deadline;
    }

    Writer(RecordingService& service, bool isVideo)
        : owner(service), video(isVideo),
          state(video ? owner.status_.videoState : owner.status_.audioState) {}

    bool start(AVFormatContext* source, const std::string& path) {
        if (!input) return false;
        for (unsigned i = 0; i < source->nb_streams; ++i) {
            const auto* src = source->streams[i];
            auto* dst = avformat_new_stream(input.get(), nullptr);
            if (!dst) return false;
            const auto type = src->codecpar->codec_type;
            if (type == AVMEDIA_TYPE_VIDEO && vi < 0) vi = static_cast<int>(i);
            else if (type == AVMEDIA_TYPE_AUDIO && ai < 0) ai = static_cast<int>(i);
            else continue;
            dst->time_base = src->time_base;
            if (avcodec_parameters_copy(dst->codecpar, src->codecpar) < 0) return false;
        }
#ifdef FLUX_RECORD_PROBE
        if (RecordMetrics::shortBudget) budget.maxUs = 2000000;
#endif
        try {
            thread = std::thread([this, path] { run(path); });
        } catch (const std::system_error&) {
            return false;
        }
        return true;
    }

    void finish() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            closing.store(true);
        }
        ready.notify_one();
    }

    ~Writer() {
        finish();
        if (thread.joinable()) thread.join();
    }

    void enqueue(AVPacket* packet, int index) {
        if (closing.load() || index < 0 || (index != vi && index != ai)) return;
        const auto tb = input->streams[index]->time_base;
        const auto duration = packet->duration > 0 && tb.num > 0 && tb.den > 0
            ? av_rescale_q(packet->duration, tb, AVRational{1, AV_TIME_BASE}) : 0;
        uint64_t bytes = packet->size;
        for (int i = 0; i < packet->side_data_elems; ++i) bytes += packet->side_data[i].size;
        Item item{ {}, bytes, static_cast<uint64_t>(duration), index == vi };
        std::unique_lock<std::mutex> lock(mutex);
        if (closing.load()) return;
        const bool fits = budget.reserve(bytes, item.us, item.video);
        if (fits) item.packet.reset(av_packet_clone(packet));
        if (item.packet) {
            queue.push_back(std::move(item));
            highWater.store(budget.highWater());
        } else {
            closing.store(true);
            if (!fits) {
#ifdef FLUX_RECORD_PROBE
                RecordMetrics::overloaded.store(true);
#endif
                owner.pendingErrors_.fetch_or(video ? 4u : 8u);
                state.store(RecordingState::Stopping);
                LOG_WARN("Recording backlog exceeded; draining accepted packets");
            } else {
                owner.reportError(state);
            }
        }
        lock.unlock();
        ready.notify_one();
    }

    void run(const std::string& path) {
        Recorder recorder;
        auto& elapsed = video ? owner.status_.videoElapsedSec : owner.status_.audioElapsedSec;
        auto& size = video ? owner.status_.videoFileSize : owner.status_.audioFileSize;
        auto& latency = video ? owner.videoWriteLatency_ : owner.audioWriteLatency_;
        const AVIOInterruptCB interrupt{interrupted, this};
        bool ok = recorder.start(path, video ? Recorder::Mode::VIDEO : Recorder::Mode::AUDIO,
                                 input.get(), vi, ai, &interrupt);
        if (ok) noteProgress();
        auto expected = RecordingState::Starting;
        if (ok) state.compare_exchange_strong(expected, RecordingState::Recording);
        while (ok) {
            std::unique_lock<std::mutex> lock(mutex);
            ready.wait(lock, [&] { return closing.load() || !queue.empty(); });
            if (queue.empty()) break;
            Item item = std::move(queue.front());
            queue.pop_front();
            lock.unlock();
            const auto start = steadyNowNs();
#ifdef FLUX_RECORD_PROBE
            if (video) RecordMetrics::delayWrite();
#endif
            ok = !interrupted(this);
#ifdef FLUX_RECORD_PROBE
            if (RecordMetrics::failWrite && RecordMetrics::writeCount.load() == 40) ok = false;
#endif
            if (ok) ok = recorder.writePacket(item.packet.get(), item.packet->stream_index);
            if (ok) noteProgress();
            const double ms = static_cast<double>(steadyNowNs() - start) / 1'000'000.0;
#ifdef FLUX_RECORD_PROBE
            if (video) {
                RecordMetrics::writes.record(ms);
                ++RecordMetrics::writeCount;
            }
#endif
            if (latency.enabled()) latency.record(ms);
            elapsed.store(recorder.getElapsedSeconds());
            size.store(recorder.getFileSize());
            lock.lock();
            budget.release(item.bytes, item.us, item.video);
            highWater.store(budget.highWater());
        }
        finish();
        if (!ok) {
            // Do not keep references from a failed write until the next recording.
            std::deque<Item> abandoned;
            std::lock_guard<std::mutex> lock(mutex);
            abandoned.swap(queue);
        }
        noteProgress(); // A timeout between packets must not itself cancel the trailer.
        const bool sealed = recorder.stop();
#ifdef FLUX_RECORD_PROBE
        if (video) RecordMetrics::closed = sealed;
#endif
        elapsed.store(0.0);
        size.store(0);
        done.store(true);
        if (!ok || !sealed) owner.reportError(state);
        else owner.publishState(state, RecordingState::Idle);
    }
};

RecordingService::RecordingService() = default;
RecordingService::~RecordingService() { joinWriters(); }

void RecordingService::request(bool video, bool start, const std::string& path) {
    std::lock_guard<std::mutex> lock(requestMutex_);
    auto& state = video ? status_.videoState : status_.audioState;
    const auto current = state.load();
    const bool active = current == RecordingState::Starting || current == RecordingState::Recording;
    if (active == start || current == RecordingState::Stopping) return;
    const Action action = video ? (start ? Action::StartVideo : Action::StopVideo)
                                : (start ? Action::StartAudio : Action::StopAudio);
    pendingRequests_.push_back({action, path, inputGeneration_});
    state.store(start ? RecordingState::Starting : RecordingState::Stopping);
    if (!start) readWake_.store(true);
}

void RecordingService::requestStartVideo(const std::string& path) { request(true, true, path); }
void RecordingService::requestStartAudio(const std::string& path) { request(false, true, path); }
void RecordingService::requestStopVideo() { request(true, false, {}); }
void RecordingService::requestStopAudio() { request(false, false, {}); }

void RecordingService::publishState(std::atomic<RecordingState>& state, RecordingState value) {
    std::lock_guard<std::mutex> lock(requestMutex_);
    const bool video = &state == &status_.videoState;
    for (const auto& req : pendingRequests_) {
        if (req.action == (video ? Action::StartVideo : Action::StartAudio)) return;
    }
    if (value == RecordingState::Idle && state.load() == RecordingState::Error) return;
    state.store(value);
}

void RecordingService::reportError(std::atomic<RecordingState>& state) {
#ifdef FLUX_RECORD_PROBE
    RecordMetrics::failed.store(true);
#endif
    publishState(state, RecordingState::Error);
    pendingErrors_.fetch_or(&state == &status_.videoState ? 1u : 2u);
}

void RecordingService::startWriter(bool video, const std::string& path, AVFormatContext* input) {
    auto& writer = video ? videoWriter_ : audioWriter_;
    auto& state = video ? status_.videoState : status_.audioState;
    if (writer && !writer->done.load()) {
        reportError(state);
        return;
    }
    writer = std::make_unique<Writer>(*this, video);
    if (!writer->start(input, path)) {
        writer.reset();
        reportError(state);
    }
}

void RecordingService::stopWriter(bool video) {
    auto& writer = video ? videoWriter_ : audioWriter_;
    auto& state = video ? status_.videoState : status_.audioState;
    if (!writer || writer->done.load()) {
        publishState(state, RecordingState::Idle);
        return;
    }
    auto expected = state.load();
    while ((expected == RecordingState::Starting || expected == RecordingState::Recording) &&
           !state.compare_exchange_weak(expected, RecordingState::Stopping)) {}
    writer->finish();
}

void RecordingService::finishForStreamReplacement() {
    {
        std::lock_guard<std::mutex> lock(requestMutex_);
        pendingRequests_.clear();
        readWake_.store(false);
        ++inputGeneration_;
    }
    stopWriter(true);
    stopWriter(false);
}

void RecordingService::joinWriters() {
    finishForStreamReplacement();
    // Stop/seek/quality replacement drain asynchronously without a deadline.
    // Only terminal close requests cooperative cancellation of a stalled sink.
    const auto deadline = steadyNowNs() + Writer::stallNs;
    if (videoWriter_) videoWriter_->exitDeadline.store(deadline);
    if (audioWriter_) audioWriter_->exitDeadline.store(deadline);
    videoWriter_.reset();
    audioWriter_.reset();
}

void RecordingService::processPendingRequests(AVFormatContext* input, bool allowStart) {
    std::vector<DemuxRecordingRequest> requests;
    {
        std::lock_guard<std::mutex> lock(requestMutex_);
        requests.swap(pendingRequests_);
        readWake_.store(false);
    }
    for (const auto& req : requests) {
        const bool video = req.action == Action::StartVideo || req.action == Action::StopVideo;
        const bool start = req.action == Action::StartVideo || req.action == Action::StartAudio;
        if (!start) stopWriter(video);
        else if (!input || !allowStart || req.inputGeneration != inputGeneration_)
            reportError(video ? status_.videoState : status_.audioState);
        else startWriter(video, req.outputPath, input);
    }
}

bool RecordingService::acceptingPackets() const {
    return (videoWriter_ && !videoWriter_->closing.load()) ||
           (audioWriter_ && !audioWriter_->closing.load());
}

bool RecordingService::backlogHigh() const {
    return (videoWriter_ && !videoWriter_->closing.load() && videoWriter_->highWater.load()) ||
           (audioWriter_ && !audioWriter_->closing.load() && audioWriter_->highWater.load());
}

void RecordingService::writeVideoPacket(AVPacket* packet, int index) {
    if (videoWriter_) videoWriter_->enqueue(packet, index);
}
void RecordingService::writeAudioPacket(AVPacket* packet, int index) {
    if (audioWriter_) audioWriter_->enqueue(packet, index);
}
} // namespace FluxPlayer
