// SeekState：请求目标、代际与分支就绪标志的线程安全边界。
#include "FluxPlayer/core/SeekCoordinator.h"
#include "TestHarness.h"

#include <thread>
#include <future>

TEST(SeekState_StaleCompletionCannotChangeNewestRequest) {
    SeekState st;
    std::promise<void> captured, release;
    auto gate = release.get_future();
    const auto a = st.begin(1.0, true, true);
    std::thread old([&] {
        captured.set_value();
        gate.wait();
        st.markDemuxReady(a);
        st.markVideoAligned(a, 1.04);
        st.markAudioAligned(a, 1.05);
    });
    captured.get_future().wait();
    const auto b = st.begin(2.0, true, true);
    const auto c = st.begin(3.0, true, true);
    release.set_value();
    old.join();
    CHECK(!st.markVideoAligned(b, 2.04));
    CHECK(!st.markAudioAligned(b, 2.05));
    auto snap = st.snapshot([](SeekState::Snapshot&) {});
    CHECK(snap.generation == c);
    CHECK(!snap.demuxReady && !snap.videoReady && !snap.audioReady);
    CHECK_NEAR(snap.uiTarget, 3.0, 1e-9);
    CHECK(st.markDemuxReady(c));
    CHECK(st.markVideoAligned(c, 3.04));
    CHECK(!st.markPresented(b));
    CHECK(st.pending());
    CHECK(st.markPresented(c));
    CHECK(!st.markPresented(c));
    CHECK(st.markAudioAligned(c, 3.05));
    CHECK(!st.pending());
    st.cancelAll();
    CHECK(!st.markVideoAligned(c, 9.0));
    CHECK_NEAR(st.uiTarget(), 3.05, 1e-9);
}

TEST(SeekState_BeginResetsAndAdvancesGeneration) {
    SeekState st;
    const uint64_t g1 = st.begin(30.0, /*hasVideo=*/true, /*hasAudio=*/true);
    CHECK(g1 != 0);
    CHECK_NEAR(st.uiTarget(), 30.0, 1e-9);
    CHECK(st.shouldIgnoreDuplicate(30.0, 120.0));  // 对齐未完成、目标相同 → 视为重复

    const uint64_t g2 = st.begin(31.0, true, true);
    CHECK(g2 == g1 + 1);
    CHECK(!st.shouldIgnoreDuplicate(30.0, 120.0));
}

TEST(SeekState_AudioPrerollWaitsForCurrentPresentation) {
    SeekState st;
    auto old = st.begin(1, true, true);
    auto id = st.begin(2, true, true);
    CHECK(!st.markAudioPrerolled(id));
    CHECK(st.markDemuxReady(id));
    CHECK(!st.markAudioPrerolled(old));
    CHECK(st.markAudioPrerolled(id));
    CHECK(!st.markAudioPrerolled(id));
    CHECK(!st.audioAligned());
    auto state = [&] { return st.snapshot([](SeekState::Snapshot& s) {
        s.hasVideoStream = s.hasAudioStream = true;
    }); };
    CHECK(!st.markPresented(id));
    CHECK(st.markVideoAligned(id));
    CHECK(!SeekCoordinator::canResumeAudio(state()));
    CHECK(st.markPresented(id));
    CHECK(SeekCoordinator::canResumeAudio(state()));
    auto paused = state();
    paused.isPaused = true;
    CHECK(!SeekCoordinator::canResumeAudio(paused));
    st.cancelAll();
    CHECK(!SeekCoordinator::canResumeAudio(state()));
}

TEST(SeekState_MissingStreamIsAlignedImmediately) {
    SeekState st;
    auto id = st.begin(5.0, /*hasVideo=*/true, /*hasAudio=*/false);
    st.markDemuxReady(id);
    st.markVideoAligned(id);
    // 无音频流时音频分支一开始就视为就绪，不等待不存在的数据。
    auto snap = st.snapshot([](SeekState::Snapshot&) {});
    CHECK(snap.audioReady);
}

TEST(SeekState_FieldsNeverHalfApplied) {
    SeekState st;
    auto id = st.begin(10.0, true, true);
    st.markDemuxReady(id);
    st.markVideoAligned(id);
    auto snap = st.snapshot([](SeekState::Snapshot& s) {
        s.hasVideoStream = true;
        s.hasAudioStream = true;
    });
    CHECK(snap.demuxReady);
    CHECK(snap.videoReady);
    CHECK(!snap.audioReady);
    CHECK_NEAR(snap.uiTarget, 10.0, 1e-9);
}

TEST(SeekState_CancelAllSkipsAlignment) {
    SeekState st;
    st.begin(0.0, true, true);
    st.cancelAll();
    CHECK(!st.shouldIgnoreDuplicate(99.0, 120.0));
    auto snap = st.snapshot([](SeekState::Snapshot& s) {
        s.hasVideoStream = true;
        s.hasAudioStream = true;
    });
    CHECK(snap.demuxReady && snap.videoReady && snap.audioReady);
}

TEST(SeekState_ConcurrentMarksAreSafe) {
    SeekState st;
    auto id = st.begin(1.0, true, true);
    std::thread a([&] { for (int i = 0; i < 1000; ++i) st.markDemuxReady(id); });
    std::thread b([&] { for (int i = 0; i < 1000; ++i) st.markVideoAligned(id); });
    std::thread c([&] { for (int i = 0; i < 1000; ++i) st.markAudioAligned(id); });
    std::thread d([&] { for (int i = 0; i < 1000; ++i) (void)st.shouldIgnoreDuplicate(1.0, 120.0); });
    a.join();
    b.join();
    c.join();
    d.join();
    auto snap = st.snapshot([](SeekState::Snapshot&) {});
    CHECK(snap.demuxReady && snap.videoReady && snap.audioReady);
}

TEST(SeekState_TimingIsGenerationScopedAndEmittedOnce) {
    SeekState st;
    const auto oldStart = FluxPlayer::steadyNowNs();
    const auto old = st.begin(1, true, false, oldStart, oldStart);
    const auto start = FluxPlayer::steadyNowNs();
    const auto id = st.begin(2, true, false, start, start);
    st.markDemuxStarted(old);
    st.setTimingPath(old, "stale");
    st.markDemuxStarted(id);
    st.setTimingPath(id, "hls-reuse");
    CHECK(st.markDemuxReady(id));
    const auto readBegin = FluxPlayer::steadyNowNs();
    st.recordPacketRead(id, readBegin, FluxPlayer::steadyNowNs(), true);
    CHECK(st.markVideoAligned(id, 2.02));
    CHECK(st.finishTiming(id, start, FluxPlayer::steadyNowNs(), 2.02).empty());
    CHECK(st.markPresented(id));
    CHECK(st.finishTiming(old, oldStart, FluxPlayer::steadyNowNs(), 1).empty());
    const auto line = st.finishTiming(id, start, FluxPlayer::steadyNowNs(), 2.02);
    CHECK(line.find("path=hls-reuse") != std::string::npos);
    CHECK(line.find("target=2.000000") != std::string::npos);
    CHECK(line.find("readIoMs=") != std::string::npos);
    CHECK(!st.timingActive());
    CHECK(st.finishTiming(id, start, FluxPlayer::steadyNowNs(), 2.02).empty());
}

TEST(SeekState_HlsCorruptionRetriesOnceAndNeverOverridesNewSeek) {
    SeekState st;
    using Action = SeekState::Corruption;
    const auto id = st.begin(12, true, true, 123, 124);
    st.markDemuxReady(id, true);
    CHECK(st.reportHlsCorruption(id) == Action::Retry);
    CHECK(st.reportHlsCorruption(id) == Action::Retry);
    double target = 0;
    int64_t started = 0;
    CHECK(!st.markVideoAligned(id, 12.1));
    CHECK(st.takeHlsRetry(target, started));
    CHECK(target == 12 && started == 123);
    CHECK(!st.takeHlsRetry(target, started));
    auto retry = st.begin(target, true, true, started, 145, true);
    st.markDemuxReady(retry, true);
    CHECK(st.reportHlsCorruption(retry) == Action::Exhausted);
    auto next = st.begin(30, true, true);
    st.markDemuxReady(next, true);
    CHECK(st.reportHlsCorruption(id) == Action::NotSeeking);
    CHECK(st.reportHlsCorruption(next) == Action::Retry);
    auto newer = st.begin(40, true, true);
    st.markDemuxReady(newer);
    CHECK(!st.takeHlsRetry(target, started));
    CHECK(st.reportHlsCorruption(newer) == Action::NotSeeking);
}

TEST(SeekState_HlsRetryDoesNotReviveCancelledOrAlignedTargets) {
    SeekState st;
    using Action = SeekState::Corruption;
    auto id = st.begin(1, true, true);
    st.markDemuxReady(id, true);
    CHECK(st.reportHlsCorruption(id) == Action::Retry);
    st.cancelAll();
    double target;
    int64_t start;
    CHECK(!st.takeHlsRetry(target, start));
    id = st.begin(2, true, true);
    st.markDemuxReady(id, true);
    CHECK(st.markVideoAligned(id, 2.01));
    CHECK(st.reportHlsCorruption(id) == Action::NotSeeking);
}
