#include "TestHarness.h"
#include "FluxPlayer/core/MediaInfo.h"

#include <memory>

using namespace FluxPlayer;

TEST(MediaInfo_AnamorphicVideoAndTenBitColor) {
    std::unique_ptr<AVFormatContext, decltype(&avformat_free_context)> fmt(
        avformat_alloc_context(), avformat_free_context);
    AVStream* stream = avformat_new_stream(fmt.get(), nullptr);
    auto* p = stream->codecpar;
    p->codec_type = AVMEDIA_TYPE_VIDEO;
    p->codec_id = AV_CODEC_ID_HEVC;
    p->level = 123;
    p->width = 720;
    p->height = 576;
    p->sample_aspect_ratio = {64, 45};
    p->format = AV_PIX_FMT_YUV420P10LE;
    p->color_primaries = AVCOL_PRI_BT2020;
    p->color_trc = AVCOL_TRC_SMPTE2084;
    p->color_range = AVCOL_RANGE_MPEG;
    p->color_space = AVCOL_SPC_BT2020_NCL;
    stream->r_frame_rate = {25, 1};
    stream->time_base = {1, 1000};
    stream->duration = 10000;

    MediaInfo media;
    CHECK(media.extractFromContext(fmt.get()));
    const auto video = media.getVideoStreamInfo();
    CHECK(video.displayAspect == "16:9");
    CHECK(video.pixelDepth == 10 && video.pixelFormat == "yuv420p10le");
    CHECK(video.colorPrimaries == "bt2020");
    CHECK(video.colorRange == "tv" && video.colorTransfer == "smpte2084");
    CHECK(video.colorSpace == "bt2020nc" && video.level == "4.1");
    CHECK(video.framesEstimated && video.numFrames == 250);

    stream->sample_aspect_ratio = {16, 15};
    stream->nb_frames = 248;
    p->codec_id = AV_CODEC_ID_H264;
    p->level = 41;
    CHECK(media.extractFromContext(fmt.get()));
    const auto updated = media.getVideoStreamInfo();
    CHECK(updated.displayAspect == "4:3" && updated.level == "4.1");
    CHECK(!updated.framesEstimated && updated.numFrames == 248);
}

TEST(MediaInfo_TracksExcludeCoverAndResetWithNewSource) {
    std::unique_ptr<AVFormatContext, decltype(&avformat_free_context)> fmt(
        avformat_alloc_context(), avformat_free_context);
    AVStream* cover = avformat_new_stream(fmt.get(), nullptr);
    cover->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    cover->disposition = AV_DISPOSITION_ATTACHED_PIC;
    av_dict_set(&fmt->metadata, "major_brand", "M4A ", 0);
    for (auto* lang : {"eng", "zho"}) {
        AVStream* audio = avformat_new_stream(fmt.get(), nullptr);
        audio->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
        audio->codecpar->codec_id = AV_CODEC_ID_MP3;
        audio->codecpar->format = AV_SAMPLE_FMT_FLTP;
        audio->codecpar->sample_rate = 48000;
        audio->codecpar->bit_rate = 128000;
        av_dict_set(&audio->metadata, "language", lang, 0);
    }
    avformat_new_stream(fmt.get(), nullptr)->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
    MediaInfo media;
    CHECK(media.extractFromContext(fmt.get()));
    CHECK(media.getVideoStreamCount() == 0 && media.getAudioStreamCount() == 2);
    CHECK(media.getSubtitleStreamCount() == 1);
    const auto audio = media.getAudioStreamInfo(1);
    CHECK(audio.codecName == "mp3");
    CHECK(audio.language == "zho" && audio.sampleFormat == "fltp");
    CHECK(audio.sampleRate == 48000 && audio.bitrate == 128000);
    fmt.reset(avformat_alloc_context());
    CHECK(media.extractFromContext(fmt.get()));
    CHECK(media.getAudioStreamCount() == 0 && media.getSubtitleStreamCount() == 0);
    CHECK(media.getAudioStreamInfo(1).language.empty() && media.getMetadata("major_brand").empty());
}
