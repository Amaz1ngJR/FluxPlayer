#include "FluxPlayer/subtitle/ExternalSubtitle.h"
#include "FluxPlayer/subtitle/SubtitleDecoder.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

namespace FluxPlayer {
namespace {
namespace fs = std::filesystem;
constexpr size_t kMaxBytes = 8 * 1024 * 1024;
constexpr size_t kMaxCues = 100000;
constexpr const char* kExtensions[] = {".srt", ".ass", ".ssa", ".vtt"};

bool localPath(const std::string& path) {
    if (path.empty() || path.find('\0') != std::string::npos) return false;
    if (path.size() >= 2 && path.find_first_not_of("/\\") >= 2) return false;
#ifdef _WIN32
    if (path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) &&
        path[1] == ':' && (path[2] == '/' || path[2] == '\\')) {
        return path.find(':', 2) == std::string::npos;
    }
#endif
    return path.find(':') == std::string::npos;
}

std::string extension(const fs::path& path) {
    auto ext = path.extension().u8string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

const char* demuxer(const fs::path& path) {
    const auto ext = extension(path);
    if (ext == ".srt") return "srt";
    if (ext == ".ass" || ext == ".ssa") return "ass";
    if (ext == ".vtt") return "webvtt";
    return nullptr;
}

// 只向指定的文本解复用器提供已限长的内存，不让 FFmpeg 打开路径或嵌套资源。
struct SubtitleInput {
    std::string_view remaining;
    AVFormatContext* format = avformat_alloc_context();
    AVIOContext* io = nullptr;
    AVPacket* packet = av_packet_alloc();

    ~SubtitleInput() {
        av_packet_free(&packet);
        avformat_close_input(&format);
        if (io) av_freep(&io->buffer);
        avio_context_free(&io);
    }

    static int read(void* opaque, uint8_t* buffer, int size) {
        auto& data = static_cast<SubtitleInput*>(opaque)->remaining;
        if (data.empty()) return AVERROR_EOF;
        const int n = std::min(size, static_cast<int>(data.size()));
        std::memcpy(buffer, data.data(), n);
        data.remove_prefix(n);
        return n;
    }

    bool open(const char* name) {
        auto* input = av_find_input_format(name);
        if (!format || !packet || !input) return false;
        constexpr int bufferSize = 32768;
        auto* buffer = static_cast<uint8_t*>(av_malloc(bufferSize));
        if (!buffer) return false;
        io = avio_alloc_context(buffer, bufferSize, 0, this, read, nullptr, nullptr);
        if (!io) {
            av_free(buffer);
            return false;
        }
        format->pb = io;
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
            return AVERROR(EACCES);
        };
        return avformat_open_input(&format, nullptr, input, nullptr) >= 0 &&
               format->nb_streams == 1;
    }
};
} // namespace

bool ExternalSubtitle::isSupportedFile(const std::string& path) {
    return localPath(path) && demuxer(fs::u8path(path));
}

std::string ExternalSubtitle::findSidecar(const std::string& mediaPath) {
    if (!localPath(mediaPath)) return {};
    const auto media = fs::u8path(mediaPath);
    const auto dir = media.has_parent_path() ? media.parent_path() : fs::path(".");
    std::error_code ec;
    const auto stem = media.stem();
    fs::path best;
    size_t priority = std::size(kExtensions);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        if (path.stem() != stem || path.filename() == media.filename()) continue;
        const auto ext = extension(path);
        for (size_t i = 0; i < std::size(kExtensions) && i <= priority; ++i) {
            if (ext != kExtensions[i] || (i == priority && path >= best)) continue;
            std::error_code statusError;
            if (!fs::is_regular_file(it->symlink_status(statusError))) continue;
            best = path;
            priority = i;
        }
    }
    if (best.empty()) return {};
    return (media.parent_path() / best.filename()).u8string();
}

bool ExternalSubtitle::load(const std::string& path) {
    if (!localPath(path)) return false;
    const auto file = fs::u8path(path);
    const char* name = demuxer(file);
    std::error_code ec;
    if (!name || !fs::is_regular_file(fs::symlink_status(file, ec))) return false;
    const auto size = fs::file_size(file, ec);
    if (ec || !size || size > kMaxBytes) return false;
    std::string data(size, '\0');
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(data.data(), size) || stream.peek() != EOF) return false;

    SubtitleInput input{data};
    if (!input.open(name)) return false;
    auto* track = input.format->streams[0];
    SubtitleDecoder decoder;
    if (!decoder.init(track->codecpar, track->time_base)) return false;

    std::vector<Cue> cues;
    size_t bytes = 0;
    int ret;
    while ((ret = av_read_frame(input.format, input.packet)) >= 0) {
        for (auto& item : decoder.decode(input.packet)) {
            if (item.endPTS <= item.startPTS) continue;
            bytes += item.text.size();
            if (cues.size() >= kMaxCues || bytes > kMaxBytes) return false;
            // 这些文本格式的时间精度至多为毫秒，消除起点加时长带来的浮点边界误差。
            cues.push_back({std::round(item.startPTS * 1000) / 1000,
                            std::round(item.endPTS * 1000) / 1000, 0.0, std::move(item.text)});
        }
        av_packet_unref(input.packet);
    }
    if (ret != AVERROR_EOF || cues.empty()) return false;
    std::stable_sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) {
        return a.start < b.start;
    });
    double maxEnd = cues.front().end;
    for (auto& cue : cues) {
        maxEnd = std::max(maxEnd, cue.end);
        cue.maxEnd = maxEnd;
    }
    m_cues.swap(cues);
    return true;
}

std::string ExternalSubtitle::textAt(double seconds) const {
    if (!std::isfinite(seconds) || seconds < 0.0) return {};
    auto it = std::upper_bound(m_cues.begin(), m_cues.end(), seconds,
        [](double time, const Cue& cue) { return time < cue.maxEnd; });
    std::string result;
    for (; it != m_cues.end() && it->start <= seconds; ++it) {
        if (it->end <= seconds) continue;
        if (!result.empty()) result += '\n';
        result += it->text;
    }
    return result;
}

} // namespace FluxPlayer
