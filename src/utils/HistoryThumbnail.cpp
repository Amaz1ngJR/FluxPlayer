#include "FluxPlayer/utils/HistoryThumbnail.h"
#include "FluxPlayer/utils/HistoryStore.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/decoder/Frame.h"
#include "PreviewDecoder.h"

extern "C" {
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>

namespace FluxPlayer {
namespace {
constexpr int width = 320;
constexpr int height = 180;

struct Jpeg {
    AVCodecContext* encoder = nullptr;
    AVPacket* packet = av_packet_alloc();
    SwsContext* scaler = nullptr;
    ~Jpeg() {
        av_packet_free(&packet);
        avcodec_free_context(&encoder);
        sws_freeContext(scaler);
    }
};
} // namespace

HistoryThumbnail::HistoryThumbnail(const std::string& path, double duration) : path_(path) {
    if (path.empty() || !HistoryStore::thumbnailFor(path).empty()) return;
    if (duration > 0) nextPts_ = duration < .5 ? 0.0 : std::min(3.0, duration * .25);
    remaining_ = 4;
}

void HistoryThumbnail::offer(const AVFrame* frame, double pts) {
    if (!remaining_ || !frame || !std::isfinite(pts) || pts < nextPts_) return;
    try {
        if (pending_.valid()) {
            if (pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (pending_.get()) {
                remaining_ = 0;
                return;
            }
        }
        --remaining_;
        nextPts_ = pts + 1.0;
        // 只增持一帧引用。下载硬件帧、缩放、压缩和写盘均在后台完成。
        Frame snapshot;
        if (!snapshot.getAVFrame() || av_frame_ref(snapshot.getAVFrame(), frame) < 0) return;
        pending_ = std::async(std::launch::async, [path = path_, owned = std::move(snapshot)]() mutable {
            auto jpeg = encode(owned.getAVFrame());
            if (jpeg.empty()) return false;
            if (!HistoryStore::saveThumbnail(path, jpeg)) LOG_WARN("Could not cache history thumbnail");
            return true;
        });
    } catch (const std::exception& e) {
        remaining_ = 0;
        LOG_WARN(std::string("Skipping history thumbnail: ") + e.what());
    }
}

std::string HistoryThumbnail::encode(AVFrame* frame) {
    if (!frame || frame->width <= 0 || frame->height <= 0) return {};
    const bool fullRange = frame->color_range == AVCOL_RANGE_JPEG;
    const auto sar = frame->sample_aspect_ratio;
    const double aspect = double(frame->width) / frame->height *
        (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0);
    bool hardware = false;
    if (!PreviewDecoder::makeReadable(frame, hardware) || !frame->data[0]) return {};

    // 等比缩放并填黑边，色度平面的起点和尺寸必须为偶数。
    const int w = std::max(2, int(std::min<double>(width, height * aspect)) & ~1);
    const int h = std::max(2, int(std::min<double>(height, width / aspect)) & ~1);
    const int x = (width - w) / 2 & ~1;
    const int y = (height - h) / 2 & ~1;
    Frame canvas;
    AVFrame* out = canvas.getAVFrame();
    if (!out) return {};
    out->width = width;
    out->height = height;
    out->format = AV_PIX_FMT_YUV420P;
    out->color_range = AVCOL_RANGE_JPEG;
    out->pts = 0;
    if (av_frame_get_buffer(out, 32) < 0) return {};
    ptrdiff_t lines[] = {out->linesize[0], out->linesize[1], out->linesize[2], 0};
    if (av_image_fill_black(out->data, lines, AV_PIX_FMT_YUV420P, AVCOL_RANGE_JPEG, width, height) < 0)
        return {};
    uint8_t* dst[] = {out->data[0] + y * lines[0] + x,
                      out->data[1] + y / 2 * lines[1] + x / 2,
                      out->data[2] + y / 2 * lines[2] + x / 2, nullptr};
    Jpeg jpg;
    jpg.scaler = sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                                w, h, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!jpg.scaler) return {};
    const int* matrix = sws_getCoefficients(SWS_CS_ITU601);
    if (sws_setColorspaceDetails(jpg.scaler, matrix, fullRange, matrix, 1, 0, 1 << 16, 1 << 16) < 0 ||
        sws_scale(jpg.scaler, frame->data, frame->linesize, 0, frame->height, dst, out->linesize) != h)
        return {};

    // 忽略纯黑片头，后续再取样。只统计内容区，不计竖屏视频两侧的黑边。
    int lit = 0;
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col)
            if (dst[0][row * lines[0] + col] > 20) ++lit;
    if (lit * 100 < w * h) return {};

    const auto* codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!codec || !jpg.packet || !(jpg.encoder = avcodec_alloc_context3(codec))) return {};
    jpg.encoder->width = width;
    jpg.encoder->height = height;
    jpg.encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    jpg.encoder->color_range = AVCOL_RANGE_JPEG;
    jpg.encoder->time_base = {1, 1};
    jpg.encoder->qmin = jpg.encoder->qmax = 4;
    if (avcodec_open2(jpg.encoder, codec, nullptr) < 0 ||
        avcodec_send_frame(jpg.encoder, out) < 0 ||
        avcodec_receive_packet(jpg.encoder, jpg.packet) < 0) return {};
    return {reinterpret_cast<const char*>(jpg.packet->data), static_cast<size_t>(jpg.packet->size)};
}

} // namespace FluxPlayer
