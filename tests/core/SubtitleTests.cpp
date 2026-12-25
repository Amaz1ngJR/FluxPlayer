#include "FluxPlayer/subtitle/ExternalSubtitle.h"
#include "FluxPlayer/subtitle/SubtitleDecoder.h"
#include "TestHarness.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

using FluxPlayer::ExternalSubtitle;
using FluxPlayer::SubtitleDecoder;
namespace fs = std::filesystem;

TEST(Subtitle_PlainTextIsNotASS) {
    AVSubtitleRect rect{};
    rect.type = SUBTITLE_TEXT;
    char text[] = "A,,B\n中文{literal}\\N";
    rect.text = text;
    CHECK(SubtitleDecoder::textForRect(rect) == text);
    rect.type = SUBTITLE_BITMAP;
    CHECK(SubtitleDecoder::textForRect(rect).empty());
}

TEST(Subtitle_ASSOnlySkipsFixedHeader) {
    AVSubtitleRect rect{};
    rect.type = SUBTITLE_ASS;
    char modern[] = "42,0,Default,,0,0,0,Banner,{\\i1}A,,B\\N中,文\\hC";
    rect.ass = modern;
    CHECK(SubtitleDecoder::textForRect(rect) == "A,,B\n中,文 C");
    char legacy[] = "Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,,,Hello,,world";
    rect.ass = legacy;
    CHECK(SubtitleDecoder::textForRect(rect) == ",,Hello,,world");
    char incomplete[] = "A,,B";
    rect.ass = incomplete;
    CHECK(SubtitleDecoder::textForRect(rect) == "A,,B");
}

namespace {
struct SubtitleFiles {
    fs::path dir = fs::temp_directory_path() / ("flux-subtitles-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));

    SubtitleFiles() {
        if (!fs::create_directory(dir)) throw std::runtime_error("subtitle test directory");
    }
    ~SubtitleFiles() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string write(const char* name, const char* data) const {
        const auto path = dir / name;
        std::ofstream(path, std::ios::binary) << data;
        return path.u8string();
    }
};
} // namespace

TEST(Subtitle_SidecarAndRandomAccess) {
    SubtitleFiles files;
    const auto media = files.write("clip.mp4", "");
    files.write("clip2.srt", "");
    CHECK(ExternalSubtitle::findSidecar(media).empty());
    const auto path = files.write("clip.SRT",
        "1\n00:00:01,250 --> 00:00:04,000\nA,,B\n中文\n\n"
        "2\n00:00:02,000 --> 00:00:03,000\nsecond\n\n");
    CHECK(ExternalSubtitle::findSidecar(media) == path);
    ExternalSubtitle subtitles;
    CHECK(subtitles.load(path));
    CHECK(subtitles.textAt(1.24).empty());
    CHECK(subtitles.textAt(1.25) == "A,,B\n中文");
    CHECK(subtitles.textAt(2.5) == "A,,B\n中文\nsecond");
    CHECK(subtitles.textAt(3.0) == "A,,B\n中文");
    CHECK(subtitles.textAt(4.0).empty());
    CHECK(!subtitles.load(files.write("bad.srt", "#EXTM3U\nhttps://example.invalid/file")));
    CHECK(subtitles.textAt(1.5) == "A,,B\n中文");
    CHECK(subtitles.textAt(std::numeric_limits<double>::quiet_NaN()).empty());
    subtitles.clear();
    CHECK(subtitles.empty());
    CHECK(subtitles.textAt(1.5).empty());
}

TEST(Subtitle_AssFileWithEffectAndFractionalTimes) {
    SubtitleFiles files;
    const auto path = files.write("clip.ass",
        "[Script Info]\nScriptType: v4.00+\n\n[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:00.10,0:00:00.30,Default,,0,0,0,Banner,A,,B\\N中文\n");
    ExternalSubtitle subtitles;
    CHECK(subtitles.load(path));
    CHECK(subtitles.textAt(0.1) == "A,,B\n中文");
    CHECK(subtitles.textAt(0.3).empty());
}

TEST(Subtitle_LocalTextFilesOnly) {
    ExternalSubtitle subtitles;
    CHECK(!subtitles.load("https://example.invalid/a.srt"));
    CHECK(!ExternalSubtitle::isSupportedFile("concat:file:a.srt|file:b.srt"));
    CHECK(!ExternalSubtitle::isSupportedFile("//server/share/a.srt"));
    CHECK(!ExternalSubtitle::isSupportedFile("video.mkv"));
    SubtitleFiles files;
    const auto path = files.write("big.srt", "1\n00:00:01,000 --> 00:00:02,000\ntext\n\n");
    fs::resize_file(fs::u8path(path), 9 * 1024 * 1024);
    CHECK(!subtitles.load(path));
    CHECK(subtitles.load(files.write("clip.vtt", "WEBVTT\n\n00:01.000 --> 00:02.000\nhello\n\n")));
    CHECK(subtitles.textAt(1.5) == "hello");
}
