#include "FluxPlayer/ui/PlaybackShortcuts.h"

#include <algorithm>
#include <cmath>

namespace KeyMap {

KeyIntent intentFor(Key key) {
    switch (key) {
    case Key::Escape: return KeyIntent::Quit;
    case Key::F:      return KeyIntent::ToggleFullscreen;
    case Key::Space:  return KeyIntent::TogglePlayPause;
    case Key::Left:   return KeyIntent::SeekBackward;
    case Key::Right:  return KeyIntent::SeekForward;
    case Key::I:      return KeyIntent::ToggleMediaInfo;
    case Key::S:      return KeyIntent::ToggleStats;
    case Key::H:      return KeyIntent::ToggleUiVisible;
    case Key::P:      return KeyIntent::Screenshot;
    case Key::Unknown: break;
    }
    return KeyIntent::None;
}

double seekTargetFor(KeyIntent intent, double currentTime, double duration) {
    constexpr double kStep = 16.0;
    if (!std::isfinite(currentTime)) return 0.0;
    if (intent == KeyIntent::SeekBackward) return std::max(0.0, currentTime - kStep);
    if (intent == KeyIntent::SeekForward) {
        const double forward = currentTime + kStep;
        // 时长未知时不做上界钳制；已知时长时不允许越过末尾。
        return duration > 0.0 ? std::min(duration, forward) : forward;
    }
    return currentTime;
}

}  // namespace KeyMap
