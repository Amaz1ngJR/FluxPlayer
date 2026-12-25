#include "TestHarness.h"
#include "../../src/utils/BrowserMediaCatalog.h"
#include "../../src/utils/BrowserPreviewDecode.h"
#include "../../src/utils/PreviewDecoder.h"
extern "C" {
#include <libavformat/avformat.h>
}

namespace {
using FluxPlayer::BrowserMediaCatalog;
using Json = nlohmann::json;

Json media(int index) {
    return {{"url", "https://cdn.example.org/" + std::to_string(index) + ".mp4?key=hidden"},
            {"referer", "https://example.org/page"}, {"title", "title"}, {"mime", "video/mp4"}};
}

Json details(int index) {
    return {{"kind", "capture-card"}, {"page", media(index)["referer"]}, {"url", media(index)["url"]},
            {"w", 1920}, {"h", 1080}, {"duration", 65.3}, {"visible", true}, {"playing", true}};
}
}

TEST(BrowserDash_UsesSameSeekCacheAsExtractor) {
    BrowserMediaCatalog catalog;
    CHECK(catalog.receive(R"({
        "kind":"bilibili-playinfo","referer":"https://www.bilibili.com/video/BV123/",
        "playInfo":{"dash":{"duration":206,
            "video":[{"id":64,"height":720,"baseUrl":"https://cdn.example.org/v.m4s"}],
            "audio":[{"baseUrl":"https://cdn.example.org/a.m4s"}]}}
    })"));
    if (catalog.cards.empty()) return;
    auto stream = catalog.cards.front().stream;
    CHECK(stream.canCacheDashSeek());
    stream.platform = "PlayerResponse";
    CHECK(stream.canCacheDashSeek());
    stream.webMedia = FluxPlayer::WebMediaState::Scheduling;
    CHECK(!stream.canCacheDashSeek());
    stream.webMedia = FluxPlayer::WebMediaState::Native;
    stream.resolver = FluxPlayer::StreamResolverKind::YtDlp;
    CHECK(stream.canCacheDashSeek());
    stream.isLive = true;
    CHECK(!stream.canCacheDashSeek());
    stream.isLive = false;
    stream.duration = 0;
    CHECK(!stream.canCacheDashSeek());
}

TEST(BrowserCards_RankAndPinWithoutLosingSources) {
    BrowserMediaCatalog catalog;
    CHECK(catalog.receive(media(0).dump()));
    CHECK(catalog.receive(media(1).dump()));
    auto first = details(0), second = details(1);
    first["group"] = second["group"] = "frame:1";
    first["playing"] = false;
    first["background"] = true;
    CHECK(catalog.receive(first.dump()));
    CHECK(catalog.receive(second.dump()));
    CHECK(catalog.rows() == std::vector<int>({1,-1}));
    CHECK(catalog.label(1).find("1920×1080") != std::string::npos);
    CHECK(catalog.label(1).find("1:05") != std::string::npos);
    CHECK(catalog.label(1).find("hidden") == std::string::npos);
    CHECK(catalog.cards[1].stream.width == 0);
    CHECK(catalog.cards[1].stream.duration == 0);
    catalog.pinned = 0;
    CHECK(catalog.rows() == std::vector<int>({1,0}));
    auto protectedSource = media(1);
    protectedSource["protectedMedia"] = true;
    CHECK(catalog.receive(protectedSource.dump()));
    CHECK(catalog.receive(media(1).dump()));
    CHECK(catalog.cards.size() == 2);
    CHECK(catalog.cards[1].stream.webMedia == FluxPlayer::WebMediaState::Protected);
    CHECK(catalog.rows().front() == 0);
    catalog.expanded = true;
    CHECK(catalog.rows().size() == 2);
}

TEST(BrowserCards_BoundedPixelsAndNavigation) {
    BrowserMediaCatalog catalog;
    auto update = details(0);
    CHECK(!catalog.receive(update.dump()));
    CHECK(catalog.receive(media(0).dump()));
    update["pixels"] = "invalid";
    CHECK(!catalog.receive(update.dump()));
    update["pixels"] = std::string(112*63*4/3*4, 'A');
    CHECK(catalog.receive(update.dump()));
    CHECK(catalog.cards[0].rgba.size() == 112*63*4);
    update["page"] = "https://example.org/stale";
    CHECK(!catalog.receive(update.dump()));
    for (int i=1; i<128; ++i) CHECK(catalog.receive(media(i).dump()));
    CHECK(!catalog.receive(media(128).dump()));
    catalog.pinned = 1;
    CHECK(catalog.receive(R"({"kind":"capture-route"})"));
    CHECK(catalog.cards.empty());
    CHECK(catalog.pinned == -1);
    CHECK(!catalog.receive(details(0).dump()));
}

TEST(PreviewDecoder_DisabledGloballyForAllPreviewModes) {
    using namespace FluxPlayer;
    auto& config = Config::getInstance();
    const bool saved = config.read(&Config::Settings::hwaccel);
    config.set(&Config::Settings::hwaccel, false);
    AVCodecParameters par{};
    par.codec_type = AVMEDIA_TYPE_VIDEO;
    par.codec_id = AV_CODEC_ID_H264;
    par.width = 640;
    par.height = 360;
    for (auto mode : {PreviewDecoder::Mode::Browser, PreviewDecoder::Mode::Keyframe,
                      PreviewDecoder::Mode::Accurate}) {
        PreviewDecoder decoder;
        auto* ctx = decoder.open(&par, mode);
        CHECK(ctx && !ctx->hw_device_ctx);
        CHECK(!decoder.retrySoftware());
        if (ctx && mode == PreviewDecoder::Mode::Browser) {
            CHECK(ctx->thread_count == 1);
            CHECK(ctx->max_pixels == 4096 * 2304);
        }
        if (ctx && mode == PreviewDecoder::Mode::Keyframe) CHECK(ctx->flags & AV_CODEC_FLAG_LOW_DELAY);
    }
    config.set(&Config::Settings::hwaccel, saved);
}

TEST(BrowserCards_PreviewRejectsNestedInputsAndCancellation) {
    using namespace FluxPlayer;
    const std::string playlist = "#EXTM3U\n#EXTINF:5,\nfile:///invalid.ts\n#EXT-X-ENDLIST\n";
    PreviewBytes bytes{{playlist.begin(),playlist.end()},{},static_cast<int64_t>(playlist.size())};
    CHECK(decodeBrowserPreview(bytes,{}).empty());
    int checks = 0;
    CHECK(decodeBrowserPreview(bytes,{[](void* p){return ++*static_cast<int*>(p);},&checks}).empty());
    CHECK(checks == 1);
    bytes.size = 2;
    CHECK(decodeBrowserPreview(bytes,{}).empty());
}

TEST(BrowserCards_DecodesStaticFrameWithTailIndex) {
    // Produce a blue MOV entirely in memory. Drop the middle frames so the
    // decoder must seek across an unavailable range to find the moov index.
    AVFormatContext* mux = nullptr;
    CHECK(avformat_alloc_output_context2(&mux, nullptr, "mov", nullptr) >= 0);
    if (!mux) return;
    AVStream* stream = avformat_new_stream(mux, nullptr);
    CHECK(stream != nullptr);
    if (!stream) { avformat_free_context(mux); return; }
    stream->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    stream->codecpar->codec_id = AV_CODEC_ID_RAWVIDEO;
    stream->codecpar->width = 64;
    stream->codecpar->height = 36;
    stream->codecpar->format = AV_PIX_FMT_RGB24;
    stream->codecpar->bits_per_coded_sample = 24;
    stream->time_base = {1, 25};
    const int opened = avio_open_dyn_buf(&mux->pb);
    CHECK(opened == 0);
    if (opened < 0) { avformat_free_context(mux); return; }
    const int header = avformat_write_header(mux, nullptr);
    CHECK(header >= 0);
    if (header >= 0) {
        std::vector<uint8_t> blue(64*36*3);
        for (size_t i=2; i<blue.size(); i+=3) blue[i]=255;
        for (int i=0; i<20; ++i) {
            AVPacket pkt{};
            pkt.data = blue.data();
            pkt.size = static_cast<int>(blue.size());
            pkt.flags = AV_PKT_FLAG_KEY;
            pkt.duration = av_rescale_q(1, AVRational{1,25}, stream->time_base);
            pkt.pts = pkt.dts = i* pkt.duration;
            CHECK(av_write_frame(mux,&pkt) >= 0);
        }
        CHECK(av_write_trailer(mux) >= 0);
    }
    uint8_t* raw = nullptr;
    const int length = avio_close_dyn_buf(mux->pb,&raw);
    avformat_free_context(mux);
    CHECK(length > 65536);
    if (length > 65536) {
        FluxPlayer::PreviewBytes bytes{{raw,raw+32768},{raw+length-32768,raw+length},length};
        FluxPlayer::PreviewInfo info;
        auto rgba = FluxPlayer::decodeBrowserPreview(bytes,{},&info);
        CHECK(info.width == 64 && info.height == 36);
        CHECK(!info.hardwareDecoded); // raw RGB has no hardware decoder
        CHECK(rgba.size() == 112*63*4);
        if (rgba.size() == 112*63*4) {
            const size_t center = (31*112+56)*4;
            CHECK(rgba[center] < 8 && rgba[center+1] < 8 && rgba[center+2] > 246 && rgba[center+3] == 255);
        }
    }
    av_free(raw);
}
