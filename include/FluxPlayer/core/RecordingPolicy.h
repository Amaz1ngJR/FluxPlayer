#pragma once
#include <cstdint>

namespace FluxPlayer {
enum class PauseRoute { Play, Park, RecordOnly };

inline PauseRoute recordingPause(bool paused, bool live, bool recording, bool seeking) {
    if (!paused || seeking || !recording) return PauseRoute::Play;
    return live ? PauseRoute::RecordOnly : PauseRoute::Park;
}

// Per writer, including the packet currently in writePacket. Concurrent A/V
// durations overlap; each track gets the same time limit, not half of it.
struct RecordingBudget {
    static constexpr uint64_t maxBytes = 32 * 1024 * 1024;
    static constexpr unsigned maxPackets = 4096;
    uint64_t maxUs = 16000000;
    uint64_t bytes = 0, duration[2]{};
    unsigned count = 0;

    bool highWater() const {
        return bytes >= maxBytes / 2 || count >= maxPackets / 2 ||
               duration[0] >= maxUs / 2 || duration[1] >= maxUs / 2;
    }

    bool reserve(uint64_t size, uint64_t us, bool video) {
        if (count >= maxPackets || size > maxBytes - bytes || us > maxUs - duration[video])
            return false;
        bytes += size;
        duration[video] += us;
        ++count;
        return true;
    }
    void release(uint64_t size, uint64_t us, bool video) {
        bytes -= size;
        duration[video] -= us;
        --count;
    }
};
} // namespace FluxPlayer
