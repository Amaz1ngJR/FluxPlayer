// Seek 完成判定规则（P1 抽取的 SeekCoordinator）。
#include "FluxPlayer/core/SeekCoordinator.h"
#include "TestHarness.h"

TEST(Seek_AudioTrimOnlyDiscardsSamplesBeforeTarget) {
    CHECK(SeekCoordinator::audioTrimSamples(10, 10.01, 48000, 1024) == 480);
    CHECK(SeekCoordinator::audioTrimSamples(10, 10.01, 44100, 1024) == 441);
    CHECK(SeekCoordinator::audioTrimSamples(10, 11, 48000, 1024) == 1024);
    CHECK(SeekCoordinator::audioTrimSamples(10, 9, 48000, 1024) == 0);
}

using SeekCoordinator = ::SeekCoordinator;

namespace {

SeekCoordinator::Input readyInput() {
    SeekCoordinator::Input in;
    in.demuxReady = true;
    in.hasVideoStream = true;
    in.hasAudioStream = true;
    in.videoReady = true;
    in.audioReady = true;
    return in;
}

}  // namespace

TEST(Seek_CompletedWhenBothBranchesReady) {
    CHECK(SeekCoordinator::evaluate(readyInput(), 10.0, 10.0).decision ==
          SeekCoordinator::Decision::Completed);
}

TEST(Seek_IdleWhenNotStartedOrExited) {
    auto in = readyInput();
    in.shouldQuit = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Idle);

    in = readyInput();
    in.demuxReady = false;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Idle);

    in = readyInput();
    in.isLiveStream = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Idle);
}

TEST(Seek_WaitsForVideoAndAudio) {
    auto in = readyInput();
    in.videoReady = false;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);

    in = readyInput();
    in.audioReady = false;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);
}

TEST(Seek_MissingStreamIsSatisfied) {
    SeekCoordinator::Input in;
    in.demuxReady = true;
    in.hasVideoStream = true;
    in.videoReady = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Completed);

    in = SeekCoordinator::Input{};
    in.demuxReady = true;
    in.hasAudioStream = true;
    in.audioReady = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Completed);
}

TEST(Seek_AudioResumeRequiresPresentationUnlessVideoAbsentOrExhausted) {
    auto in = readyInput();
    in.audioReady = false;
    in.videoPresented = false;
    in.audioPrerolled = true;
    CHECK(!SeekCoordinator::canResumeAudio(in));
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);
    in.videoPresented = true;
    CHECK(SeekCoordinator::canResumeAudio(in));
    in.audioPrerolled = false;
    CHECK(!SeekCoordinator::canResumeAudio(in));
    in.audioPrerolled = true;
    in.videoPresented = in.videoReady = false;
    in.videoEnded = true;
    CHECK(SeekCoordinator::canResumeAudio(in));
    in.videoEnded = in.hasVideoStream = false;
    CHECK(SeekCoordinator::canResumeAudio(in));
    in.shouldQuit = true;
    CHECK(!SeekCoordinator::canResumeAudio(in));
}

TEST(Seek_VideoEndedCountsAsReady) {
    auto in = readyInput();
    in.videoReady = false;
    in.videoEnded = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Completed);
}

TEST(Seek_AudioDrainedSwitchesToExternalClock) {
    auto in = readyInput();
    in.audioReady = false;
    in.audioEnded = true;
    in.audioClockActive = true;
    auto r = SeekCoordinator::evaluate(in, 12.5, 11.0);
    CHECK(r.decision == SeekCoordinator::Decision::AudioDrained);
    CHECK_NEAR(r.externalPosition, 12.5, 1e-9);  // max(lastRendered, audioClock)

    in.audioClockActive = false;
    CHECK(SeekCoordinator::evaluate(in, 12.5, 11.0).decision ==
          SeekCoordinator::Decision::Completed);

    in.audioClockActive = true;
    in.videoEnded = true;
    CHECK(SeekCoordinator::evaluate(in, 12.5, 11.0).decision ==
          SeekCoordinator::Decision::Completed);
}

TEST(Seek_PausedWithBufferedAudioIsNotTimeout) {
    auto in = readyInput();
    in.audioReady = false;
    in.isPaused = true;
    in.audioBuffered = true;
    in.seekTimedOut = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);

    in.audioBuffered = false;
    in.audioPendingSubmit = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);

    in.audioPendingSubmit = false;
    in.audioCoveragePending = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Waiting);

    in.audioCoveragePending = false;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::TimedOut);
}

TEST(Seek_TimeoutOnlyWhenNotReady) {
    auto in = readyInput();
    in.audioReady = false;
    in.seekTimedOut = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::TimedOut);

    in = readyInput();
    in.seekTimedOut = true;
    CHECK(SeekCoordinator::evaluate(in, 0, 0).decision == SeekCoordinator::Decision::Completed);
}

TEST(Seek_DuplicatePendingTarget) {
    auto in = readyInput();
    in.audioReady = false;
    CHECK(SeekCoordinator::isDuplicatePending(in, 30.0, 30.0005));

    in = readyInput();
    CHECK(!SeekCoordinator::isDuplicatePending(in, 30.0, 30.0));

    in = readyInput();
    in.videoReady = false;
    CHECK(!SeekCoordinator::isDuplicatePending(in, 30.0, 31.0));
}

// 拖动到超出时长的目标（或时长未知）再拖回有效位置：必须先钳制再判重，
// 否则钳制后的目标会与上一条待处理目标相同而被整体丢弃。
TEST(Seek_ClampHappensBeforeDuplicateCheck) {
    // 上一条请求已按时长钳到 10.031s 的末尾。
    const double pending = 10.031;
    // 用户把滑块拖到 20：钳制后等于 pending —— 这一次确实应当判为重复（无意义的目标）。
    CHECK_NEAR(SeekCoordinator::clampTarget(20.0, pending), pending, 1e-9);
    // 用户随后拖回 8：目标不同，不能被当作重复吞掉。
    const double clampedBack = SeekCoordinator::clampTarget(8.0, pending);
    CHECK_NEAR(clampedBack, 8.0, 1e-9);
    auto in = readyInput();
    in.videoReady = false;
    CHECK(!SeekCoordinator::isDuplicatePending(in, clampedBack, pending));
}

TEST(Seek_ClampHandlesUnknownDurationAndNegative) {
    CHECK_NEAR(SeekCoordinator::clampTarget(12.0, 0.0), 12.0, 1e-9);  // 时长未知
    CHECK_NEAR(SeekCoordinator::clampTarget(-3.0, 10.0), 0.0, 1e-9);  // 负目标
    CHECK_NEAR(SeekCoordinator::clampTarget(15.0, 10.0), 10.0, 1e-9);
}

// 落在时长端点的目标不能按重复目标丢弃：拖动从“末尾外”回到“中间”时，
// 首个中间值可能恰好等于被钳制后的端点值，丢弃它会让后半段手势整体失效。
TEST(Seek_DurationEdgeTargetIsNotIgnored) {
    const double duration = 10.031;
    const double clampedEnd = SeekCoordinator::clampTarget(20.0, duration);
    CHECK(SeekCoordinator::isAtDurationEdge(clampedEnd, duration));

    auto in = readyInput();
    in.videoReady = false;  // 上一条仍在对齐中
    CHECK(SeekCoordinator::isDuplicatePending(in, clampedEnd, clampedEnd));
    // 但端点目标必须放行。
    CHECK(!SeekCoordinator::shouldIgnoreDuplicate(in, clampedEnd, clampedEnd, duration));

    // 非端点目标的真正重复投递仍应忽略（不打断 HLS I/O）。
    CHECK(SeekCoordinator::shouldIgnoreDuplicate(in, 5.0, 5.0, duration));

    // 时长未知时不使用该豁免。
    CHECK(SeekCoordinator::shouldIgnoreDuplicate(in, clampedEnd, clampedEnd, 0.0));
}

// 一次定位正在等待对齐时，播放器不能仅因为“当前时间已是时长”就认定自然结束：
// 越界目标被钳到末尾、用户又拖回中间时，必须先让新目标生效。
TEST(Seek_EofMustWaitForPendingSeek) {
    // 没有待完成的定位且已到末尾 → 自然结束。
    CHECK(SeekCoordinator::shouldStopAtEof(/*pendingSeek=*/false, /*atDuration=*/true));
    // 有定位在等待 → 不结束，先让新目标生效。
    CHECK(!SeekCoordinator::shouldStopAtEof(/*pendingSeek=*/true, /*atDuration=*/true));
    // 未到末尾 → 不结束。
    CHECK(!SeekCoordinator::shouldStopAtEof(/*pendingSeek=*/false, /*atDuration=*/false));
    CHECK(!SeekCoordinator::shouldStopAtEof(/*pendingSeek=*/true, /*atDuration=*/false));
}
