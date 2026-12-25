#include "FluxPlayer/ui/PlaybackShortcuts.h"

#include <algorithm>
#include <cmath>

namespace KeyMap {

KeyIntent intentFor(Key key, bool shift, bool repeat, bool textInput) {
    if (textInput) return KeyIntent::None;
    if (repeat && key != Key::Left && key != Key::Right) return KeyIntent::None;
    switch (key) {
    case Key::Escape: return KeyIntent::Back;
    case Key::Up:     return KeyIntent::VolumeUp;
    case Key::Down:   return KeyIntent::VolumeDown;
    case Key::M:      return KeyIntent::ToggleMute;
    case Key::D:      return KeyIntent::ToggleDanmaku;
    case Key::T:      return KeyIntent::ToggleTracks;
    case Key::Slash:  return shift ? KeyIntent::ToggleHelp : KeyIntent::None;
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

BackAction backAction(bool dismissedOverlay, bool fullscreen) {
    if (dismissedOverlay) return BackAction::Dismissed;
    return fullscreen ? BackAction::LeaveFullscreen : BackAction::Quit;
}

int seekStep(int configured, bool shift) {
    if (shift) return kLargeStep;
    return configured == 16 ? 16 : kDefaultStep;
}

double seekTargetFor(KeyIntent intent, double currentTime, double duration, int step) {
    if (!std::isfinite(currentTime)) return 0.0;
    if (intent != KeyIntent::SeekBackward && intent != KeyIntent::SeekForward) return currentTime;
    const double target = std::max(0.0, currentTime + (intent == KeyIntent::SeekForward ? step : -step));
    return duration > 0.0 ? std::min(duration, target) : target;
}

void SeekBatch::add(KeyIntent intent, double currentTime, double duration, int step, double now) {
    if (!target_) first_ = now;
    target_ = seekTargetFor(intent, target_.value_or(currentTime), duration, step);
    last_ = now;
}

std::optional<double> SeekBatch::takeDue(double now) {
    if (!target_ || (now - last_ < 0.09 && now - first_ < 0.30)) return std::nullopt;
    const auto result = target_;
    target_.reset();
    return result;
}

}  // namespace KeyMap
