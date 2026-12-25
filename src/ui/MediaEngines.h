#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace FluxPlayer {

struct EngineActivity {
    // A missing reading is distinct from a measured idle engine.
    double decode = -1;
    double encode = -1;
};

// Apple PMGR reports time in the inactive state. Reject gaps, resets and
// counters running at an incompatible frequency. Sampling has a small skew.
struct EngineIdleSample {
    uint64_t ticks = 0;
    int64_t decode = -1, encode = -1;

    EngineActivity since(const EngineIdleSample& prev) const {
        if (!prev.ticks || ticks <= prev.ticks) return {};
        const double elapsed = static_cast<double>(ticks - prev.ticks);
        auto active = [elapsed](int64_t now, int64_t old) {
            if (old < 0 || now < old || !now) return -1.0;
            const double idle = (now - old) / elapsed;
            return idle > 1.01 ? -1.0 : std::max(0.0, (1.0 - idle) * 100.0);
        };
        return {active(decode, prev.decode), active(encode, prev.encode)};
    }
};

// Device queries can enter the driver. Only run them while the overlay is
// open, off the render thread, and never hold the lock during a driver call.
class MediaEngineMonitor {
public:
    MediaEngineMonitor();
    ~MediaEngineMonitor();
    EngineActivity latest();

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    EngineActivity activity_;
    std::chrono::steady_clock::time_point sampled_{};
    std::thread worker_;
};

} // namespace FluxPlayer
