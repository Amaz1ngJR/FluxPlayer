#pragma once

#include <optional>

/**
 * 播放期间的快捷键 → 意图映射。
 *
 * 只做“按键 → 意图”的纯映射，不持有窗口、控制器或播放器；执行侧由宿主完成。
 * 这样按键表可以脱离真实窗口单测，播放核心也不必再认识 Controller。
 */
enum class KeyIntent {
    None,
    Back,            ///< Esc：逐层返回
    ToggleFullscreen,///< F
    TogglePlayPause, ///< Space
    SeekBackward,
    SeekForward,
    VolumeUp,
    VolumeDown,
    ToggleMute,
    ToggleHelp,
    ToggleTracks,
    ToggleDanmaku,
    ToggleMediaInfo, ///< I
    ToggleStats,     ///< S
    ToggleUiVisible, ///< H
    Screenshot,      ///< P
};

namespace KeyMap {
/// 与 GLFW 的按键码解耦：宿主负责把平台按键码换成这里的枚举。
enum class Key {
    Escape, F, Space, Left, Right, Up, Down, M, Slash, T, D, I, S, H, P, Unknown
};

KeyIntent intentFor(Key key, bool shift = false, bool repeat = false, bool textInput = false);

enum class BackAction { Dismissed, LeaveFullscreen, Quit };
BackAction backAction(bool dismissedOverlay, bool fullscreen);

constexpr int kDefaultStep = 5;
constexpr int kLargeStep = 30;
int seekStep(int configured, bool shift);

/// ←/→ 的目标时间：向前不早于 0，向后不超过时长；时长未知（<=0）时只做下界钳制。
double seekTargetFor(KeyIntent intent, double currentTime, double duration, int step = kDefaultStep);

/// 合并短时间内的跳转；持续长按时也定期提交，避免一直等到松手。
class SeekBatch {
public:
    void add(KeyIntent intent, double currentTime, double duration, int step, double now);
    std::optional<double> takeDue(double now);
private:
    std::optional<double> target_;
    double first_ = 0.0;
    double last_ = 0.0;
};
}  // namespace KeyMap
