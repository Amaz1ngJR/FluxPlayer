#pragma once
#include <atomic>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

/**
 * 写包耗时统计（P5 录制测量）。
 *
 * 目的：验证 demux 线程同步写包是否会拖慢供数，而不是凭感觉给它加线程。
 * 只在编译期开关打开或运行时显式启用时采集，实时路径仅做一次 steady_clock 读、
 * 一次数组写入与一次原子加，不分配、不打印。
 */
class WriteLatencyStats {
public:
    explicit WriteLatencyStats(bool enabled = false) : enabled_(enabled) {}

    /// 是否采集。默认关闭，避免影响正常播放。
    void setEnabled(bool enabled) { enabled_ = enabled; }
    bool enabled() const { return enabled_; }

    /// 记录一次写包耗时（毫秒）。容量满后按 2 倍扩容并保留已有样本。
    void record(double millis);

    struct Summary {
        size_t count = 0;
        double p50 = 0.0;
        double p95 = 0.0;
        double p99 = 0.0;
        double max = 0.0;
        double mean = 0.0;
    };

    /// 计算分位数（拷贝后排序，不阻塞实时写路径的调用方）。
    Summary summarize() const;

    /// 清空样本但保留启用状态。
    void reset();

private:
    std::atomic<bool> enabled_{false};
    mutable std::mutex mutex_;
    std::vector<double> samplesMs_;
};

namespace WriteLatency {
/// 把毫秒差值格式化为一行可解析的统计串（用于日志或探针输出）。
std::string format(const WriteLatencyStats::Summary& s);
}  // namespace WriteLatency
