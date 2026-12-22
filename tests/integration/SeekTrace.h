#pragma once

#include "FluxPlayer/core/TimeUtils.h"
#include <atomic>
#include <cstdio>

// One player per probe process. Only the control thread allocates slots, and
// never reuses them. Writers of t2/t3/ta already hold audioCallbackMutex_.
// Read details only after playback stops; driver polls atomic counters only.
namespace FluxPlayer::Probe {
inline bool forcePacketPipeline = false;
inline std::atomic<bool> prerollFaultInjected{false};
inline std::atomic<bool> packetPipelineUsed{false};
inline bool disablePreroll = false, forceSoftwareVideo = false;
inline bool disableNativeSeek = false, failNativeSeek = false, checkSeekPixels = false;
struct Sample {
    bool pixelsChecked = false;
    int64_t draw = 0;
    int64_t preroll = 0;
    int64_t t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, ta = 0;
    double target = -1, queued = -1, presented = -1, audio = -1;
    int serial = -1;
    uint64_t epoch = 0;
};
inline Sample samples[512];
inline unsigned used = 0;
inline Sample* current = nullptr;
inline std::atomic<unsigned> presentedCount{0};
inline std::atomic<unsigned> audioCount{0};
inline std::atomic<bool> firstAudio{false};
inline bool failFlush = false;
inline bool headless = false;
inline bool stallInput = false;
inline std::atomic<bool> hlsRollback{false};
inline std::atomic<bool> refreshHlsOnce{false};
inline std::atomic<bool> stalled{false};
inline bool flushRejected = false;
inline std::atomic<double> lastTarget{-1};
inline std::atomic<bool> firstFrame{false}, eof{false};
inline void begin(int64_t start, int64_t command, double target) {
    current = used < 512 ? &samples[used] : nullptr;
    ++used;
    if (current) {
        current->t0 = start;
        current->t1 = command;
        current->target = target;
    }
}
inline void present(int64_t start, int64_t now, double pts) {
    firstFrame.store(true);
    if (!current || current->t0 != start || current->t4) return;
    current->t4 = now;
    current->presented = pts;
    lastTarget.store(current->target);
    presentedCount.fetch_add(1);
}
inline void dump() {
    for (unsigned i = 0; i < used && i < 512; ++i) {
        const auto& s = samples[i];
        std::printf("TRACE id=%u target=%.6f serial=%d epoch=%llu queued=%.6f presented=%.6f audio=%.6f "
                    "t0=%lld t1=%lld t2=%lld t3=%lld t4=%lld ta=%lld\n", i + 1, s.target,
                    s.serial, static_cast<unsigned long long>(s.epoch), s.queued, s.presented, s.audio,
                    (long long)s.t0, (long long)s.t1, (long long)s.t2, (long long)s.t3,
                    (long long)s.t4, (long long)s.ta);
        if (s.draw) std::printf("DRAW id=%u submitted=%lld\n", i + 1, (long long)s.draw);
        if (s.preroll) std::printf("PREROLL id=%u audio=%lld\n", i + 1, (long long)s.preroll);
    }
}
} // namespace FluxPlayer::Probe
