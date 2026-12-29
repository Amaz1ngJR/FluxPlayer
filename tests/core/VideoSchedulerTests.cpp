// VideoScheduler：视频帧“等待/提交/丢弃”的纯决策。
#include "FluxPlayer/core/VideoScheduler.h"
#include "TestHarness.h"

#include <cmath>

using FrameDecision = ::FrameDecision;
namespace VS = VideoScheduler;

namespace {
VS::Input base(double pts, double clock) {
    VS::Input in;
    in.framePTS = pts;
    in.masterClock = clock;
    return in;
}
}  // namespace

TEST(Video_OnTimeFrameIsPresented) {
    auto in = base(10.0, 10.0);
    CHECK(VS::decide(in).decision == FrameDecision::Present);
    // 略早于主时钟同样直接呈现。
    CHECK(VS::decide(base(9.99, 10.0)).decision == FrameDecision::Present);
}

TEST(Video_EarlyFrameWaits) {
    auto in = base(10.5, 10.0);
    auto r = VS::decide(in);
    CHECK(r.decision == FrameDecision::Wait);
    CHECK(r.waitSeconds > 0.4 && r.waitSeconds <= 0.5);
}

TEST(Video_WaitUsesWallTimeAtPlaybackRate) {
    auto in = base(10.08, 10.0);
    in.playbackRate = 4.0;
    CHECK(std::abs(VS::decide(in).waitSeconds - 0.018) < 1e-6);
    in.playbackRate = 0.5;
    CHECK(std::abs(VS::decide(in).waitSeconds - 0.158) < 1e-6);
}

TEST(Video_SeekPresentationIgnoresSyncRules) {
    auto in = base(30.0, 0.0);  // 目标帧远在未来
    in.presentingSeek = true;
    CHECK(VS::decide(in).decision == FrameDecision::Present);

    // 倍速丢帧规则也不作用于定位目标帧。
    in.speedDrop = true;
    in.playbackRate = 4.0;
    CHECK(VS::decide(in).decision == FrameDecision::Present);
}

TEST(Video_LiveCatchupDropsLaggingFramesUpToLimit) {
    auto in = base(9.0, 10.0);  // 落后 1 秒
    in.isLive = true;
    in.maxCatchupDrops = 2;
    CHECK(VS::decide(in).decision == FrameDecision::DropCatchup);

    // 达到本轮上限后不再丢，避免单轮无限追赶。
    in.droppedThisTick = 2;
    CHECK(VS::decide(in).decision != FrameDecision::DropCatchup);
}

TEST(Video_NormalSpeedNonLiveDoesNotCatchupDrop) {
    auto in = base(9.0, 10.0);
    in.maxCatchupDrops = 5;
    CHECK(VS::decide(in).decision == FrameDecision::Present);
}

TEST(Video_FastPlaybackCoalescesDueFramesExceptSeek) {
    auto in = base(9.8, 10.0);
    in.playbackRate = 4.0;
    in.maxCatchupDrops = 8;
    CHECK(VS::decide(in).decision == FrameDecision::DropCatchup);
    in.presentingSeek = true;
    CHECK(VS::decide(in).decision == FrameDecision::Present);
    in.presentingSeek = false;
    in.framePTS = 10.5;
    CHECK(VS::decide(in).decision == FrameDecision::Wait);
}

TEST(Video_SpeedDropRespectsLimit) {
    auto in = base(10.0, 10.0);
    in.playbackRate = 4.0;
    in.speedDrop = true;
    in.maxSpeedDrops = 1;
    CHECK(VS::decide(in).decision == FrameDecision::DropSpeed);

    in.droppedThisTick = 1;
    CHECK(VS::decide(in).decision == FrameDecision::Present);
}

TEST(Video_SpeedDropIgnoredAtNormalRate) {
    auto in = base(10.0, 10.0);
    in.speedDrop = true;  // 调用方不应给出，但决策层也要自洽
    in.playbackRate = 1.0;
    CHECK(VS::decide(in).decision == FrameDecision::Present);
}

TEST(Video_LiveVideoOnlySuggestsClockRebase) {
    auto in = base(400.0, 10.0);
    in.isLive = true;
    in.hasAudio = false;
    auto r = VS::decide(in);
    CHECK(r.rebaseClockTo == 400.0);

    // 有音频时保持音频主时钟，不建议改写。
    in.hasAudio = true;
    CHECK(VS::decide(in).rebaseClockTo < 0.0);
}

TEST(Video_NonFinitePtsIsPresented) {
    auto in = base(0.0, 0.0);
    in.framePTS = std::nan("");
    CHECK(VS::decide(in).decision == FrameDecision::Present);
}

TEST(Video_DecisionIsDeterministic) {
    auto in = base(12.0, 10.0);
    in.isLive = true;
    in.playbackRate = 2.0;
    const auto a = VS::decide(in);
    const auto b = VS::decide(in);
    CHECK(a.decision == b.decision);
    CHECK(a.waitSeconds == b.waitSeconds);
    CHECK(a.rebaseClockTo == b.rebaseClockTo);
}
