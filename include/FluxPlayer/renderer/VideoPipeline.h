/**
 * @file VideoPipeline.h
 * @brief 离屏合成管线：把视频源画进高精度靶面，再按比例几何呈现到屏幕
 *
 * 当前阶段（P0）只有两步：源 pass + 呈现 pass。后续阶段在同一位置插入
 * 缩放、色调映射等 pass，调用方（GLRenderer）不需要跟着改。
 *
 * 设计约束：
 * - 只依赖 OpenGL，不依赖 Player / FFmpeg：源纹理由调用方在 beginSource() 与
 *   present() 之间画进靶面，管线不关心像素格式，因此硬件零拷贝帧和软件 YUV 帧
 *   共用同一条路径，不存在「硬解下比例失效」的分支。
 * - 初始化失败即整体不可用，调用方回退单 pass 直出，不做部分降级。
 */

#pragma once

#include "FluxPlayer/renderer/DisplayGeometry.h"
#include "FluxPlayer/renderer/PictureSettings.h"
#include "FluxPlayer/renderer/RenderTarget.h"
#include "FluxPlayer/renderer/Shader.h"

#include <memory>
#include <string>

namespace FluxPlayer {

/**
 * @brief 截图动画的几何变换
 *
 * 作用在比例模式算出的显示矩形上：先按 scale 缩放，再在剩余空白里按
 * offset 定位。scale=1、offset=0 时结果与比例模式完全一致。
 */
struct FrameTransform {
    float scale = 1.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float alpha = 1.0f;
};

/**
 * @brief 呈现阶段参数
 */
struct PresentParams {
    DisplayGeometry geometry;   ///< 比例模式给出的显示矩形与采样子矩形
    FrameTransform transform;   ///< 截图动画；正常播放为默认值
    float dither = 0.0f;        ///< 去色带强度（LSB），0 关闭
    unsigned frameIndex = 0;    ///< 渲染帧计数，用于抖动在时间上错位
};

/**
 * @brief 离屏合成管线
 *
 * 所有方法都要求调用线程持有当前 OpenGL 上下文（与 GLRenderer 同线程）。
 */
class VideoPipeline {
public:
    VideoPipeline() = default;
    ~VideoPipeline() = default;

    VideoPipeline(const VideoPipeline&) = delete;
    VideoPipeline& operator=(const VideoPipeline&) = delete;

    /**
     * @brief 初始化：加载呈现着色器、探测高精度格式、创建全屏四边形
     * @param shaderDir 着色器目录（与 GLRenderer 一致，取可执行文件旁的 shaders/）
     * @return 成功返回 true；失败时管线保持不可用，调用方须回退直出
     */
    bool init(const std::string& shaderDir);

    /** @brief 释放全部 GL 资源；必须在上下文销毁前调用 */
    void destroy();

    /** @brief 管线是否可用（初始化成功且靶面可分配） */
    bool ready() const { return m_ready; }

    /** @brief 离屏靶面是否使用 16 位浮点（HDR 与增益类处理的精度前提） */
    bool highPrecision() const { return m_highPrecision; }

    /**
     * @brief 开始源 pass：绑定离屏靶面并清除
     * @param width,height 源画面尺寸（视频帧尺寸，非窗口尺寸）
     * @return 靶面不可用返回 false，此时调用方应直接画到默认帧缓冲
     *
     * 返回 true 后调用方把源画面画进当前绑定目标，然后调用 present()。
     * 本函数会把视口设为源尺寸，present() 负责恢复。
     */
    bool beginSource(int width, int height);

    /**
     * @brief 把源 pass 的结果缩放到显示尺寸（可分离两 pass）
     * @param dstWidth,dstHeight 目标尺寸，取比例模式算出的显示矩形尺寸
     * @param scaler 滤波类型；Bilinear 或尺寸一致时返回 false（不缩放）
     * @return 实际执行了缩放返回 true，此后 present() 采样缩放结果
     *
     * 必须在 beginSource() 之后、present() 之前调用。返回 false 时 present()
     * 采样源纹理，由驱动的 GL_LINEAR 完成缩放，与 v0.9.8 行为一致。
     */
    bool scaleTo(int dstWidth, int dstHeight, ScalerKind scaler);

    /**
     * @brief 结束源 pass：按几何把离屏结果呈现到默认帧缓冲
     * @param params 几何与呈现参数
     * @param fbWidth,fbHeight 帧缓冲尺寸（用于恢复视口与变换定位）
     */
    void present(const PresentParams& params, int fbWidth, int fbHeight);

private:
    /** @brief 创建全屏四边形（位置 + 纹理坐标） */
    void setupQuad();

    std::unique_ptr<Shader> m_presentShader;
    /// 可分离缩放着色器；加载失败时缩放退化为 GL_LINEAR，不影响其他 pass
    std::unique_ptr<Shader> m_scaleShader;
    RenderTarget m_source;
    /// 水平 pass 的输出：宽为目标宽度、高仍为源高度
    RenderTarget m_scaleHorizontal;
    /// 垂直 pass 的输出：目标尺寸，present 采样它
    RenderTarget m_scaleOutput;

    unsigned int m_vao = 0;
    unsigned int m_vbo = 0;

    bool m_ready = false;
    bool m_highPrecision = false;
    /// 本帧是否执行了缩放，决定 present 采样哪张纹理
    bool m_scaledValid = false;
    /// 上一次已记录的缩放目标尺寸，用于缩放变化时打印一次日志
    int m_lastScaledWidth = 0;
    int m_lastScaledHeight = 0;
};

} // namespace FluxPlayer
