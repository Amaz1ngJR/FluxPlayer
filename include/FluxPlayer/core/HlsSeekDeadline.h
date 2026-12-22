#pragma once

#include "FluxPlayer/core/TimeUtils.h"
#include <algorithm>

namespace FluxPlayer {

// The demux worker opens multiple candidate inputs synchronously. Publish the
// same cutoff to each I/O operation, not to subsequent playback or other workers.
class HlsSeekDeadline {
public:
    explicit HlsSeekDeadline(bool enabled, int64_t requestedNs) : previous_(cutoff_) {
        if (enabled) {
            const auto start = requestedNs > 0 ? requestedNs : steadyNowNs();
            cutoff_ = limit(start + 8'000'000'000);
        }
    }
    ~HlsSeekDeadline() { cutoff_ = previous_; }
    HlsSeekDeadline(const HlsSeekDeadline&) = delete;
    HlsSeekDeadline& operator=(const HlsSeekDeadline&) = delete;

    static int64_t limit(int64_t deadline) {
        return cutoff_ ? std::min(cutoff_, deadline) : deadline;
    }
    static bool expired() { return cutoff_ && steadyNowNs() >= cutoff_; }
    static std::chrono::steady_clock::time_point limit(std::chrono::steady_clock::time_point deadline) {
        using Clock = std::chrono::steady_clock;
        if (!cutoff_) return deadline;
        const auto ticks = std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(cutoff_));
        return std::min(deadline, Clock::time_point(ticks));
    }

private:
    static inline thread_local int64_t cutoff_ = 0;
    int64_t previous_;
};

} // namespace FluxPlayer
