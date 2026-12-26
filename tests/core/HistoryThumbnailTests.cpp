#include "TestHarness.h"
#include "FluxPlayer/decoder/Frame.h"
#include "FluxPlayer/utils/HistoryThumbnail.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <cstring>

using namespace FluxPlayer;

namespace {
Frame grayFrame(int w, int h, uint8_t value) {
    Frame result;
    auto* src = result.getAVFrame();
    src->width = w;
    src->height = h;
    src->format = AV_PIX_FMT_GRAY8;
    if (av_frame_get_buffer(src, 32) == 0) {
        for (int y = 0; y < h; ++y) std::memset(src->data[0] + y * src->linesize[0], value, w);
    }
    return result;
}
} // namespace

TEST(HistoryThumbnail_SkipsBlackIntroAndMissingFrames) {
    auto black = grayFrame(160, 90, 0);
    CHECK(HistoryThumbnail::encode(nullptr).empty());
    CHECK(HistoryThumbnail::encode(black.getAVFrame()).empty());
}

TEST(HistoryThumbnail_PortraitKeepsAspectInJpeg) {
    auto source = grayFrame(90, 160, 180);
    auto jpeg = HistoryThumbnail::encode(source.getAVFrame());
    CHECK(!jpeg.empty());
    if (jpeg.empty()) return;

    const auto* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    auto* decoder = avcodec_alloc_context3(codec);
    auto* packet = av_packet_alloc();
    Frame output;
    auto* frame = output.getAVFrame();
    bool ok = decoder && packet && codec && avcodec_open2(decoder, codec, nullptr) == 0 &&
              av_new_packet(packet, static_cast<int>(jpeg.size())) == 0;
    if (ok) {
        std::memcpy(packet->data, jpeg.data(), jpeg.size());
        ok = avcodec_send_packet(decoder, packet) == 0 && avcodec_receive_frame(decoder, frame) == 0;
    }
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    CHECK(ok);
    if (!ok) return;
    CHECK(frame->width == 320 && frame->height == 180);
    if (frame->width != 320 || frame->height != 180) return;
    auto* row = frame->data[0] + 90 * frame->linesize[0];
    CHECK(row[20] < 20 && row[300] < 20);
    CHECK(row[120] > 140 && row[200] > 140);
}
