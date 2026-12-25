#pragma once

#include <atomic>
#include <cstdint>

namespace FluxPlayer {

// One counter per input, shared by its audio/video readers and prefetch jobs.
// The UI never reads a worker-owned AVIOContext or a retired input's cursor.
struct PlaybackTraffic {
    explicit PlaybackTraffic(bool estimate = false) : estimated(estimate) {}
    const bool estimated;
    std::atomic<uint64_t> bytes{0};

    void add(int64_t count) {
        if (count > 0) bytes.fetch_add(static_cast<uint64_t>(count), std::memory_order_relaxed);
    }
};

} // namespace FluxPlayer
