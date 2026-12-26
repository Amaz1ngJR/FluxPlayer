#pragma once

#include "FluxPlayer/utils/PathUtils.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace FluxPlayer {

// Only the display label crosses the skin boundary. The original URL stays
// with the resolver and player, including any credentials required for playback.
struct OpeningSource {
    std::string label;
    bool network = false;
    bool bilibili = false;
};

inline OpeningSource describeOpeningSource(const std::string& path) {
    if (!isNetworkUrl(path) || hasUrlScheme(path, "file")) {
        const auto file = hasUrlScheme(path, "file") ? path.substr(0, path.find_first_of("?#")) : path;
        return {file.substr(file.find_last_of("/\\") + 1)};
    }

    const auto start = path.find("://") + 3;
    const auto end = path.find_first_of("/?#", start);
    auto host = path.substr(start, end - start);
    const auto at = host.rfind('@');
    if (at != std::string::npos) host.erase(0, at + 1);
    std::transform(host.begin(), host.end(), host.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto domain = host.substr(0, host.find(':'));
    const bool bili = isHttpUrl(path) && (domain == "bilibili.com" ||
        (domain.size() > 13 && domain.compare(domain.size()-13, 13, ".bilibili.com") == 0));
    if (!bili) return {path.substr(0, start) + host, true};

    if (host.compare(0, 4, "www.") == 0) host.erase(0, 4);
    // Keep only a public video identifier, never arbitrary signed path segments.
    if (end != std::string::npos && path.compare(end, 7, "/video/") == 0) {
        const auto pos = end + 7;
        const auto id = path.substr(pos, path.find_first_of("/?#", pos) - pos);
        if (id.size() > 2 && id.size() <= 24 && (id.compare(0,2,"BV")==0 || id.compare(0,2,"av")==0) &&
            std::all_of(id.begin()+2, id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }))
            host += "/video/" + id;
    }
    return {host, true, true};
}

} // namespace FluxPlayer
