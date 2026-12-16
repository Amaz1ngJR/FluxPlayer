#pragma once

/**
 * 播放期间的快捷键 → 意图映射。
 *
 * 只做“按键 → 意图”的纯映射，不持有窗口、控制器或播放器；执行侧由宿主完成。
 * 这样按键表可以脱离真实窗口单测，播放核心也不必再认识 Controller。
 */
enum class KeyIntent {
    None,
    Quit,            ///< ESC
    ToggleFullscreen,///< F
    TogglePlayPause, ///< Space
    SeekBackward,    ///< ←（16s）
    SeekForward,     ///< →（16s）
    ToggleMediaInfo, ///< I
    ToggleStats,     ///< S
    ToggleUiVisible, ///< H
    Screenshot,      ///< P
};

namespace KeyMap {
/// 与 GLFW 的按键码解耦：宿主负责把平台按键码换成这里的枚举。
enum class Key {
    Escape, F, Space, Left, Right, I, S, H, P, Unknown
};

/// 按键 → 意图（按下时）。未映射的键返回 KeyIntent::None。
KeyIntent intentFor(Key key);

/// ←/→ 的目标时间：向前不早于 0，向后不超过时长；时长未知（<=0）时只做下界钳制。
double seekTargetFor(KeyIntent intent, double currentTime, double duration);
}  // namespace KeyMap
