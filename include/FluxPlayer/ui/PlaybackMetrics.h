#pragma once

#include "FluxPlayer/core/PlaybackTraffic.h"
#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace FluxPlayer {

class Player;

// Cumulative counters are sampled together. Use deltas only for interfaces
// present in both samples, including when Wi-Fi reconnects or a VPN changes.
struct PlaybackCounters {
    struct Link { uint64_t sent, received; };
    std::unordered_map<std::string, Link> links;
    double processSeconds = -1;
    int64_t residentBytes = -1;
    std::shared_ptr<const PlaybackTraffic> source;
    uint64_t mediaBytes = 0;
};

struct PlaybackMetrics {
    using Clock = std::chrono::steady_clock;
    struct Rates { double up = -1, down = -1; };
    static constexpr size_t historyLength = 30;
    std::deque<Rates> history;
    double cpu = -1, mediaRate = -1;
    int64_t residentBytes = -1;
    bool estimated = false;

    void sample(const Player& player);
    void sampleProcess();

    void update(PlaybackCounters now, Clock::time_point time) {
        const double seconds = std::chrono::duration<double>(time-last_).count();
        if (sampled_ && seconds <= 0) return;
        residentBytes = now.residentBytes;
        estimated = now.source && now.source->estimated;
        cpu = mediaRate = -1;
        if (sampled_ && seconds < 3.0) {
            // One fully occupied logical core corresponds to 100%.
            if (previous_.processSeconds >= 0 && now.processSeconds >= previous_.processSeconds)
                cpu = 100 * (now.processSeconds-previous_.processSeconds) / seconds;
            if (now.source && now.source == previous_.source && now.mediaBytes >= previous_.mediaBytes)
                mediaRate = (now.mediaBytes-previous_.mediaBytes) / seconds;
            Rates rates;
            for (const auto& [name, link] : now.links) {
                auto old = previous_.links.find(name);
                if (old == previous_.links.end() || link.sent < old->second.sent ||
                    link.received < old->second.received) continue;
                if (rates.up < 0) rates = {0,0};
                rates.up += (link.sent-old->second.sent) / seconds;
                rates.down += (link.received-old->second.received) / seconds;
            }
            if (history.size() == historyLength) history.pop_front();
            history.push_back(rates);
        } else {
            history.clear();
        }
        last_ = time;
        sampled_ = true;
        previous_ = std::move(now);
    }

private:
    bool sampled_ = false;
    Clock::time_point last_{};
    PlaybackCounters previous_;
};

} // namespace FluxPlayer
