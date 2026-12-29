#include "FluxPlayer/utils/HlsStreamResolver.h"
#include "FluxPlayer/core/HlsSeekDeadline.h"
#include "TestHarness.h"
#include "../../src/decoder/HlsFragmentSeek.h"
extern "C" {
#include <libavutil/base64.h>
}
#include <vector>

namespace {
const std::string source = "https://example.com/media/index.m3u8";
const std::string vod = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:4\n"
    "#EXT-X-MEDIA-SEQUENCE:20\n#EXT-X-MAP:URI=\"init.mp4\"\n"
    "#EXTINF:4.0,\na.m4s?token=a\n#EXTINF:4.0,\nb.m4s?token=b\n"
    "#EXTINF:4.0,\nc.m4s?token=c\n#EXT-X-ENDLIST\n";
}

TEST(HlsSeekDeadline_RetryUsesOriginalStartAndRestoresPlayback) {
    using namespace FluxPlayer;
    const auto start = steadyNowNs();
    {
        HlsSeekDeadline budget(true, start);
        CHECK(HlsSeekDeadline::limit(start + 12'000'000'000) == start + 8'000'000'000);
        CHECK(HlsSeekDeadline::limit(start + 2'000'000'000) == start + 2'000'000'000);
        CHECK(HlsSeekDeadline::limit(std::chrono::steady_clock::time_point::max()) <
              std::chrono::steady_clock::now() + std::chrono::seconds(9));
    }
    CHECK(HlsSeekDeadline::limit(start + 12'000'000'000) == start + 12'000'000'000);
}

TEST(HlsSeekDeadline_ExpiredRetrySkipsManifestRequest) {
    using namespace FluxPlayer;
    ExtractedStream stream;
    stream.videoUrl = "http://127.0.0.1:1/expired.m3u8";
    const auto start = steadyNowNs() - 9'000'000'000;
    if (start <= 0) return; // steady_clock may start at boot.
    {
        HlsSeekDeadline retry(true, start);
        CHECK(HlsSeekDeadline::expired());
        const auto index = HlsStreamResolver::loadSeekIndex(stream, nullptr, false);
        CHECK(index.diagnostic == "cancelled-or-timeout");
    }
    CHECK(!HlsSeekDeadline::expired());
}

TEST(HlsSeekIndex_RedirectKeepsSessionIdentity) {
    const auto index = FluxPlayer::HlsSeekIndex::parse(vod, source, 12, "https://cdn.example.org/v/index.m3u8?sig=1");
    CHECK(index.sourceUrl == source);
    CHECK(index.initMap == "https://cdn.example.org/v/init.mp4");
    CHECK(index.segments.size() == 3);
    CHECK(index.segments.front().url == "https://cdn.example.org/v/a.m4s?token=a");
}

TEST(HlsSeekIndex_ExpandedPlaylistHasIndependentLimit) {
    std::string text = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
    for (int i = 0; i < 5000; ++i) text += "#EXTINF:4,\n" + std::to_string(i) + ".ts\n";
    text += "#EXT-X-ENDLIST\n";
    auto build = [&](size_t length) {
        return FluxPlayer::HlsSeekIndex::parse(text, source, 20000,
            "https://cdn.example.org/" + std::string(length, 'a') + "/index.m3u8");
    };
    double start = 0;
    CHECK(build(250).playlistAt(0, start).size() > 1024 * 1024);
    CHECK(build(900).playlistAt(0, start).empty());
}

TEST(HlsSeekIndex_UsesActualSegmentDurationsAndAbsoluteUrls) {
    const auto index = FluxPlayer::HlsSeekIndex::parse(vod, source, 12);
    CHECK(index.segments.size() == 3);
    double start = -1;
    const auto uri = index.playlistAt(5.0, start);
    CHECK_NEAR(start, 4.0, 1e-9);
    const auto encoded = uri.substr(uri.find(',') + 1);
    std::vector<uint8_t> decoded(encoded.size());
    const int size = av_base64_decode(decoded.data(), encoded.c_str(), decoded.size());
    CHECK(size > 0);
    const std::string text(reinterpret_cast<const char*>(decoded.data()), size);
    CHECK(text.find("#EXT-X-MEDIA-SEQUENCE:21") != std::string::npos);
    CHECK(text.find("https://example.com/media/init.mp4") != std::string::npos);
    CHECK(text.find("https://example.com/media/b.m4s?token=b") != std::string::npos);
    CHECK(text.find("a.m4s?token=a") == std::string::npos);
    CHECK(index.playlistAt(12.0, start).empty());
}

TEST(HlsSeekIndex_PreviewOpensOnlyTheRequestedSegment) {
    const auto index = FluxPlayer::HlsSeekIndex::parse(vod, source, 12);
    double start = -1;
    const auto uri = index.playlistAt(4.0, start, true);
    CHECK_NEAR(start, 4.0, 1e-9);
    const auto encoded = uri.substr(uri.find(',') + 1);
    std::vector<uint8_t> decoded(encoded.size());
    const int size = av_base64_decode(decoded.data(), encoded.c_str(), decoded.size());
    CHECK(size > 0);
    const std::string text(reinterpret_cast<const char*>(decoded.data()), size);
    CHECK(text.find("#EXT-X-MEDIA-SEQUENCE:21") != std::string::npos);
    CHECK(text.find("init.mp4") != std::string::npos);
    CHECK(text.find("b.m4s?token=b") != std::string::npos);
    CHECK(text.find("a.m4s") == std::string::npos && text.find("c.m4s") == std::string::npos);
    CHECK(text.find("#EXT-X-ENDLIST") != std::string::npos);
}

TEST(HlsSeekIndex_RejectsIncompleteAndNonIndependentTimelineFeatures) {
    using FluxPlayer::HlsSeekIndex;
    CHECK(HlsSeekIndex::parse(vod, source, 60).segments.empty());
    CHECK(HlsSeekIndex::parse(vod.substr(0, vod.find("#EXT-X-ENDLIST")), source, 12).segments.empty());
    auto changed = vod;
    changed.insert(changed.find("#EXTINF"), "#EXT-X-DISCONTINUITY\n");
    CHECK(HlsSeekIndex::parse(changed, source, 12).segments.empty());
    changed = vod;
    changed.insert(changed.find("#EXTINF"), "#EXT-X-KEY:METHOD=AES-128,URI=\"key\"\n");
    CHECK(HlsSeekIndex::parse(changed, source, 12).segments.empty());
    changed = vod;
    changed.insert(changed.find("#EXTINF"), "#EXT-X-BYTERANGE:1000@0\n");
    CHECK(HlsSeekIndex::parse(changed, source, 12).segments.empty());
}

TEST(HlsSeekIndex_DistinguishesWindowFromDurationMismatch) {
    using FluxPlayer::HlsSeekIndex;
    const auto window = HlsSeekIndex::parse(vod.substr(0, vod.find("#EXT-X-ENDLIST")), source, 60);
    CHECK(window.missingEndList);
    CHECK(window.segments.empty());
    CHECK(window.diagnostic.find("sequence=20") != std::string::npos);
    CHECK(window.diagnostic.find("segments=3") != std::string::npos);
    CHECK(window.diagnostic.find("token") == std::string::npos);
    const auto mismatch = HlsSeekIndex::parse(vod, source, 60);
    CHECK(!mismatch.missingEndList);
    CHECK(mismatch.diagnostic.find("duration-mismatch") != std::string::npos);
}

// A small two-track moof. Each video frame occupies ten bytes,
// audio five. The second keyframe is inside a run, after one delta sample.
namespace {
std::vector<uint8_t> fragmentHeader() {
    std::vector<uint8_t> b;
    auto word = [&](uint32_t value) {
        for (int n = 24; n >= 0; n -= 8) b.push_back(uint8_t(value >> n));
    };
    auto box = [&](uint32_t len, const char* name) {
        word(len);
        b.insert(b.end(), name, name + 4);
    };
    box(24 + 44 + 68 + 44 + 44, "moof");
    box(16, "mfhd"); word(0); word(1);
    for (int audio = 0; audio <= 1; ++audio) {
        const int runSize = audio ? 44 : 68;
        box(44 + runSize, "traf");
        box(16, "tfhd"); word(0x20000); word(audio + 1);
        box(20, "tfdt"); word(0x1000000); word(0); word(0);
        box(runSize, "trun"); word(audio ? 0x301 : 0x1000f01);
        word(3); word(audio ? 262 : 232);
        for (int i = 0; i < 3; ++i) {
            word(1000); word(audio ? 5 : 10);
            if (!audio) { word(i == 1 ? 0x1010000 : 0x2000000); word(0); }
        }
    }
    box(53, "mdat");
    return b;
}
}

TEST(HlsFragmentSeek_TrimsAtSyncSampleAndKeepsAudioPreroll) {
    auto b = fragmentHeader();
    CHECK(b.size() == 232);
    CHECK(FluxPlayer::HlsFragmentSeek::trim(b, 277, 2.5, 1000, 1000) == 252);
    CHECK(AV_RB64(b.data() + 60) == 2000);
    CHECK(AV_RB32(b.data() + 68 + 12) == 1);
    CHECK(AV_RB32(b.data() + 68 + 16) == 232);
    CHECK(AV_RB64(b.data() + 172) == 1000);
    CHECK(AV_RB32(b.data() + 180 + 12) == 2);
    CHECK(AV_RB32(b.data() + 180 + 16) == 247);
    CHECK(AV_RB32(b.data() + 224) == 33);
}

TEST(HlsFragmentSeek_RejectsMismatchedLayoutsOffsetsAndTimes) {
    auto b = fragmentHeader();
    using FluxPlayer::HlsFragmentSeek;
    CHECK(!HlsFragmentSeek::trim(b, 276, 2.5, 1000, 1000));
    CHECK(!HlsFragmentSeek::trim(b, 277, 12.5, 1000, 1000));
    CHECK(!HlsFragmentSeek::trim(b, 277, 0.5, 1000, 1000));
    b[199] = 0;
    CHECK(!HlsFragmentSeek::trim(b, 277, 2.5, 1000, 1000));
    b = fragmentHeader();
    AV_WB32(b.data() + 80, 0xffffffff);
    CHECK(!HlsFragmentSeek::trim(b, 277, 2.5, 1000, 1000));
    for (size_t n = 0; n < 232; ++n) {
        b = fragmentHeader();
        b.resize(n);
        CHECK(!HlsFragmentSeek::trim(b, 277, 2.5, 1000, 1000));
    }
}
