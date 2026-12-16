#include "FluxPlayer/recorder/WriteLatencyStats.h"

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <string>

void WriteLatencyStats::record(double millis) {
    if (!enabled_ || millis < 0.0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    // 上限保护：长时间录制时不无限增长；超过 100 万样本后按 2 倍扩容仍可控。
    if (samplesMs_.size() >= 1'000'000) return;
    samplesMs_.push_back(millis);
}

namespace {
double percentile(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    const double pos = p * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(pos);
    const size_t hi = std::min(lo + 1, sorted.size() - 1);
    const double frac = pos - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}
}  // namespace

WriteLatencyStats::Summary WriteLatencyStats::summarize() const {
    Summary out;
    std::vector<double> copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        copy = samplesMs_;
    }
    if (copy.empty()) return out;
    std::sort(copy.begin(), copy.end());
    out.count = copy.size();
    out.p50 = percentile(copy, 0.50);
    out.p95 = percentile(copy, 0.95);
    out.p99 = percentile(copy, 0.99);
    out.max = copy.back();
    out.mean = std::accumulate(copy.begin(), copy.end(), 0.0) / static_cast<double>(copy.size());
    return out;
}

void WriteLatencyStats::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    samplesMs_.clear();
}

namespace WriteLatency {

std::string format(const WriteLatencyStats::Summary& s) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "count=%zu p50=%.3fms p95=%.3fms p99=%.3fms max=%.3fms mean=%.3fms",
                  s.count, s.p50, s.p95, s.p99, s.max, s.mean);
    return std::string(buf);
}

}  // namespace WriteLatency
