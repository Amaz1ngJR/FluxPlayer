#pragma once

#include "FluxPlayer/utils/HlsStreamResolver.h"
#include <algorithm>
#include <memory>
#include <string>

namespace FluxPlayer {

// Published by the demux thread as a single immutable snapshot. Only the opaque
// key, never the signed address or request credentials, goes into the LRU/UI.
struct WebPreviewSource {
    std::string key;
    std::string url, headers, cookies, proxy;
    std::shared_ptr<const class Mp4CacheData> blocks;
    std::shared_ptr<const HlsSeekIndex> index;
    bool hls = false;
    bool dashManifest = false;

    // One preview per independently addressable HLS segment. The progress
    // label and the eventual playback seek still use the exact cursor time.
    double previewTime(double seconds) const {
        if (!index || index->segments.empty()) return seconds;
        const auto& segments = index->segments;
        const auto next = std::upper_bound(segments.begin(), segments.end(), seconds,
            [](double t, const HlsSeekIndex::Segment& s) { return t < s.start; });
        return next == segments.begin() ? 0.0 : (next - 1)->start;
    }
};

} // namespace FluxPlayer
