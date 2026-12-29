#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

// 只负责平台和格式协商。是否允许硬解由各入口自己的设置决定。
namespace FluxPlayer::videoHardware {
#if defined(_WIN32)
inline constexpr auto device = AV_HWDEVICE_TYPE_D3D11VA;
inline constexpr auto pixelFormat = AV_PIX_FMT_D3D11;
#elif defined(__APPLE__)
inline constexpr auto device = AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
inline constexpr auto pixelFormat = AV_PIX_FMT_VIDEOTOOLBOX;
#else
inline constexpr auto device = AV_HWDEVICE_TYPE_NONE;
inline constexpr auto pixelFormat = AV_PIX_FMT_NONE;
#endif

inline bool supportsDevice(const AVCodec* codec) {
    if (!codec || device == AV_HWDEVICE_TYPE_NONE) return false;
    for (int i = 0; ; ++i) {
        const auto* cfg = avcodec_get_hw_config(codec, i);
        if (!cfg) return false;
        if (cfg->device_type == device && cfg->pix_fmt == pixelFormat &&
            (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) return true;
    }
}

inline const AVCodec* decoder(AVCodecID id) {
    if (device == AV_HWDEVICE_TYPE_NONE) return nullptr;
    // 同一格式可能有多个实现，默认解码器（如 libdav1d）不一定支持目标设备。
    void* it = nullptr;
    while (const auto* codec = av_codec_iterate(&it)) {
        if (codec->id != id || !av_codec_is_decoder(codec)) continue;
        if (supportsDevice(codec)) return codec;
    }
    return nullptr;
}

inline AVPixelFormat chooseFormat(AVCodecContext*, const AVPixelFormat* formats) {
    for (auto p = formats; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == pixelFormat) return *p;
    // 设备拒绝当前 profile 后，FFmpeg 会移除硬件格式并再次询问。
    for (auto p = formats; *p != AV_PIX_FMT_NONE; ++p) {
        const auto* desc = av_pix_fmt_desc_get(*p);
        if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return AV_PIX_FMT_NONE;
}
} // namespace FluxPlayer::videoHardware
