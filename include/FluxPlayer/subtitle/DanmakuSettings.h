#pragma once

#include "FluxPlayer/utils/SettingsParsing.h"

namespace FluxPlayer::Danmaku {

struct Settings {
    int area = 100;
    int density = 0; // 0 normal, 1 compact, 2 allow overlap
    int opacity = 80;
    int fontScale = 100;
    int speed = 3;
};

// INI and slider events use the same ranges and snapping rules.
struct Field {
    const char* key;
    int Settings::*member;
    int min, max, step;

    bool assign(Settings& settings, const std::string& value) const {
        double parsed;
        if (!SettingsParsing::parseClampedDouble(value, min, max, parsed)) return false;
        settings.*member = min + int(std::round((parsed - min) / step)) * step;
        return true;
    }
};

inline constexpr Field area{"danmakuArea", &Settings::area, 20, 100, 20};
inline constexpr Field density{"danmakuDensity", &Settings::density, 0, 2, 1};
inline constexpr Field opacity{"danmakuOpacity", &Settings::opacity, 10, 100, 1};
inline constexpr Field fontScale{"danmakuFontScale", &Settings::fontScale, 50, 175, 1};
inline constexpr Field speed{"danmakuSpeed", &Settings::speed, 1, 5, 1};
inline constexpr Field fields[] = {area, density, opacity, fontScale, speed};

} // namespace FluxPlayer::Danmaku
