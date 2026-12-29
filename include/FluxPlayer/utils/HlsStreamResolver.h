#pragma once

#include "FluxPlayer/utils/MediaSource.h"
#include <memory>

struct AVIOContext;

namespace FluxPlayer {

struct HlsInitCache {
    std::string url;
    std::string dataUrl;
};

struct HlsSeekIndex {
    struct Segment {
        double start = 0.0;
        double duration = 0.0;
        std::string url;
    };
    std::string diagnostic;
    bool missingEndList = false;
    std::string sourceUrl;
    std::string header;
    std::string initMap;
    std::shared_ptr<HlsInitCache> initCache;
    int64_t mediaSequence = 0;
    double duration = 0.0;
    std::vector<Segment> segments;

    static HlsSeekIndex parse(const std::string& playlist, const std::string& url, double expectedDuration,
                              const std::string& effectiveUrl = {});
    std::string playlistAt(double relativeTarget, double& segmentStart, bool singleSegment = false) const;
};

// Parse actual master-playlist variants into the player's existing quality
// options. Network methods belong on an opening/quality worker, never the UI.
class HlsStreamResolver {
public:
    static std::string effectiveUrl(AVIOContext* io, const std::string& original);
    static std::vector<QualityOption> parseMaster(const std::string& playlist,
                                                 const std::string& masterUrl);
    static HlsSeekIndex loadSeekIndex(const ExtractedStream& stream, const std::atomic<bool>* cancelled, bool preferProxy,
                                      const std::atomic<uint64_t>* generation = nullptr, uint64_t expected = 0);
    static bool populate(ExtractedStream& stream, std::string& error,
                         const std::atomic<bool>* cancelled = nullptr);
    static bool select(ExtractedStream& stream, const std::string& formatId,
                       std::string& error, const std::atomic<bool>* cancelled = nullptr);
};

} // namespace FluxPlayer
