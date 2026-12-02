/**
 * @file DisplayGeometry.cpp
 * @brief 比例模式几何计算实现
 *
 * 取整与夹紧规则直接决定画面是否会出现 1 像素黑边渗色或越界采样，
 * 因此每个分支都写成显式的、可复述的规则，不依赖浮点行为的偶然结果。
 */

#include "FluxPlayer/renderer/DisplayGeometry.h"
#include "FluxPlayer/utils/StringUtil.h"

#include <algorithm>
#include <cmath>

namespace FluxPlayer {
namespace {

/// 非法输入与极端缩放下矩形至少保留 1 像素，避免调用方把 0 尺寸当成「已渲染」。
constexpr int kMinExtent = 1;

} // namespace

DisplayGeometry computeDisplayGeometry(ViewportMode mode,
                                       int videoW, int videoH,
                                       int fbW, int fbH) {
    DisplayGeometry geometry;

    // 任一维度非法都返回零矩形：调用方据此跳过绘制，而不是画一个退化四边形。
    if (videoW <= 0 || videoH <= 0 || fbW <= 0 || fbH <= 0) {
        return geometry;
    }

    // Stretch：不看比例，直接铺满。这是 v0.9.8 及之前的行为。
    if (mode == ViewportMode::Stretch) {
        geometry.rect.w = fbW;
        geometry.rect.h = fbH;
        geometry.resample = (videoW != fbW || videoH != fbH);
        return geometry;
    }

    // Fill：矩形铺满整个帧缓冲，裁切只体现在采样 uv 上。
    // glViewport 做不到这一点——视口只能把画面整体缩小塞进矩形，无法放大后裁掉超出部分。
    if (mode == ViewportMode::Fill) {
        const double scale = std::max(static_cast<double>(fbW) / videoW,
                                      static_cast<double>(fbH) / videoH);
        const double dispW = videoW * scale;
        const double dispH = videoH * scale;

        geometry.rect.w = fbW;
        geometry.rect.h = fbH;
        // 浮点误差会让 dispW 恰好等于 fbW 时算出 1.0000001，必须先夹到 1。
        geometry.uv.w = static_cast<float>(std::min(1.0, fbW / dispW));
        geometry.uv.h = static_cast<float>(std::min(1.0, fbH / dispH));
        geometry.uv.x = (1.0f - geometry.uv.w) * 0.5f;
        geometry.uv.y = (1.0f - geometry.uv.h) * 0.5f;
        geometry.resample = true;
        return geometry;
    }

    double scale = 0.0;
    if (mode == ViewportMode::Pixel) {
        // 整数倍 1:1：宁可留黑边也不做非整数缩放。视频比窗口大时下限为 1 倍，
        // 随后被夹紧到帧缓冲，等价于 Fit。
        const double maxIntegerScale =
            std::floor(std::min(static_cast<double>(fbW) / videoW,
                                static_cast<double>(fbH) / videoH));
        scale = std::max(1.0, maxIntegerScale);
    } else {
        // Fit（默认）：整幅可见，多出来的是黑边。
        scale = std::min(static_cast<double>(fbW) / videoW,
                         static_cast<double>(fbH) / videoH);
    }

    // 先四舍五入再夹紧：四舍五入保比例，夹紧保证绝不越过帧缓冲边界
    // （越界会让边缘采样到矩形外的黑边像素，出现 1 像素亮边）。
    const int w = std::clamp(static_cast<int>(std::llround(videoW * scale)), kMinExtent, fbW);
    const int h = std::clamp(static_cast<int>(std::llround(videoH * scale)), kMinExtent, fbH);

    geometry.rect.w = w;
    geometry.rect.h = h;
    // 居中：奇数余数留在右侧与上方，最多 1 像素不对称。
    geometry.rect.x = (fbW - w) / 2;
    geometry.rect.y = (fbH - h) / 2;
    geometry.resample = (w != videoW || h != videoH);
    return geometry;
}

const char* viewportModeName(ViewportMode mode) {
    switch (mode) {
    case ViewportMode::Fit:     return "fit";
    case ViewportMode::Fill:    return "fill";
    case ViewportMode::Stretch: return "stretch";
    case ViewportMode::Pixel:   return "pixel";
    }
    return "fit";
}

DisplayRect applyFrameTransform(const DisplayRect& base,
                                float scale, float offsetX, float offsetY,
                                int fbWidth, int fbHeight) {
    DisplayRect result = base;
    if (fbWidth <= 0 || fbHeight <= 0 || result.w <= 0 || result.h <= 0) {
        return DisplayRect{};
    }
    if (scale > 0.0f && scale != 1.0f) {
        result.w = std::clamp(static_cast<int>(std::llround(base.w * scale)),
                              kMinExtent, fbWidth);
        result.h = std::clamp(static_cast<int>(std::llround(base.h * scale)),
                              kMinExtent, fbHeight);
    }

    const int freeW = std::max(0, fbWidth - result.w);
    const int freeH = std::max(0, fbHeight - result.h);
    // 已经贴边的方向没有可移动空间，保持原位而不是回弹到 0。
    const int spanX = std::max(0, freeW - base.x * 2);
    const int spanY = std::max(0, freeH - base.y * 2);

    result.x = base.x + static_cast<int>(std::llround(offsetX * spanX));
    result.y = base.y + static_cast<int>(std::llround(offsetY * spanY));
    result.x = std::clamp(result.x, 0, freeW);
    result.y = std::clamp(result.y, 0, freeH);
    return result;
}

bool parseViewportMode(const char* name, ViewportMode& out) {
    if (!name) return false;
    if (equalsIgnoreCaseAscii(name, "fit"))     { out = ViewportMode::Fit;     return true; }
    if (equalsIgnoreCaseAscii(name, "fill"))    { out = ViewportMode::Fill;    return true; }
    if (equalsIgnoreCaseAscii(name, "stretch")) { out = ViewportMode::Stretch; return true; }
    if (equalsIgnoreCaseAscii(name, "pixel"))   { out = ViewportMode::Pixel;   return true; }
    return false;
}

} // namespace FluxPlayer
