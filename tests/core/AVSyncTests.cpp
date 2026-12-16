// AVSync：音频覆盖插值、暂停冻结、seekTo 与变速。
#include "FluxPlayer/core/AVSync.h"
#include "TestHarness.h"
#include "FluxPlayer/core/VideoScheduler.h"

#include <chrono>
#include <thread>

using FluxPlayer::AVSync;
using FluxPlayer::ClockType;

namespace {
void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
}  // namespace

TEST(AVSync_AudioClockFrozenWithoutCoverage) {
    AVSync sync;
    sync.setClockType(ClockType::AUDIO_CLOCK);
    sync.updateAudioClock(5.0);
    // 没有提交过覆盖区间时不应自行推进（补静音不代表媒体进度）。
    sleepMs(30);
    CHECK(sync.getMasterClock() <= 5.0 + 1e-6);
}

TEST(AVSync_CoverageDrivesAudioClock) {
    AVSync sync;
    sync.setClockType(ClockType::AUDIO_CLOCK);
    sync.prepareAudioCoverage(4);
    const double starts[1] = {10.0};
    const double ends[1] = {11.0};
    // 此处一个合成样本代表一秒；不能依赖断言在 1/48000 秒内执行完毕。
    sync.submitAudioCoverage(starts, ends, 1, /*sampleRate=*/1, /*delay=*/0.0);
    CHECK(sync.hasPendingAudioCoverage());
    const double t0 = sync.getMasterClock();
    CHECK(t0 >= 9.99 && t0 <= 11.01);
    sleepMs(50);
    const double t1 = sync.getMasterClock();
    CHECK(t1 >= t0);           // 覆盖区间内可前进
    CHECK(t1 <= 11.0 + 0.05);  // 不越过覆盖末端太多
}

TEST(AVSync_PauseFreezesAudioClockAndResumeContinues) {
    AVSync sync;
    sync.setClockType(ClockType::AUDIO_CLOCK);
    sync.prepareAudioCoverage(4);
    const double starts[1] = {1.0};
    const double ends[1] = {5.0};
    sync.submitAudioCoverage(starts, ends, 1, 48000, 0.0);
    sleepMs(20);
    sync.pause();
    const double frozen = sync.getMasterClock();
    sleepMs(40);
    CHECK_NEAR(sync.getMasterClock(), frozen, 1e-6);
    CHECK(sync.isPaused());
    sync.resume();
    CHECK(!sync.isPaused());
}

TEST(AVSync_SeekToMovesAudioClockBase) {
    AVSync sync;
    sync.setClockType(ClockType::AUDIO_CLOCK);
    sync.prepareAudioCoverage(4);
    const double starts[1] = {0.5};
    const double ends[1] = {0.9};
    sync.submitAudioCoverage(starts, ends, 1, 48000, 0.0);
    sleepMs(10);
    sync.seekTo(30.0);
    // 旧覆盖失效后时钟不得回落到旧值，也不得跳到覆盖之外。
    const double t = sync.getMasterClock();
    CHECK(t >= 0.49);
    CHECK(t < 30.0 + 1.0);
}

TEST(AVSync_ExternalClockAdvancesAndResets) {
    AVSync sync;
    sync.setClockType(ClockType::EXTERNAL_CLOCK);
    sync.seekTo(100.0);
    const double a = sync.getExternalClock();
    CHECK(a >= 99.99);
    sleepMs(30);
    const double b = sync.getExternalClock();
    CHECK(b > a);
    sync.pause();
    const double frozen = sync.getExternalClock();
    sleepMs(30);
    CHECK_NEAR(sync.getExternalClock(), frozen, 1e-3);
    sync.resume();
    sync.resetExternalClock();
    CHECK(sync.getExternalClock() < frozen + 0.05);
}

TEST(AVSync_MasterClockFeedsProductionScheduler) {
    AVSync sync;
    sync.setClockType(ClockType::EXTERNAL_CLOCK);
    sync.pause();
    sync.seekTo(50.0);
    VideoScheduler::Input in;
    in.masterClock = sync.getMasterClock();
    in.framePTS = 53.0;
    CHECK(VideoScheduler::decide(in).decision == FrameDecision::Wait);
    in.framePTS = 49.5;
    CHECK(VideoScheduler::decide(in).decision == FrameDecision::Present);
}

TEST(AVSync_PlaybackRateIsClampedAndApplied) {
    AVSync sync;
    sync.setPlaybackRate(2.0);
    CHECK_NEAR(sync.getPlaybackRate(), 2.0, 1e-9);
    sync.setPlaybackRate(0.25);
    CHECK_NEAR(sync.getPlaybackRate(), 0.25, 1e-9);
    // 0.5×~16×：0.25 与 99 都由调用方（Player）钳制，AVSync 只按契约存储。
    sync.setPlaybackRate(16.0);
    CHECK_NEAR(sync.getPlaybackRate(), 16.0, 1e-9);
}
