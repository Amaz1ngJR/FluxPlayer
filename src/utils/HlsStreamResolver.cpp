#include "FluxPlayer/utils/HlsStreamResolver.h"
#include "FluxPlayer/core/HlsSeekDeadline.h"
#include "FluxPlayer/utils/PathUtils.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/Logger.h"

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
#include <libavutil/base64.h>
#include <libavutil/opt.h>
#include <libavutil/mem.h>
}
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>

namespace FluxPlayer {
namespace {
std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}
std::string withoutQuery(const std::string& url) { return url.substr(0, url.find_first_of("?#")); }
std::string resolve(const std::string& base, const std::string& reference) {
    if (reference.empty() || reference.find_first_of("\r\n") != std::string::npos) return "";
    std::string result;
    if (isHttpUrl(reference)) result = reference;
    else {
        const auto scheme = base.find("://");
        if (scheme == std::string::npos) return "";
        if (reference.compare(0, 2, "//") == 0) return base.substr(0, scheme + 1) + reference;
        if (reference.find(':') < reference.find_first_of("/?#")) return "";
        const auto hostEnd = base.find_first_of("/?#", scheme + 3);
        const auto origin = base.substr(0, hostEnd);
        const auto cleanBase = withoutQuery(base);
        if (reference[0] == '/') result = origin + reference;
        else if (reference[0] == '?') result = cleanBase + reference;
        else {
            const auto pathStart = cleanBase.find('/', scheme + 3);
            const auto slash = cleanBase.rfind('/');
            result = (pathStart == std::string::npos ? origin + "/" : cleanBase.substr(0, slash + 1)) + reference;
        }
    }
    // Remove dot segments in the path only; never rewrite signed query strings.
    const auto pathStart = result.find_first_of("/?#", result.find("://") + 3);
    if (pathStart == std::string::npos || result[pathStart] != '/') return result;
    const auto pathEnd = result.find_first_of("?#", pathStart);
    const auto path = result.substr(pathStart, pathEnd == std::string::npos ? pathEnd : pathEnd - pathStart);
    std::vector<std::string> parts;
    std::istringstream input(path);
    std::string part;
    while (std::getline(input, part, '/')) {
        if (part == "..") { if (!parts.empty()) parts.pop_back(); }
        else if (part != "." && !part.empty()) parts.push_back(part);
    }
    std::string normalized = result.substr(0, pathStart);
    for (const auto& item : parts) normalized += "/" + item;
    if (parts.empty() || path.back() == '/') normalized += "/";
    if (pathEnd != std::string::npos) normalized += result.substr(pathEnd);
    return normalized;
}

std::map<std::string, std::string> attributes(const std::string& line) {
    std::map<std::string, std::string> result;
    size_t pos = line.find(':') + 1;
    while (pos < line.size()) {
        while (pos < line.size() && (line[pos] == ',' || std::isspace(static_cast<unsigned char>(line[pos])))) ++pos;
        const auto equals = line.find('=', pos);
        if (equals == std::string::npos) break;
        const auto name = trim(line.substr(pos, equals - pos));
        pos = equals + 1;
        std::string value;
        if (pos < line.size() && line[pos] == '"') {
            const auto end = line.find('"', pos + 1);
            if (end == std::string::npos) return {};
            value = line.substr(pos + 1, end - pos - 1);
            pos = end + 1;
        } else {
            const auto end = line.find(',', pos);
            value = trim(line.substr(pos, end == std::string::npos ? end : end - pos));
            pos = end == std::string::npos ? line.size() : end;
        }
        result[name] = value;
        if (pos < line.size() && line[pos] == ',') ++pos;
    }
    return result;
}
int64_t number(const std::string& value) {
    if (value.empty() || value.size() > 15 || !std::all_of(value.begin(), value.end(),
            [](unsigned char c) { return std::isdigit(c); })) return 0;
    try { return std::stoll(value); } catch (...) { return 0; }
}
std::string idFor(const QualityOption& q) {
    const auto clean = withoutQuery(q.videoUrl);
    const auto path = clean.find('/', clean.find("://") + 3);
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : clean.substr(path == std::string::npos ? clean.size() : path)) {
        hash ^= c; hash *= 1099511628211ULL;
    }
    return "browser-hls-" + std::to_string(q.width) + "x" + std::to_string(q.height) + "-" +
        std::to_string(q.bandwidth) + "-" + std::to_string(hash);
}

struct Request {
    const std::atomic<bool>* cancelled;
    std::chrono::steady_clock::time_point deadline;
    const std::atomic<uint64_t>* generation = nullptr;
    uint64_t expected = 0;
    static int interrupt(void* opaque) {
        const auto& self = *static_cast<Request*>(opaque);
        return (self.generation && self.generation->load(std::memory_order_acquire) != self.expected) ||
            (self.cancelled && self.cancelled->load(std::memory_order_acquire)) ||
            std::chrono::steady_clock::now() >= self.deadline;
    }
};
bool readPlaylist(const std::string& url, const ExtractedStream& stream, Request& request, std::string& text,
                  std::string& effective, bool preferProxy = false, bool fullManifest = false) {
    if (!isHttpUrl(url) || Request::interrupt(&request)) return false;
    const auto& config = Config::getInstance().get();
    const bool proxy = config.proxyEnabled && !config.httpProxy.empty();
    for (int route = 0; route < (proxy ? 2 : 1); ++route) {
        AVDictionary* options = nullptr;
        av_dict_set(&options, "headers", stream.headers.c_str(), 0);
        if (!stream.httpCookies.empty()) av_dict_set(&options, "cookies", stream.httpCookies.c_str(), 0);
        av_dict_set(&options, "rw_timeout", "3000000", 0);
        // An index requires the entire small manifest, never a byte range.
        if (fullManifest) av_dict_set(&options, "seekable", "0", 0);
        const bool useProxy = proxy && (preferProxy ? route == 0 : route != 0);
        av_dict_set(&options, "http_proxy", useProxy ? config.httpProxy.c_str() : "", 0);
        // A playlist cannot introduce local/file/pipe protocols via redirects.
        av_dict_set(&options, "protocol_whitelist", "http,https,tcp,tls,httpproxy", 0);
        AVIOContext* io = nullptr;
        AVIOInterruptCB interrupt{Request::interrupt, &request};
        const int opened = avio_open2(&io, url.c_str(), AVIO_FLAG_READ, &interrupt, &options);
        av_dict_free(&options);
        if (opened < 0) { if (io) avio_closep(&io); continue; }
        effective = HlsStreamResolver::effectiveUrl(io, url);
        text.clear();
        char buffer[4096];
        constexpr size_t limit = 1024 * 1024;
        int count = 0;
        while (text.size() <= limit && !Request::interrupt(&request) &&
               (count = avio_read(io, reinterpret_cast<unsigned char*>(buffer), sizeof buffer)) > 0)
            text.append(buffer, count);
        avio_closep(&io);
        if ((count == 0 || count == AVERROR_EOF) && text.size() <= limit &&
            !Request::interrupt(&request) && text.compare(0, 7, "#EXTM3U") == 0) return true;
    }
    return false;
}

bool compatible(QualityOption& q, const ExtractedStream& stream) {
    q.headers = stream.headers;
    if (stream.cctvProtection != CctvProtectionMode::None && !q.codecs.empty() &&
        q.codecs.find("avc1") == std::string::npos && q.codecs.find("avc3") == std::string::npos) return false;
    return isHttpUrl(q.videoUrl);
}
void useQuality(ExtractedStream& stream, const QualityOption& q) {
    stream.videoUrl = q.videoUrl;
    stream.audioUrl.clear();
    stream.isDash = false; // HLS is demuxed natively, including the CCTV transform.
    stream.width = q.width;
    stream.height = q.height;
    stream.selectedFormatId = q.formatId;
}
}

std::string HlsStreamResolver::effectiveUrl(AVIOContext* io, const std::string& original) {
    uint8_t* location = nullptr;
    if (!io || av_opt_get(io, "location", AV_OPT_SEARCH_CHILDREN, &location) < 0 || !location)
        return original;
    std::string result(reinterpret_cast<const char*>(location));
    av_free(location);
    return isHttpUrl(result) ? result : original;
}

HlsSeekIndex HlsSeekIndex::parse(const std::string& playlist, const std::string& url, double expectedDuration,
                                 const std::string& effectiveUrl) {
    const auto& base = effectiveUrl.empty() ? url : effectiveUrl;
    HlsSeekIndex index;
    bool finished = false, gotTargetDuration = false;
    auto summary = [&] {
        return " segments=" + std::to_string(index.segments.size()) +
            " sequence=" + std::to_string(index.mediaSequence) +
            " duration=" + std::to_string(index.duration) +
            " expected=" + std::to_string(expectedDuration) +
            " endList=" + std::to_string(finished);
    };
    auto reject = [&](const std::string& reason) {
        HlsSeekIndex failed;
        failed.diagnostic = reason + summary();
        return failed;
    };
    if (!isHttpUrl(url) || playlist.size() > 1024 * 1024 || playlist.compare(0, 7, "#EXTM3U") != 0 ||
        !std::isfinite(expectedDuration) || !(expectedDuration > 0.0)) return reject("invalid-input");
    index.sourceUrl = url;
    index.header = "#EXTM3U\n#EXT-X-PLAYLIST-TYPE:VOD\n";
    double pendingDuration = 0.0;
    std::istringstream lines(playlist);
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty() || line == "#EXTM3U") continue;
        if (finished) return reject("after-endlist");
        if (line == "#EXT-X-ENDLIST") { finished = true; continue; }
        if (line.rfind("#EXT-X-TARGETDURATION:", 0) == 0) {
            if (gotTargetDuration || number(line.substr(22)) <= 0) return reject("target-duration");
            gotTargetDuration = true;
            index.header += line + "\n";
        } else if (line.rfind("#EXT-X-VERSION:", 0) == 0 || line == "#EXT-X-INDEPENDENT-SEGMENTS") {
            index.header += line + "\n";
        } else if (line.rfind("#EXT-X-MEDIA-SEQUENCE:", 0) == 0) {
            const auto sequence = line.substr(22);
            if (!index.segments.empty() || sequence.empty() || sequence.size() > 15 ||
                !std::all_of(sequence.begin(), sequence.end(), [](unsigned char c) { return std::isdigit(c); })) return reject("media-sequence");
            index.mediaSequence = number(sequence);
        } else if (line == "#EXT-X-PLAYLIST-TYPE:VOD" || line.rfind("#EXT-X-ALLOW-CACHE:", 0) == 0 ||
                   line.rfind("#EXT-X-START:", 0) == 0) {
            continue;
        } else if (line.rfind("#EXT-X-MAP:", 0) == 0) {
            auto attrs = attributes(line);
            if (attrs.size() != 1 || !attrs.count("URI")) return reject("map-attributes");
            const auto mapUrl = resolve(base, attrs["URI"]);
            if (!isHttpUrl(mapUrl) || mapUrl.find_first_of("\"\r\n") != std::string::npos) return reject("map-url");
            if ((!index.segments.empty() || !index.initMap.empty()) && index.initMap != mapUrl) return reject("map-changed");
            index.initMap = mapUrl;
        } else if (line.rfind("#EXTINF:", 0) == 0) {
            if (pendingDuration > 0.0) return reject("missing-uri");
            const auto value = line.substr(8, line.find(',') - 8);
            std::istringstream decimal(value);
            decimal.imbue(std::locale::classic());
            if (!(decimal >> pendingDuration) || !decimal.eof() || !std::isfinite(pendingDuration) ||
                pendingDuration <= 0.0) return reject("invalid-extinf");
        } else if (line.front() == '#') {
            // Reject encrypted, discontinuous, ranged, live and multi-track
            // playlists. Their timeline/key/map semantics need native HLS.
            if (line.rfind("#EXT", 0) == 0) return reject("unsupported-tag");
        } else {
            const auto segmentUrl = resolve(base, line);
            if (!isHttpUrl(segmentUrl) || pendingDuration <= 0.0 || index.segments.size() >= 10000) return reject("segment-uri-or-limit");
            index.segments.push_back({index.duration, pendingDuration, segmentUrl});
            index.duration += pendingDuration;
            pendingDuration = 0.0;
        }
    }
    if (!gotTargetDuration || pendingDuration > 0.0 || index.segments.empty()) return reject("incomplete");
    if (!finished) {
        auto failed = reject("missing-endlist");
        failed.sourceUrl = url;
        failed.missingEndList = true;
        return failed;
    }
    if (std::abs(index.duration - expectedDuration) > std::max(1.0, expectedDuration * 0.002))
        return reject("duration-mismatch");
    index.diagnostic = "ready" + summary();
    if (!index.initMap.empty()) {
        index.initCache = std::make_shared<HlsInitCache>();
        index.initCache->url = index.initMap;
    }
    return index;
}

std::string HlsSeekIndex::playlistAt(double relativeTarget, double& segmentStart, bool singleSegment) const {
    if (segments.empty() || !std::isfinite(relativeTarget) || relativeTarget < 0.0 || relativeTarget >= duration) return {};
    auto it = std::upper_bound(segments.begin(), segments.end(), relativeTarget,
        [](double target, const Segment& segment) { return target < segment.start; });
    if (it != segments.begin()) --it;
    segmentStart = it->start;
    std::ostringstream manifest;
    manifest.imbue(std::locale::classic());
    manifest << header << "#EXT-X-MEDIA-SEQUENCE:" << mediaSequence + (it - segments.begin()) << '\n';
    if (!initMap.empty()) manifest << "#EXT-X-MAP:URI=\"" << initMap << "\"\n";
    manifest << std::fixed << std::setprecision(9);
    // Relative paths expand to absolute URLs. Bound the expanded suffix independently.
    constexpr size_t maxExpandedBytes = 4 * 1024 * 1024;
    constexpr char endList[] = "#EXT-X-ENDLIST\n";
    for (; it != segments.end(); ++it) {
        manifest << "#EXTINF:" << it->duration << ",\n" << it->url << '\n';
        const auto bytes = static_cast<std::streamoff>(manifest.tellp());
        if (bytes < 0 || bytes > std::streamoff(maxExpandedBytes - (sizeof(endList) - 1))) {
            LOG_WARN("HLS expanded playlist rejected: bytesBeforeEndList=" + std::to_string(bytes));
            return {};
        }
        if (singleSegment) break;
    }
    manifest << endList;
    const auto text = manifest.str();
    std::string encoded(AV_BASE64_SIZE(text.size()), '\0');
    if (!av_base64_encode(encoded.data(), static_cast<int>(encoded.size()),
                          reinterpret_cast<const uint8_t*>(text.data()), static_cast<int>(text.size()))) return {};
    encoded.resize(std::char_traits<char>::length(encoded.c_str()));
    return "data:application/vnd.apple.mpegurl;base64," + encoded;
}

HlsSeekIndex HlsStreamResolver::loadSeekIndex(const ExtractedStream& stream, const std::atomic<bool>* cancelled, bool preferProxy,
                                              const std::atomic<uint64_t>* generation, uint64_t expected) {
    Request request{cancelled, HlsSeekDeadline::limit(std::chrono::steady_clock::now() + std::chrono::seconds(4)),
                    generation, expected};
    std::string playlist, effective;
    if (!readPlaylist(stream.videoUrl, stream, request, playlist, effective, preferProxy, true)) {
        HlsSeekIndex failed;
        failed.diagnostic = Request::interrupt(&request) ? "cancelled-or-timeout" : "manifest-read-failed";
        return failed;
    }
    return HlsSeekIndex::parse(playlist, stream.videoUrl, stream.duration, effective);
}

std::vector<QualityOption> HlsStreamResolver::parseMaster(const std::string& playlist, const std::string& masterUrl) {
    std::vector<QualityOption> result;
    if (!isHttpUrl(masterUrl) || playlist.size() > 1024 * 1024 || playlist.compare(0, 7, "#EXTM3U") != 0) return result;
    std::set<std::string> externalAudio;
    std::istringstream firstPass(playlist);
    std::string line;
    while (std::getline(firstPass, line)) {
        line = trim(line);
        if (line.compare(0, 13, "#EXT-X-MEDIA:") != 0) continue;
        auto attrs = attributes(line);
        if (attrs["TYPE"] == "AUDIO" && !attrs["URI"].empty()) externalAudio.insert(attrs["GROUP-ID"]);
    }
    std::map<std::string, std::string> pending;
    std::istringstream lines(playlist);
    std::set<std::string> urls;
    while (std::getline(lines, line) && result.size() < 64) {
        line = trim(line);
        if (line.compare(0, 18, "#EXT-X-STREAM-INF:") == 0) { pending = attributes(line); continue; }
        if (line.empty() || line.front() == '#') continue;
        if (pending.empty()) continue;
        QualityOption q;
        q.videoUrl = resolve(masterUrl, line);
        const auto resolution = pending["RESOLUTION"];
        const auto x = resolution.find('x');
        if (x != std::string::npos) {
            const auto width = number(resolution.substr(0, x)), height = number(resolution.substr(x + 1));
            if (width <= 16384 && height <= 16384) { q.width = static_cast<int>(width); q.height = static_cast<int>(height); }
        }
        q.bandwidth = number(pending["AVERAGE-BANDWIDTH"]);
        if (!q.bandwidth) q.bandwidth = number(pending["BANDWIDTH"]);
        q.codecs = pending["CODECS"];
        const bool separateAudio = externalAudio.count(pending["AUDIO"]) > 0;
        // Do not turn a video-only HLS rendition into a silent quality option.
        const bool knownAudioOnly = !pending["CODECS"].empty() && q.height == 0 &&
            pending["CODECS"].find("mp4a") == 0 && pending["CODECS"].find(',') == std::string::npos;
        pending.clear();
        if (!isHttpUrl(q.videoUrl) || separateAudio || knownAudioOnly || !urls.insert(q.videoUrl).second) continue;
        q.formatId = idFor(q);
        q.label = q.height > 0 ? std::to_string(q.height) + "P" :
            (q.bandwidth > 0 ? std::to_string(q.bandwidth / 1000) + " kbps" : "HLS");
        result.push_back(std::move(q));
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.height != b.height ? a.height > b.height : a.bandwidth > b.bandwidth;
    });
    for (auto& q : result) {
        if (q.height > 0 && std::count_if(result.begin(), result.end(), [&](const auto& other) { return other.height == q.height; }) > 1)
            q.label += " / " + std::to_string(q.bandwidth / 1000) + " kbps";
    }
    std::map<std::string, size_t> identifiers;
    for (auto& q : result) {
        const auto duplicate = identifiers[q.formatId]++;
        if (duplicate) { q.formatId += "-" + std::to_string(duplicate + 1); q.label += " #" + std::to_string(duplicate + 1); }
    }
    return result;
}

bool HlsStreamResolver::populate(ExtractedStream& stream, std::string& error, const std::atomic<bool>* cancelled) {
    if (stream.hlsSourceUrl.empty()) return true;
    Request request{cancelled, std::chrono::steady_clock::now() + std::chrono::seconds(8)};
    std::vector<std::string> candidates;
    if (!stream.hlsMasterUrl.empty()) candidates.push_back(stream.hlsMasterUrl);
    candidates.push_back(stream.hlsSourceUrl);
    for (const auto& url : stream.hlsManifestCandidates)
        if (std::find(candidates.begin(), candidates.end(), url) == candidates.end() && candidates.size() < 8) candidates.push_back(url);
    for (const auto& url : candidates) {
        std::string text, effective;
        if (!readPlaylist(url, stream, request, text, effective)) continue;
        auto options = parseMaster(text, effective);
        options.erase(std::remove_if(options.begin(), options.end(), [&](auto& q) { return !compatible(q, stream); }), options.end());
        if (options.empty()) continue;
        auto selected = std::find_if(options.begin(), options.end(), [&](const auto& q) {
            return withoutQuery(q.videoUrl) == withoutQuery(stream.videoUrl);
        });
        const bool masterSelected = withoutQuery(url) == withoutQuery(stream.hlsSourceUrl) ||
            (!stream.hlsMasterUrl.empty() && withoutQuery(url) == withoutQuery(stream.hlsMasterUrl));
        if (selected == options.end() && !masterSelected) continue; // Unrelated ads/other media are not qualities.
        stream.hlsMasterUrl = url;
        stream.qualities = std::move(options);
        // Re-find after moving the vector, retaining an explicitly captured rendition.
        const auto current = std::find_if(stream.qualities.begin(), stream.qualities.end(), [&](const auto& q) {
            return withoutQuery(q.videoUrl) == withoutQuery(stream.videoUrl);
        });
        useQuality(stream, current == stream.qualities.end() ? stream.qualities.front() : *current);
        LOG_INFO("HLS: 已接入清晰度档位 count=" + std::to_string(stream.qualities.size()));
        return true;
    }
    error = Request::interrupt(&request) ? "HLS 清晰度读取超时或已取消" : "未找到包含当前媒体的 HLS 多清晰度主清单";
    return false;
}

bool HlsStreamResolver::select(ExtractedStream& stream, const std::string& formatId,
                              std::string& error, const std::atomic<bool>* cancelled) {
    auto refreshed = stream;
    if (!populate(refreshed, error, cancelled)) return false;
    const auto option = std::find_if(refreshed.qualities.begin(), refreshed.qualities.end(), [&](const auto& q) { return q.formatId == formatId; });
    if (option == refreshed.qualities.end()) {
        error = "HLS 主清单中已无此清晰度，请重新打开网页更新档位";
        return false;
    }
    useQuality(refreshed, *option);
    stream = std::move(refreshed);
    return true;
}
} // namespace FluxPlayer
