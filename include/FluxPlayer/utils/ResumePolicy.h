#pragma once

#include "FluxPlayer/utils/HistoryStore.h"

#include <cmath>
#include <cstdio>
#include <limits>

namespace FluxPlayer::ResumePolicy {

inline bool validDuration(double duration) {
    return duration > 0 && duration <= (std::numeric_limits<int>::max)();
}

inline bool eligible(const HistoryEntry& entry) {
    return (entry.sourceType == HistorySourceType::LocalFile || entry.fileStamp == "vod") && validDuration(entry.duration) &&
           entry.lastPosition > 10 && entry.lastPosition <= entry.duration * 0.95;
}

inline double target(const HistoryEntry& previous, const HistoryEntry& current, int64_t modifiedAt) {
    if (!eligible(previous) || current.sourceType != previous.sourceType ||
        current.path != previous.path || current.fileStamp.empty() || !validDuration(current.duration) ||
        std::abs(current.duration - previous.duration) > 0.5 || previous.lastPosition > current.duration * 0.95)
        return 0;
    if (current.sourceType != HistorySourceType::LocalFile) {
        if (current.fileStamp != "vod" || previous.title != current.title ||
            current.uploader != previous.uploader || current.platform != previous.platform) return 0;
        if (current.sourceType == HistorySourceType::WebVideo &&
            (current.title.empty() || current.title == current.path)) return 0;
        return previous.lastPosition;
    }
    // 旧版没有文件标记：只接受播放后未修改、时长也匹配的文件。
    if (previous.fileStamp.empty()) {
        if (previous.lastPlayedAt <= 0 || modifiedAt > previous.lastPlayedAt) return 0;
    } else if (current.fileStamp != previous.fileStamp) {
        return 0;
    }
    return previous.lastPosition;
}

inline std::string formatTime(double seconds) {
    if (!validDuration(seconds)) return "--:--";
    const int total = static_cast<int>(seconds);
    char buffer[32];
    if (total >= 3600)
        std::snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d", total / 3600, total / 60 % 60, total % 60);
    else
        std::snprintf(buffer, sizeof(buffer), "%02d:%02d", total / 60, total % 60);
    return buffer;
}

} // namespace FluxPlayer::ResumePolicy
