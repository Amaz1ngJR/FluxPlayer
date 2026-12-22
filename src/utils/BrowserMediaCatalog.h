#pragma once

#include "FluxPlayer/utils/BrowserCapture.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <nlohmann/json.hpp>
extern "C" {
#include <libavutil/base64.h>
}

namespace FluxPlayer {

// Stable slots, independent of presentation order. Preview messages never
// create playable sources or supply credentials, URLs or protection flags.
struct BrowserCard {
    enum class Preview { Waiting, Loading, Failed, Deferred };
    static constexpr int width = 112, height = 63;
    ExtractedStream stream;
    std::vector<uint8_t> rgba;
    int videoWidth = 0, videoHeight = 0;
    double seconds = 0;
    bool playing = false, visible = false, background = false;
    std::string group;
    Preview preview = Preview::Waiting;
    uint64_t serial = 0;
    std::chrono::steady_clock::time_point browserUntil{};

    int rank() const {
        if (stream.webMedia != WebMediaState::Native && stream.cctvProtection == CctvProtectionMode::None) return -1;
        if (playing && visible) return 6;
        if (playing && !background) return 5;
        if (visible) return 4;
        if (stream.platform == "InlinePlaylist" || !stream.qualities.empty()) return 3;
        return background ? 0 : 1;
    }

    std::string label() const {
        std::string s;
        if (stream.cctvProtection != CctvProtectionMode::None) s = "[央视原生] ";
        else if (stream.webMedia == WebMediaState::Scheduling) s = "[需网页调度] ";
        else if (stream.webMedia == WebMediaState::Protected) s = "[暂不支持] ";
        if (playing) s += "▶ 正在播放 · ";
        else if (background) s += "后台/预加载 · ";
        if (rgba.empty() && stream.webMedia == WebMediaState::Native && stream.cctvProtection == CctvProtectionMode::None) {
            if (preview == Preview::Failed) s += "暂无预览，点击重试 · ";
            else if (preview == Preview::Deferred) s += "点击加载预览 · ";
            else s += preview == Preview::Loading ? "提取中 · " : "等待预览 · ";
        }
        const auto path = stream.videoUrl.substr(0, stream.videoUrl.find_first_of("?#"));
        if (stream.isDash) s += "DASH";
        else if (!stream.hlsSourceUrl.empty() || stream.platform == "InlinePlaylist") s += "HLS";
        else {
            auto ext = path.substr(path.find_last_of('.') + 1);
            for (char& c : ext) if (c >= 'a' && c <= 'z') c -= 32;
            s += (ext == "MP4" || ext == "WEBM" || ext == "MOV" || ext == "MPD") ? ext : "视频";
        }
        const int w = videoWidth ? videoWidth : stream.width, h = videoHeight ? videoHeight : stream.height;
        const double duration = seconds ? seconds : stream.duration;
        if (w > 0 && h > 0) s += " · " + std::to_string(w) + "×" + std::to_string(h);
        if (duration > 0 && duration < 1e8) {
            char time[32];
            const int t = static_cast<int>(duration);
            std::snprintf(time, sizeof(time), " · %d:%02d", t / 60, t % 60);
            s += time;
        }
        if (!stream.qualities.empty()) {
            s += " · " + std::to_string(stream.qualities.size()) + " 种画质";
            for (const auto& q : stream.qualities) if (q.formatId == stream.selectedFormatId) s += " · " + q.label;
        }
        if (!stream.title.empty()) s += " · " + stream.title;
        if (stream.platform == "BrowserCapture") s += " · " + path.substr(path.find("://") + 3);
        return s;
    }
};

class BrowserMediaCatalog {
public:
    std::vector<BrowserCard> cards;
    int pinned = -1;
    bool expanded = false;
    static constexpr int more = -1;

    std::vector<int> rows() const {
        std::vector<int> ids;
        for (size_t i = 0; i < cards.size(); ++i) ids.push_back(static_cast<int>(i));
        std::stable_sort(ids.begin(), ids.end(), [&](int a, int b) { return cards[a].rank() > cards[b].rank(); });
        if (ids.empty() || expanded) return ids;
        std::vector<std::string> groups;
        const int best = ids.front();
        ids.erase(std::remove_if(ids.begin(), ids.end(), [&](int id) {
            const auto& c = cards[id];
            const bool duplicate = !c.group.empty() && std::find(groups.begin(), groups.end(), c.group) != groups.end();
            if (!c.group.empty()) groups.push_back(c.group);
            return id != pinned && id != best && (duplicate || c.background || c.rank() < 0);
        }), ids.end());
        if (ids.size() < cards.size()) ids.push_back(more);
        return ids;
    }

    std::string label(int id) const {
        return id == more ? "展开其他画质、后台及受限媒体…" : std::to_string(id + 1) + ". " + cards[id].label();
    }

    bool receive(const std::string& message) {
        if (message.size() > 262144) return false;
        try {
            const auto j = nlohmann::json::parse(message);
            const auto kind = j.value("kind", "");
            if (kind == "capture-route") {
                *this = {};
                return true;
            }
            if (kind == "capture-card") {
                const auto url = j.at("url").get<std::string>();
                for (auto& c : cards) {
                    if (c.stream.originalUrl != j.value("page", "")) continue;
                    const bool player = c.stream.platform == "PlayerResponse" && !c.stream.mediaIdentity.empty() &&
                                        url == "player:" + c.stream.mediaIdentity;
                    const bool bili = c.stream.platform == "BilibiliBrowser" && url == "bilibili:main";
                    if (!player && !bili && c.stream.videoUrl != url) continue;
                    const auto group = j.value("group", "");
                    const int w = j.value("w", 0), h = j.value("h", 0);
                    const double duration = j.value("duration", 0.0);
                    const bool playing = j.value("playing", false), visible = j.value("visible", false);
                    const bool background = j.value("background", false);
                    if (j.contains("browserLoading")) {
                        c.browserUntil = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(j.value("browserLoading",false) ? 3200 : 0);
                    }
                    if (group.size() > 128 || w < 0 || h < 0 || w > 65536 || h > 65536 || duration < 0 || duration > 1e8) return false;
                    if (j.contains("pixels")) {
                        const auto pixels = j.at("pixels").get<std::string>();
                        constexpr int bytes = BrowserCard::width * BrowserCard::height * 4;
                        if (pixels.size() != bytes / 3 * 4 || pixels.find_first_of("=\0", 0, 2) != std::string::npos) return false;
                        std::vector<uint8_t> data(bytes);
                        if (av_base64_decode(data.data(), pixels.c_str(), bytes) != bytes) return false;
                        c.rgba = std::move(data);
                    }
                    c.group = group;
                    c.playing = playing;
                    c.visible = visible;
                    c.background = background;
                    // Page quality can differ from the player's chosen track.
                    if (w && h) { c.videoWidth = w; c.videoHeight = h; }
                    if (duration) c.seconds = duration;
                    return true;
                }
                return false;
            }
            ExtractedStream stream;
            if (!parseBrowserCapture(message, stream)) return false;
            for (auto& c : cards) {
                if (!sameBrowserCapture(c.stream, stream)) continue;
                if (stream.webMedia == WebMediaState::Native) stream.webMedia = c.stream.webMedia;
                if (stream.cctvProtection == CctvProtectionMode::None) stream.cctvProtection = c.stream.cctvProtection;
                if (stream.videoUrl != c.stream.videoUrl || stream.originalUrl != c.stream.originalUrl ||
                    stream.webMedia != c.stream.webMedia || stream.cctvProtection != c.stream.cctvProtection) {
                    c.serial = 0;
                    c.preview = BrowserCard::Preview::Waiting;
                    if (stream.qualities.empty()) c = {};
                }
                c.stream = std::move(stream);
                return true;
            }
            if (cards.size() >= 128) return false;
            cards.push_back({std::move(stream)});
            return true;
        } catch (const nlohmann::json::exception&) { return false; }
    }
};
} // namespace FluxPlayer
