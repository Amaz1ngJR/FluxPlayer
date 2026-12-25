#pragma once

#include <optional>
#include <string>
#include <vector>

namespace FluxPlayer {

enum class TrackType { Audio, Subtitle };

struct TrackInfo {
    int index = -1; // 容器流索引，不是菜单位置
    TrackType type = TrackType::Audio;
    std::string language, title, codec;
    int channels = 0;
    bool isDefault = false;
    bool forced = false;
    bool supported = false;
    bool commentary = false;
};

constexpr int kTrackAuto = -2;
constexpr int kTrackOff = -1;

struct TrackSelection {
    int audioIndex = kTrackAuto;
    int subtitleIndex = kTrackAuto;
};

// 显式候选不可用时失败；过期的历史选择则回退自动选择。
std::optional<TrackSelection> selectTracks(const std::vector<TrackInfo>& tracks,
                                           TrackSelection overrides, TrackSelection saved,
                                           const std::string& preferredLanguage);
TrackSelection loadTrackPreferences(const std::string& path);
bool saveTrackPreferences(const std::string& path, int audioIndex, int subtitleIndex);

} // namespace FluxPlayer
