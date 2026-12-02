/**
 * @file PictureSettings.cpp
 * @brief 画面处理参数实现：档位名称解析与抖动量收敛
 */

#include "FluxPlayer/renderer/PictureSettings.h"

#include "FluxPlayer/utils/StringUtil.h"

#include <algorithm>

namespace FluxPlayer {
namespace {

/// 抖动强度上限：超过 2 LSB 就从「抹平色带」变成「可见噪点」。
constexpr float kMaxDither = 2.0f;

} // namespace

float PictureSettings::effectiveDither() const {
    // preset=Off 必须彻底回到 v0.9.8 的画面：抖动会改变每一个平坦区像素，
    // 只要漏判一次，「关掉画质增强」就不再等价于旧版本。
    if (preset == PicturePreset::Off) return 0.0f;
    return std::clamp(dither, 0.0f, kMaxDither);
}

ScalerKind PictureSettings::effectiveScaler() const {
    return preset == PicturePreset::Off ? ScalerKind::Bilinear : scaler;
}

const char* picturePresetName(PicturePreset preset) {
    switch (preset) {
    case PicturePreset::Off:      return "off";
    case PicturePreset::Standard: return "standard";
    case PicturePreset::High:     return "high";
    case PicturePreset::Custom:   return "custom";
    }
    return "standard";
}

const char* scalerKindName(ScalerKind kind) {
    switch (kind) {
    case ScalerKind::Bilinear: return "bilinear";
    case ScalerKind::Bicubic:  return "bicubic";
    case ScalerKind::Lanczos3: return "lanczos3";
    }
    return "lanczos3";
}

bool parseScalerKind(const char* name, ScalerKind& out) {
    if (!name) return false;
    if (equalsIgnoreCaseAscii(name, "bilinear")) { out = ScalerKind::Bilinear; return true; }
    if (equalsIgnoreCaseAscii(name, "bicubic"))  { out = ScalerKind::Bicubic;  return true; }
    if (equalsIgnoreCaseAscii(name, "lanczos3")) { out = ScalerKind::Lanczos3; return true; }
    return false;
}

bool parsePicturePreset(const char* name, PicturePreset& out) {
    if (!name) return false;
    if (equalsIgnoreCaseAscii(name, "off"))      { out = PicturePreset::Off;      return true; }
    if (equalsIgnoreCaseAscii(name, "standard")) { out = PicturePreset::Standard; return true; }
    if (equalsIgnoreCaseAscii(name, "high"))     { out = PicturePreset::High;     return true; }
    if (equalsIgnoreCaseAscii(name, "custom"))   { out = PicturePreset::Custom;   return true; }
    return false;
}

} // namespace FluxPlayer
