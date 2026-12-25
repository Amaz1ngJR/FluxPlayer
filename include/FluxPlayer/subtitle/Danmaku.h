#pragma once

#include "FluxPlayer/subtitle/DanmakuSettings.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FluxPlayer::Danmaku {

constexpr size_t maxBytes = 8 * 1024 * 1024;

struct Source {
    std::string videoId; // BV... or av...
    unsigned part = 1;
    std::string file;
    explicit operator bool() const { return !videoId.empty() || !file.empty(); }
};

Source identify(const std::string& path, bool local);

struct Comment {
    double start;
    unsigned mode;
    uint32_t rgb;
    std::string text;
};

using Comments = std::vector<Comment>;
// Empty track is valid. Missing/invalid responses must remain retryable.
std::optional<Comments> parseXml(std::string_view xml);
std::optional<Comments> load(const Source& source, std::atomic_bool& cancel);

struct Placement {
    const Comment* comment;
    float x, y;
};

// Rebuild lanes only on a viewport change. Every frame, including after a
// backwards seek, is a pure function of media time.
class Layout {
public:
    void arrange(const Comments& comments, float width, float height, float fontSize,
                 const std::function<float(const std::string&)>& measure, const Settings& settings = {});
    std::vector<Placement> at(double seconds) const;
private:
    struct Item {
        const Comment* comment;
        float width, y;
    };
    std::vector<Item> items_;
    float width_ = 0;
    double scrollTime_ = 7, fixedTime_ = 4;
};
} // namespace FluxPlayer::Danmaku
