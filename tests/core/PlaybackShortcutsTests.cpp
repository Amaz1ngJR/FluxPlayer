// 播放快捷键映射：按键 → 意图、跳转目标钳制。
#include "FluxPlayer/ui/PlaybackShortcuts.h"
#include "TestHarness.h"

using KeyMap::Key;
using ::KeyIntent;

TEST(Shortcuts_EveryDocumentedKeyMapsToIntent) {
    CHECK(KeyMap::intentFor(Key::Escape) == KeyIntent::Quit);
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

TEST(Shortcuts_SeekBackwardClampsAtZero) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 20.0, 600.0), 4.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 5.0, 600.0), 0.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekBackward, 0.0, 0.0), 0.0, 1e-9);
}

TEST(Shortcuts_SeekForwardClampsAtDuration) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 20.0, 600.0), 36.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 595.0, 600.0), 600.0, 1e-9);
    // 时长未知（直播/纯流）不做上界钳制。
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::SeekForward, 595.0, 0.0), 611.0, 1e-9);
}

TEST(Shortcuts_NonSeekIntentKeepsPosition) {
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::TogglePlayPause, 42.0, 100.0), 42.0, 1e-9);
    CHECK_NEAR(KeyMap::seekTargetFor(KeyIntent::None, 42.0, 100.0), 42.0, 1e-9);
}
