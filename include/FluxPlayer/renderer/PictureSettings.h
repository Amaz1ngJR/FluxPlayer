/**
 * @file PictureSettings.h
 * @brief 画面处理参数：比例模式、呈现阶段的抖动量、画质档位
 *
 * 这些值由 Config 提供、经 Player 注入渲染器；渲染器只读，不反向回写。
 * 字段按实施阶段逐步增加，同一时刻只保留真正被管线消费的项，避免出现
 * 「配置里能改但没有代码读」的半成品开关。
 */

#pragma once

#include "FluxPlayer/renderer/DisplayGeometry.h"

namespace FluxPlayer {

/**
 * @brief 画质档位
 *
 * Off 表示完全绕过多 pass 管线，退回 v0.9.8 的单 pass 直出；它同时会把所有
 * 单项增强强制归零（见 effectiveDither），否则「关掉画质增强」就成了一句空话。
 */
enum class PicturePreset {
    Off,       ///< 单 pass 直出
    Standard,  ///< 离屏合成 + 去色带
    High,      ///< 离屏合成 + 高质量缩放
    Custom     ///< 用户逐项调整过，档位名不再代表具体组合
};

/**
 * @brief 缩放滤波
 *
 * Bilinear 不做重采样 pass，直接依赖呈现阶段的 GL_LINEAR，行为与 v0.9.8 一致；
 * 另外两种走可分离两 pass 着色器，代价是每帧多两次全屏绘制。
 */
enum class ScalerKind {
    Bilinear,
    Bicubic,
    Lanczos3
};

/**
 * @brief 画面处理参数
 */
struct PictureSettings {
    PicturePreset preset = PicturePreset::Standard;
    ViewportMode aspectMode = ViewportMode::Fit;
    ScalerKind scaler = ScalerKind::Lanczos3;
    /// 拖动窗口时是否锁定视频宽高比；全屏与最大化时不生效
    bool lockAspectOnResize = true;
    /// HDR（PQ / HLG）是否做色调映射；关闭时按旧行为直接截断
    bool hdrToneMap = true;
    /// HDR 映射后保留的峰值亮度（nits）
    float targetPeakNits = 200.0f;
    /// 色温（K），6500 为不改变
    float colorTemperature = 6500.0f;
    /// 输出 gamma，2.2 为不改变
    float gamma = 2.2f;
    /// 饱和度倍率，1.0 为不改变
    float saturation = 1.0f;
    /// 去色带抖动强度，单位 LSB；0 关闭
    float dither = 1.0f;

    /**
     * @brief 实际生效的抖动量（LSB）
     *
     * preset=Off 时强制 0：这条规则是「preset=off 与 v0.9.8 逐像素一致」的
     * 前提，放在类型里而不是调用点，避免某条渲染分支漏判。
     */
    float effectiveDither() const;

    /**
     * @brief 实际生效的缩放滤波
     *
     * preset=Off 时强制 Bilinear：离屏 pass 仍会跑（比例几何依赖它），但重采样
     * 必须交回驱动的 GL_LINEAR，否则关掉画质增强后画面纹理感会变。
     */
    ScalerKind effectiveScaler() const;

    /**
     * @brief 实际生效的 HDR 色调映射开关
     *
     * preset=Off 时关闭：旧版本对 PQ/HLG 没有任何处理，关掉画质增强必须回到那个
     * 行为，否则「对比新旧版本」这件事就不成立了。
     */
    bool effectiveHdrToneMap() const {
        return preset != PicturePreset::Off && hdrToneMap;
    }

    /**
     * @brief 色度精细上采样是否启用
     *
     * 与预设同步：关闭画质增强时回到纯双线性，保证与旧版本逐像素一致。
     */
    bool effectiveChromaSharp() const { return preset != PicturePreset::Off; }

    /**
     * @brief 是否需要执行 Grade 阶段（色温 / gamma / 饱和度）
     *
     * 三项都为默认值时整段跳过：pow 与通道乘法虽然便宜，但没必要在每一帧、
     * 每个像素上为一个恒等变换付出代价。
     */
    bool effectiveGrade() const {
        if (preset == PicturePreset::Off) return false;
        return colorTemperature != 6500.0f || gamma != 2.2f || saturation != 1.0f;
    }
};

/** @brief 档位名称（配置值与日志用） */
const char* picturePresetName(PicturePreset preset);

/**
 * @brief 解析档位名称
 * @param name 配置字符串，允许大小写差异
 * @param out  解析结果；仅在返回 true 时写入
 */
bool parsePicturePreset(const char* name, PicturePreset& out);

/** @brief 缩放滤波名称（配置值与日志用） */
const char* scalerKindName(ScalerKind kind);

/**
 * @brief 解析缩放滤波名称
 * @param name 配置字符串，允许大小写差异
 * @param out  解析结果；仅在返回 true 时写入
 */
bool parseScalerKind(const char* name, ScalerKind& out);

} // namespace FluxPlayer
