#include "FluxPlayer/decoder/TrackSelection.h"
#include "FluxPlayer/utils/AtomicFile.h"
#include "FluxPlayer/utils/Config.h"
#include <fstream>
#include <memory>
#include <tuple>

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

namespace FluxPlayer {
namespace {

std::string languageCode(std::string code) {
    code = code.substr(0, code.find_first_of("-_"));
    for (char& c : code) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    if (code == "chi" || code == "zho" || code == "cmn") return "zh";
    if (code == "eng") return "en";
    if (code == "und") return {};
    return code;
}

std::optional<int> choose(const std::vector<TrackInfo>& tracks, TrackType type,
                          int requested, int saved, const std::string& language) {
    if (type == TrackType::Subtitle && (requested == kTrackOff ||
        (requested == kTrackAuto && saved == kTrackOff))) return kTrackOff;

    int best = kTrackOff;
    std::tuple<bool, bool, bool, bool, bool> bestRank{};
    for (const auto& track : tracks) {
        if (track.type != type || track.index < 0 || !track.supported) continue;
        if (requested == track.index) return requested;
        const auto rank = std::make_tuple(track.index == saved, !track.commentary,
            !language.empty() && languageCode(track.language) == language,
            track.isDefault, track.forced);
        if (best == kTrackOff || rank > bestRank) {
            best = track.index;
            bestRank = rank;
        }
    }
    // 无音轨的视频可以保留 -1，但不能用 -1 意外丢掉可用音频。
    if (requested != kTrackAuto && requested != best) return std::nullopt;
    return best;
}

// 每个本地文件独立原子替换。路径、大小、修改时间共同限定索引有效范围。
std::filesystem::path preferencePath(const std::string& path) {
    namespace fs = std::filesystem;
    if (path.empty() || path.rfind("data:", 0) == 0 || path.find("://") != std::string::npos ||
        path.rfind("//", 0) == 0 || path.rfind("\\\\", 0) == 0) return {};
    const auto file = fs::canonical(fs::u8path(path));
    if (!fs::is_regular_file(file)) return {};
    const auto signature = file.u8string() + '\n' + std::to_string(fs::file_size(file)) + '\n' +
        std::to_string(static_cast<long long>(fs::last_write_time(file).time_since_epoch().count()));
    std::unique_ptr<AVSHA, decltype(&av_free)> sha(av_sha_alloc(), av_free);
    if (!sha || av_sha_init(sha.get(), 256) < 0) return {};
    av_sha_update(sha.get(), reinterpret_cast<const uint8_t*>(signature.data()), signature.size());
    uint8_t hash[32];
    av_sha_final(sha.get(), hash);
    constexpr char hex[] = "0123456789abcdef";
    std::string key;
    for (auto byte : hash) {
        key += hex[byte >> 4];
        key += hex[byte & 15];
    }
    return fs::u8path(Config::getAppDataDir()) / "tracks" / key;
}

} // namespace

std::optional<TrackSelection> selectTracks(const std::vector<TrackInfo>& tracks,
                                           TrackSelection overrides, TrackSelection saved,
                                           const std::string& preferredLanguage) {
    const auto language = languageCode(preferredLanguage);
    const auto audio = choose(tracks, TrackType::Audio, overrides.audioIndex, saved.audioIndex, language);
    const auto subtitle = choose(tracks, TrackType::Subtitle, overrides.subtitleIndex, saved.subtitleIndex, language);
    if (!audio || !subtitle) return std::nullopt;
    return TrackSelection{*audio, *subtitle};
}

TrackSelection loadTrackPreferences(const std::string& path) {
    try {
        const auto file = preferencePath(path);
        if (file.empty()) return {};
        std::ifstream input(file);
        TrackSelection saved;
        if (input >> saved.audioIndex >> saved.subtitleIndex && (input >> std::ws).eof() &&
            saved.audioIndex >= kTrackAuto && saved.subtitleIndex >= kTrackAuto) return saved;
    } catch (const std::filesystem::filesystem_error&) {
        // 文件被移走或偏好目录不可访问时仍允许播放。
    }
    return {};
}

bool saveTrackPreferences(const std::string& path, int audioIndex, int subtitleIndex) {
    if (audioIndex < kTrackAuto || subtitleIndex < kTrackAuto) return false;
    try {
        const auto file = preferencePath(path);
        if (file.empty()) return false;
        std::filesystem::create_directories(file.parent_path());
        return writeFileAtomically(file, std::to_string(audioIndex) + " " + std::to_string(subtitleIndex) + "\n");
    } catch (const std::filesystem::filesystem_error&) {
        return false;
    }
}

} // namespace FluxPlayer
