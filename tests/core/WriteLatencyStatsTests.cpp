// WriteLatencyStats：录制写包耗时统计（P5 测量基线）。
#include "FluxPlayer/recorder/WriteLatencyStats.h"
#include "TestHarness.h"

#include <string>

TEST(WriteLatency_DisabledRecordsNothing) {
    WriteLatencyStats stats(/*enabled=*/false);
    stats.record(1.0);
    stats.record(2.0);
    CHECK(stats.summarize().count == 0);
}

TEST(WriteLatency_RecordsAndComputesPercentiles) {
    WriteLatencyStats stats(/*enabled=*/true);
    // 1..100ms：p50≈50.5，p95≈95.05，max=100。
    for (int i = 1; i <= 100; ++i) stats.record(static_cast<double>(i));
    const auto s = stats.summarize();
    CHECK(s.count == 100);
    CHECK(s.p50 > 49.0 && s.p50 < 52.0);
    CHECK(s.p95 > 94.0 && s.p95 < 96.0);
    CHECK(s.p99 > 98.0 && s.p99 < 100.0);
    CHECK_NEAR(s.max, 100.0, 1e-9);
    CHECK(s.mean > 49.0 && s.mean < 52.0);
}

TEST(WriteLatency_NegativeAndEmptyAreSafe) {
    WriteLatencyStats stats(true);
    stats.record(-1.0);  // 无效样本被忽略
    CHECK(stats.summarize().count == 0);

    const auto empty = stats.summarize();
    CHECK(empty.p50 == 0.0 && empty.p95 == 0.0 && empty.max == 0.0);
}

TEST(WriteLatency_ResetClearsSamplesButKeepsEnabled) {
    WriteLatencyStats stats(true);
    stats.record(5.0);
    stats.reset();
    CHECK(stats.summarize().count == 0);
    CHECK(stats.enabled());
    stats.record(7.0);
    CHECK(stats.summarize().count == 1);
}

TEST(WriteLatency_FormatIsParseable) {
    WriteLatencyStats stats(true);
    stats.record(10.0);
    const std::string line = WriteLatency::format(stats.summarize());
    CHECK(line.find("count=1") != std::string::npos);
    CHECK(line.find("p95=") != std::string::npos);
    CHECK(line.find("max=") != std::string::npos);
}
