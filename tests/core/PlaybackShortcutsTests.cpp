// 播放快捷键映射：按键 → 意图、跳转目标钳制。
#include "FluxPlayer/ui/PlaybackShortcuts.h"
#include "TestHarness.h"

using KeyMap::Key;
using ::KeyIntent;

TEST(Shortcuts_EveryDocumentedKeyMapsToIntent) {
    CHECK(KeyMap::intentFor(Key::Escape) == KeyIntent::Back);
    CHECK(KeyMap::intentFor(Key::Up) == KeyIntent::VolumeUp);
    CHECK(KeyMap::intentFor(Key::Down) == KeyIntent::VolumeDown);
    CHECK(KeyMap::intentFor(Key::M) == KeyIntent::ToggleMute);
    CHECK(KeyMap::intentFor(Key::D) == KeyIntent::ToggleDanmaku);
    CHECK(KeyMap::intentFor(Key::D, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::D, false, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::T) == KeyIntent::ToggleTracks);
    CHECK(KeyMap::intentFor(Key::Slash) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Slash, true) == KeyIntent::ToggleHelp);
    CHECK(KeyMap::intentFor(Key::F) == KeyIntent::ToggleFullscreen);
    CHECK(KeyMap::intentFor(Key::Space) == KeyIntent::TogglePlayPause);
    CHECK(KeyMap::intentFor(Key::Left) == KeyIntent::SeekBackward);
    CHECK(KeyMap::intentFor(Key::Right) == KeyIntent::SeekForward);
    CHECK(KeyMap::intentFor(Key::I) == KeyIntent::ToggleMediaInfo);
    CHECK(KeyMap::intentFor(Key::S) == KeyIntent::ToggleStats);
    CHECK(KeyMap::intentFor(Key::H) == KeyIntent::ToggleUiVisible);
    CHECK(KeyMap::intentFor(Key::P) == KeyIntent::Screenshot);
}

TEST(Shortcuts_UnknownKeyDoesNothing) {
    CHECK(KeyMap::intentFor(Key::Unknown) == KeyIntent::None);
}

TEST(Shortcuts_EscapeConsumesOneLayer) {
    using KeyMap::BackAction;
    CHECK(KeyMap::backAction(true, true) == BackAction::Dismissed);
    CHECK(KeyMap::backAction(true, false) == BackAction::Dismissed);
    CHECK(KeyMap::backAction(false, true) == BackAction::LeaveFullscreen);
    CHECK(KeyMap::backAction(false, false) == BackAction::Quit);
}

TEST(Shortcuts_TypingAndAutoRepeat) {
    CHECK(KeyMap::intentFor(Key::Escape, false, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Space, false, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Slash, true, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Left, true, true, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Escape, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::M, false, true) == KeyIntent::None);
    CHECK(KeyMap::intentFor(Key::Right, true, true) == KeyIntent::SeekForward);
}

TEST(Shortcuts_StepConfigurationAndShift) {
    CHECK(KeyMap::seekStep(5, false) == 5);
    CHECK(KeyMap::seekStep(16, false) == 16);
    CHECK(KeyMap::seekStep(-1, false) == 5);
    CHECK(KeyMap::seekStep(16, true) == 30);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 20, 600, 16), 4, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 580, 600, 30), 600, 1e-9);
}

TEST(Shortcuts_BatchAccumulatesWhileClockIsPaused) {
    KeyMap::SeekBatch batch;
    batch.add(KeyIntent::SeekForward, 40, 60, 5, 0.0);
    batch.add(KeyIntent::SeekForward, 40, 60, 30, 0.05);
    batch.add(KeyIntent::SeekBackward, 40, 60, 5, 0.10);
    CHECK(!batch.takeDue(0.16));
    CHECK_NEAR(batch.takeDue(0.20).value_or(-1), 55, 1e-9);
    CHECK(!batch.takeDue(0.40));
}

TEST(Shortcuts_LongPressFlushesWithoutRelease) {
    KeyMap::SeekBatch batch;
    for (int i = 0; i <= 8; ++i) {
        batch.add(KeyIntent::SeekForward, 10, 100, 5, i * 0.04);
        if (i < 8) CHECK(!batch.takeDue(i * 0.04));
    }
    CHECK_NEAR(batch.takeDue(0.32).value_or(-1), 55, 1e-9);
}

TEST(Shortcuts_SeekBackwardClampsAtZero) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 20.0, 600.0), 15.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 5.0, 600.0), 0.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 0.0, 0.0), 0.0, 1e-9);
}

TEST(Shortcuts_SeekForwardClampsAtDuration) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 20.0, 600.0), 25.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 595.0, 600.0), 600.0, 1e-9);
    // 时长未知（直播/纯流）不做上界钳制。
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 595.0, 0.0), 600.0, 1e-9);
}

TEST(Shortcuts_NonSeekIntentKeepsPosition) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::TogglePlayPause, 42.0, 100.0), 42.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::None, 42.0, 100.0), 42.0, 1e-9);
}
