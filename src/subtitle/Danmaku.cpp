#include "FluxPlayer/subtitle/Danmaku.h"
#include "FluxPlayer/utils/PathUtils.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <regex>

extern "C" {
#include <libavutil/avstring.h>
}

namespace FluxPlayer::Danmaku {
namespace {
constexpr size_t maxComments = 30000;
using View = std::string_view;

bool number(View s, unsigned& value) {
    if (s.empty()) return false;
    const auto end = s.data() + s.size();
    const auto result = std::from_chars(s.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

View take(View& s, char delimiter) {
    const auto pos = s.find(delimiter);
    const auto field = s.substr(0, pos);
    s.remove_prefix(pos == View::npos ? s.size() : pos + 1);
    return field;
}

// Only the plain text of <d> elements is supported. Never expand DTDs or
// interpret advanced/script comments as markup or executable content.
std::string plainText(View text) {
    if (text.size() > 1024 || text.find('<') != View::npos) return {};
    std::string out;
    while (!text.empty()) {
        if (text.front() == '&') {
            const auto end = text.find(';');
            if (end == View::npos) return {};
            const auto entity = text.substr(0, end + 1);
            if (entity == "&amp;") out += '&';
            else if (entity == "&lt;") out += '<';
            else if (entity == "&gt;") out += '>';
            else if (entity == "&quot;") out += '"';
            else if (entity == "&apos;" || entity == "&#39;") out += '\'';
            else return {};
            text.remove_prefix(entity.size());
        } else {
            const auto* start = reinterpret_cast<const uint8_t*>(text.data());
            const auto* next = start;
            int32_t code;
            if (av_utf8_decode(&code, &next, start + text.size(), 0) < 0) return {};
            if (code < 32) out += ' ';
            else out.append(text.data(), next - start);
            text.remove_prefix(next - start);
        }
    }
    return out;
}

bool fixed(unsigned mode) { return mode == 4 || mode == 5; }
} // namespace

Source identify(const std::string& path, bool local) {
    if (local) {
        namespace fs = std::filesystem;
        if (path.empty() || path.find("://") != std::string::npos || path.find('\0') != std::string::npos) return {};
        auto file = fs::u8path(path);
        file.replace_extension(".xml");
        std::error_code ec;
        if (file != fs::u8path(path) && fs::is_regular_file(fs::symlink_status(file, ec)))
            return {{}, 1, file.u8string()};
        return {};
    }
    if (!isHttpUrl(path)) return {};
    View url(path);
    url.remove_prefix(url.find("://") + 3);
    url = take(url, '#');
    const auto route = take(url, '?');
    static const std::regex video(R"(^(?:(?:www|m)\.)?bilibili\.com/video/(BV[A-Za-z0-9]{10}|av[0-9]{1,18})/?$)");
    std::match_results<View::const_iterator> match;
    if (!std::regex_match(route.begin(), route.end(), match, video)) return {};
    Source result{match[1].str(), 1, {}};
    while (!url.empty()) {
        auto arg = take(url, '&');
        if (take(arg, '=') != "p") continue;
        if (!number(arg, result.part) || !result.part) return {};
        break;
    }
    return result;
}

std::optional<Comments> parseXml(View xml) {
    if (xml.size() > maxBytes || xml.find("<!") != View::npos) return {};
    const auto root = xml.find("<i>");
    const auto end = xml.find("</i>");
    if (root == View::npos || end == View::npos || end < root + 3) return {};
    xml = xml.substr(root + 3, end - root - 3);
    Comments result;
    while (result.size() < maxComments) {
        const auto pos = xml.find("<d p=\"");
        if (pos == View::npos) break;
        xml.remove_prefix(pos + 6);
        const auto close = xml.find("</d>");
        if (close == View::npos) return {};
        auto entry = xml.substr(0, close);
        xml.remove_prefix(close + 4);
        auto params = take(entry, '"');
        if (entry.empty() || entry.front() != '>') continue;
        entry.remove_prefix(1);
        auto time = take(params, ',');
        unsigned sec, fraction = 0, mode, rgb;
        if (!number(take(time, '.'), sec) || sec > 604800 || time.size() > 9 ||
            (!time.empty() && !number(time, fraction)) || !number(take(params, ','), mode) ||
            mode < 1 || mode > 6) continue;
        take(params, ','); // All lanes use a common font size.
        if (!number(take(params, ','), rgb) || rgb > 0xffffff) continue;
        auto text = plainText(entry);
        if (text.empty()) continue;
        result.push_back({sec + fraction / std::pow(10., time.size()), mode, rgb, std::move(text)});
    }
    std::stable_sort(result.begin(), result.end(), [](const Comment& a, const Comment& b) {
        return a.start < b.start;
    });
    return result;
}

void Layout::arrange(const Comments& comments, float width, float height, float fontSize,
                     const std::function<float(const std::string&)>& measure, const Settings& settings) {
    items_.clear();
    width_ = width;
    if (width <= 0 || height <= 0 || fontSize <= 0) return;
    const double speedFactor = 1.0 + (settings.speed - 3) * 0.2;
    scrollTime_ = 7.0 / speedFactor;
    fixedTime_ = 4.0 / speedFactor;
    const float pitch = fontSize * (settings.density == 0 ? 1.5f : settings.density == 1 ? 1.1f : 0.65f);
    const float available = std::max(0.f, height * settings.area / 100.f - fontSize - 12.f);
    const int count = std::min(96, 1 + int(available / pitch));
    const float spacing = count > 1 ? available / (count - 1) : 0;
    struct Lane { double clear = 0, next = 0; unsigned mode = 0; };
    std::vector<Lane> lanes(count);
    for (const auto& c : comments) {
        const auto w = measure(c.text);
        if (w <= 0 || w > width * (fixed(c.mode) ? 1.f : 2.f)) continue;
        const unsigned direction = c.mode <= 3 ? 1 : c.mode;
        for (int i = 0; i < count; ++i) {
            const int row = c.mode == 4 ? count - 1 - i : i;
            auto& lane = lanes[row];
            if (c.start < lane.clear) {
                if (fixed(c.mode) || lane.mode != direction || c.start < lane.next) continue;
                // A wider follower moves faster. Keep a gap at both edges.
                if (c.start + scrollTime_ * (width - fontSize) / (width + w) < lane.clear) continue;
            }
            items_.push_back({&c, w, 6.f + row * spacing});
            lane.mode = direction;
            lane.clear = c.start + (fixed(c.mode) ? fixedTime_ : scrollTime_);
            lane.next = c.start + scrollTime_ * (w + fontSize) / (width + w);
            break;
        }
    }
}

std::vector<Placement> Layout::at(double seconds) const {
    std::vector<Placement> visible;
    if (!std::isfinite(seconds)) return visible;
    auto it = std::lower_bound(items_.begin(), items_.end(), seconds - scrollTime_,
        [](const Item& item, double t) { return item.comment->start < t; });
    for (; it != items_.end() && it->comment->start <= seconds; ++it) {
        const auto age = seconds - it->comment->start;
        const auto mode = it->comment->mode;
        if (age >= (fixed(mode) ? fixedTime_ : scrollTime_)) continue;
        const float distance = float(age / scrollTime_) * (width_ + it->width);
        const float x = fixed(mode) ? (width_ - it->width) / 2 :
                        mode == 6 ? distance - it->width : width_ - distance;
        visible.push_back({it->comment, x, it->y});
    }
    return visible;
}
} // namespace FluxPlayer::Danmaku
