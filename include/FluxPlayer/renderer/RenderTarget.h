/**
 * @file RenderTarget.h
 * @brief 离屏渲染靶面：FBO + 颜色纹理，支持高精度格式
 *
 * 只负责「分配、绑定、释放」三件事，不参与任何绘制策略：管线决定什么时候
 * 绑哪个靶面，渲染器决定画什么。这样 P1/P2 增加中间 pass 时不需要动这里。
 */

#pragma once

namespace FluxPlayer {

/**
 * @brief 颜色附件格式
 *
 * Rgba16f 用于保持 8-bit 源经过色彩曲线后的精度；驱动不支持作为 FBO 附件时
 * 退到 Rgba8，代价是任何增益/曲线都会产生断层。
 */
enum class RenderTargetFormat {
    Rgba8,
    Rgba16f
};

/**
 * @brief 离屏渲染靶面（不可拷贝，随对象生命周期持有 GL 资源）
 *
 * 所有方法的调用线程必须有当前 OpenGL 上下文，且必须与创建时是同一个上下文。
 */
class RenderTarget {
public:
    RenderTarget() = default;
    ~RenderTarget();

    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    /**
     * @brief 确保靶面尺寸与格式正确，尺寸或格式变化时重建
     * @return 分配成功（FBO 完整）返回 true；失败时保留原有资源不变
     *
     * 重建失败不做任何自动降级，由调用方决定是退回 8-bit 还是关闭管线：
     * 静默降级会让「为什么画面有断层」变成无法解释的问题。
     */
    bool ensureSize(int width, int height, RenderTargetFormat format);

    /** @brief 绑定为当前绘制目标 */
    void bind() const;

    /** @brief 解绑回默认帧缓冲 */
    static void unbind();

    /** @brief 释放 GL 资源；重复调用安全 */
    void destroy();

    unsigned int texture() const { return m_texture; }
    int width() const { return m_width; }
    int height() const { return m_height; }
    bool valid() const { return m_fbo != 0; }

    /**
     * @brief 探测格式能否作为 FBO 颜色附件
     *
     * GL 3.3 core 的 RGBA16F 纹理一定可创建，但可作为颜色附件需要
     * EXT_color_buffer_float / ARB_color_buffer_float（部分驱动还要 half_float）。
     * 只能实测：创建一个 1x1 的 FBO 检查完整性，规范会拒绝不支持的组合。
     */
    static bool isFormatRenderable(RenderTargetFormat format);

private:
    unsigned int m_fbo = 0;
    unsigned int m_texture = 0;
    int m_width = 0;
    int m_height = 0;
    RenderTargetFormat m_format = RenderTargetFormat::Rgba16f;
};

} // namespace FluxPlayer
