/**
 * @file ColorInfo.cpp
 * @brief 色彩描述解析与矩阵系数计算
 */

#include "FluxPlayer/renderer/ColorInfo.h"

extern "C" {
#include <libavcodec/codec_par.h>
#include <libavutil/frame.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>

namespace FluxPlayer {
namespace {

/// 缺省峰值：HDR10 母版普遍是 1000 nits，没有元数据时按它估算最稳
constexpr float kDefaultPeakNits = 1000.0f;

/// 低于这个宽度按 SD 处理，用于「未指定矩阵」时的启发式（与旧版 kMinHDWidth 一致）
constexpr int kMinHDWidth = 1280;

ColorMatrix matrixFromAv(AVColorSpace avColorspace) {
    switch (avColorspace) {
    case AVCOL_SPC_BT709:
        return ColorMatrix::Bt709;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        return ColorMatrix::Bt2020;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
        return ColorMatrix::Bt601;
    default:
        return ColorMatrix::Bt709;
    }
}

TransferFunc trcFromAv(AVColorTransferCharacteristic avTrc) {
    switch (avTrc) {
    case AVCOL_TRC_SMPTE2084:
        return TransferFunc::Pq;
    case AVCOL_TRC_ARIB_STD_B67:
        return TransferFunc::Hlg;
    default:
        // BT709 / SMPTE170M / 未指定 都按 SDR 处理：它们已经是显示编码
        return TransferFunc::Sdr;
    }
}

ColorPrimaries primariesFromAv(AVColorPrimaries avPrimaries) {
    switch (avPrimaries) {
    case AVCOL_PRI_BT709:
        return ColorPrimaries::Bt709;
    case AVCOL_PRI_BT2020:
        return ColorPrimaries::Bt2020;
    case AVCOL_PRI_SMPTE432:  // Display P3
        return ColorPrimaries::DciP3;
    default:
        return ColorPrimaries::Bt709;
    }
}

/**
 * @brief 读 mastering display 元数据里的最大亮度
 *
 * FFmpeg 把它放在帧的 side data 里，而不是 AVFrame 的顶层字段；缺失时返回 0，
 * 由调用方回退默认值。
 */
float peakNitsFromSideData(const AVFrame* frame) {
    if (!frame) return 0.0f;
    for (int i = 0; i < frame->nb_side_data; ++i) {
        const AVFrameSideData* sideData = frame->side_data[i];
        if (sideData && sideData->type == AV_FRAME_DATA_MASTERING_DISPLAY_METADATA) {
            const auto* meta =
                reinterpret_cast<const AVMasteringDisplayMetadata*>(sideData->data);
            if (meta && meta->has_luminance && meta->max_luminance.den > 0) {
                return static_cast<float>(av_q2d(meta->max_luminance));
            }
        }
    }
    return 0.0f;
}

} // namespace

ColorInfo resolveColorInfo(const AVFrame* frame, const AVCodecParameters* params,
                           int frameWidth) {
    ColorInfo info;

    // 帧字段优先：编码参数是流级声明，帧字段才是这一帧的真实标记。
    const AVColorSpace colorspace =
        (frame && frame->colorspace != AVCOL_SPC_UNSPECIFIED)
            ? frame->colorspace
            : (params ? params->color_space : AVCOL_SPC_UNSPECIFIED);
    const AVColorTransferCharacteristic trc =
        (frame && frame->color_trc != AVCOL_TRC_UNSPECIFIED)
            ? frame->color_trc
            : (params ? params->color_trc : AVCOL_TRC_UNSPECIFIED);
    const AVColorPrimaries primaries =
        (frame && frame->color_primaries != AVCOL_PRI_UNSPECIFIED)
            ? frame->color_primaries
            : (params ? params->color_primaries : AVCOL_PRI_UNSPECIFIED);

    const AVColorRange range = (frame && frame->color_range != AVCOL_RANGE_UNSPECIFIED)
                                   ? frame->color_range
                                   : (params ? params->color_range : AVCOL_RANGE_UNSPECIFIED);
    info.fullRange = (range == AVCOL_RANGE_JPEG);

    // 未指定矩阵时的启发式：HD 及以上按 BT.709，SD 按 BT.601。
    // 这是业内通行做法，也和旧版渲染器行为一致。
    const bool unspecified = (colorspace == AVCOL_SPC_UNSPECIFIED ||
                              colorspace == AVCOL_SPC_RESERVED);
    info.matrix = unspecified ? (frameWidth >= kMinHDWidth ? ColorMatrix::Bt709
                                                           : ColorMatrix::Bt601)
                              : matrixFromAv(colorspace);

    info.trc = trcFromAv(trc);
    info.primaries = primariesFromAv(primaries);

    const float peak = peakNitsFromSideData(frame);
    info.peakNits = peak > 0.0f ? peak : kDefaultPeakNits;
    // 母版峰值偶尔会写 0 或荒谬值，收敛到物理上可能的区间
    info.peakNits = std::clamp(info.peakNits, 100.0f, 10000.0f);
    return info;
}

void yuvMatrixRows(ColorMatrix matrix, float out[9]) {
    // 系数来源：R = Y + Cr*(2-2*Kr)、B = Y + Cb*(2-2*Kb)、
    // G = Y - Cb*(2*Kb*(1-Kb)/Kg) - Cr*(2*Kr*(1-Kr)/Kg)，Kg = 1-Kr-Kb
    switch (matrix) {
    case ColorMatrix::Bt601:  // Kr=0.299, Kb=0.114
        out[0] = 1.0f; out[1] = 0.0f;    out[2] = 1.402f;
        out[3] = 1.0f; out[4] = -0.344f; out[5] = -0.714f;
        out[6] = 1.0f; out[7] = 1.772f;  out[8] = 0.0f;
        break;
    case ColorMatrix::Bt2020:  // Kr=0.2627, Kb=0.0593
        out[0] = 1.0f; out[1] = 0.0f;    out[2] = 1.4746f;
        out[3] = 1.0f; out[4] = -0.1646f; out[5] = -0.5714f;
        out[6] = 1.0f; out[7] = 1.8814f; out[8] = 0.0f;
        break;
    case ColorMatrix::Bt709:  // Kr=0.2126, Kb=0.0722
    default:
        out[0] = 1.0f; out[1] = 0.0f;    out[2] = 1.5748f;
        out[3] = 1.0f; out[4] = -0.1873f; out[5] = -0.4681f;
        out[6] = 1.0f; out[7] = 1.8556f; out[8] = 0.0f;
        break;
    }
}

namespace {

/**
 * @brief 黑体辐射在 sRGB 原色下的通道亮度近似（Tanner Helland 拟合）
 * @param t 色温除以 100
 */
void blackbodyRgb(float t, float out[3]) {
    // 红：低于 6600K 恒定饱和，高于则随温度回落
    out[0] = (t <= 66.0f) ? 255.0f
                          : 329.698727446f * std::pow(t - 60.0f, -0.1332047592f);

    // 绿：两段不同拟合
    out[1] = (t <= 66.0f)
                 ? 99.4708025861f * std::log(std::max(t, 1.0f)) - 161.1195681661f
                 : 288.1221695283f * std::pow(t - 60.0f, -0.0755148492f);

    // 蓝：低于 1900K 视为 0，高于 6600K 恒定饱和
    if (t >= 66.0f) {
        out[2] = 255.0f;
    } else if (t <= 19.0f) {
        out[2] = 0.0f;
    } else {
        out[2] = 138.5177312231f * std::log(t - 10.0f) - 305.0447927307f;
    }

    for (int i = 0; i < 3; ++i) {
        out[i] = std::max(out[i], 1.0f);
    }
}

} // namespace

void temperatureGains(float kelvin, float out[3]) {
    constexpr float kNeutralKelvin = 6500.0f;
    const float clamped = std::clamp(kelvin, 4000.0f, 10000.0f);

    float reference[3];
    float target[3];
    blackbodyRgb(kNeutralKelvin / 100.0f, reference);
    blackbodyRgb(clamped / 100.0f, target);

    for (int i = 0; i < 3; ++i) {
        out[i] = (reference[i] > 0.0f) ? target[i] / reference[i] : 1.0f;
    }
}

} // namespace FluxPlayer
