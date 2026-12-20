#pragma once

#include <cstdint>
#include <cstdio>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
}
#ifdef __APPLE__
#include <CoreVideo/CoreVideo.h>
#endif

namespace FluxPlayer::Probe {

// 仅探针读取 CPU 像素。按可见区域的 Y、交错 UV 顺序校验，不包含 stride 填充。
inline bool hashPlanes(const AVFrame& frame, uint32_t& hash) {
    const bool planar = frame.format == AV_PIX_FMT_YUV420P || frame.format == AV_PIX_FMT_YUVJ420P;
    const bool ten = frame.format == AV_PIX_FMT_P010LE;
    if (!planar && !ten && frame.format != AV_PIX_FMT_NV12) return false;
    if (frame.width <= 0 || frame.height <= 0 || !frame.data[0] || !frame.data[1] ||
        (planar && !frame.data[2])) return false;
    const int chroma = (frame.width + 1) / 2;
    const int bytes = ten ? 2 : 1;
    const auto feed = [&](uint8_t v) { hash = (hash ^ v) * 16777619u; };
    for (int y = 0; y < frame.height; ++y) {
        const auto* row = frame.data[0] + int64_t(y) * frame.linesize[0];
        for (int x = 0; x < frame.width * bytes; ++x) feed(row[x]);
    }
    for (int y = 0; y < (frame.height + 1) / 2; ++y) {
        const auto* uv = frame.data[1] + int64_t(y) * frame.linesize[1];
        if (planar) {
            const auto* v = frame.data[2] + int64_t(y) * frame.linesize[2];
            for (int x = 0; x < chroma; ++x) { feed(uv[x]); feed(v[x]); }
        } else {
            for (int x = 0; x < chroma * 2 * bytes; ++x) feed(uv[x]);
        }
    }
    return true;
}

inline bool seekPixels(const AVFrame& frame, double pts) {
    uint32_t hash = 2166136261u;
    bool ok = false;
#ifdef __APPLE__
    if (frame.format == AV_PIX_FMT_VIDEOTOOLBOX) {
        auto image = reinterpret_cast<CVPixelBufferRef>(frame.data[3]);
        if (!image || CVPixelBufferGetPlaneCount(image) != 2 ||
            CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return false;
        AVFrame view{};
        std::printf("PIXEL_BUFFER type=%08x width=%zu height=%zu\n", CVPixelBufferGetPixelFormatType(image),
                    CVPixelBufferGetWidth(image), CVPixelBufferGetHeight(image));
        view.width = frame.width;
        view.height = frame.height;
        switch (CVPixelBufferGetPixelFormatType(image)) {
            case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
            case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange: view.format = AV_PIX_FMT_NV12; break;
            case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
            case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange: view.format = AV_PIX_FMT_P010LE; break;
            default: view.format = AV_PIX_FMT_NONE;
        }
        for (int i = 0; i < 2; ++i) {
            view.data[i] = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, i));
            view.linesize[i] = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(image, i));
        }
        ok = CVPixelBufferGetWidth(image) >= static_cast<size_t>(frame.width) &&
             CVPixelBufferGetHeight(image) >= static_cast<size_t>(frame.height) && hashPlanes(view, hash);
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    } else
#endif
    if (frame.format == AV_PIX_FMT_D3D11) {
        AVFrame* cpu = av_frame_alloc();
        if (!cpu) return false;
        if (frame.hw_frames_ctx && av_hwframe_transfer_data(cpu, &frame, 0) >= 0 &&
            cpu->width >= frame.width && cpu->height >= frame.height) {
            cpu->width = frame.width;
            cpu->height = frame.height;
            ok = hashPlanes(*cpu, hash);
        }
        av_frame_free(&cpu);
    } else {
        ok = hashPlanes(frame, hash);
    }
    if (ok) {
        std::printf("PIXEL_SOURCE size=%dx%d format=%d pts=%lld best=%lld\n", frame.width, frame.height,
                    frame.format, static_cast<long long>(frame.pts), static_cast<long long>(frame.best_effort_timestamp));
        std::printf("PIXELS pts=%.6f hash=%08x\n", pts, hash);
    }
    return ok;
}
} // namespace FluxPlayer::Probe
