/**
 * @file VideoPipeline.cpp
 * @brief 离屏合成管线实现
 */

#include "FluxPlayer/renderer/VideoPipeline.h"

#include "FluxPlayer/utils/Logger.h"

#include <glad/glad.h>

#include <algorithm>
#include <cmath>

namespace FluxPlayer {
namespace {

/// 单 pass 的最大 tap 数：12 个已能覆盖 4:1 缩小，再多对观感没有收益，只增加带宽
constexpr int kMaxTaps = 12;

/**
 * @brief 按缩放比计算单方向的采样数
 *
 * 放大时核宽固定 3 输出像素，6 个 tap 足够；缩小时核被拉宽到 3*ratio 源像素，
 * 采样间距取 max(1, ratio/2)（最多半个输出像素一个 tap），据此推出需要的 tap 数。
 */
int tapCountFor(float ratio) {
    if (ratio <= 1.0f) return 6;
    const float step = std::max(1.0f, ratio * 0.5f);
    int taps = static_cast<int>(std::ceil(6.0f * ratio / step)) + 1;
    if (taps < 4) taps = 4;
    if (taps > kMaxTaps) taps = kMaxTaps;
    // 偶数便于以中心对称取 tap，避免半像素偏移导致整体轻微位移
    if (taps % 2 != 0) --taps;
    return taps;
}

} // namespace

bool VideoPipeline::init(const std::string& shaderDir) {
    m_presentShader = std::make_unique<Shader>();
    if (!m_presentShader->loadFromFile(shaderDir + "/fullscreen.vert",
                                       shaderDir + "/present.frag")) {
        LOG_ERROR("VideoPipeline: failed to load present shader");
        m_presentShader.reset();
        return false;
    }

    // 缩放着色器失败不致命：只是退回 GL_LINEAR，几何与去色带仍然可用。
    m_scaleShader = std::make_unique<Shader>();
    if (!m_scaleShader->loadFromFile(shaderDir + "/fullscreen.vert",
                                     shaderDir + "/scale.frag")) {
        LOG_WARN("VideoPipeline: scale shader unavailable, falling back to bilinear");
        m_scaleShader.reset();
    } else {
        m_scaleShader->use();
        m_scaleShader->setInt("texSrc", 0);
        m_scaleShader->unuse();
    }

    // 16F 只影响精度，不影响功能：不可用时退 8-bit 继续跑，但要记下来，
    // 供后续阶段禁用 PQ/HLG 等「8-bit 下必然分层」的功能。
    m_highPrecision = RenderTarget::isFormatRenderable(RenderTargetFormat::Rgba16f);

    setupQuad();
    if (m_vao == 0) {
        LOG_ERROR("VideoPipeline: failed to create quad");
        m_presentShader.reset();
        return false;
    }

    m_presentShader->use();
    m_presentShader->setInt("texVideo", 0);
    m_presentShader->unuse();

    m_ready = true;
    LOG_INFO(std::string("VideoPipeline ready (RGBA16F: ") +
             (m_highPrecision ? "yes" : "no") + ")");
    return true;
}

void VideoPipeline::setupQuad() {
    // 顶点顺序与 GLRenderer::setupQuad 一致：NDC 左上角对应纹理坐标 (0,0)。
    const float vertices[] = {
        -1.0f,  1.0f, 0.0f,  0.0f, 0.0f,
        -1.0f, -1.0f, 0.0f,  0.0f, 1.0f,
         1.0f, -1.0f, 0.0f,  1.0f, 1.0f,

        -1.0f,  1.0f, 0.0f,  0.0f, 0.0f,
         1.0f, -1.0f, 0.0f,  1.0f, 1.0f,
         1.0f,  1.0f, 0.0f,  1.0f, 0.0f
    };

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                          (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(1);

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
}

bool VideoPipeline::beginSource(int width, int height) {
    if (!m_ready) return false;

    const RenderTargetFormat format =
        m_highPrecision ? RenderTargetFormat::Rgba16f : RenderTargetFormat::Rgba8;
    if (!m_source.ensureSize(width, height, format)) {
        // 探测通过但实际分配失败（显存不足、多显示器大尺寸）时只退精度，
        // 不整体关闭管线：8-bit 仍能正确呈现几何与去色带。
        if (m_highPrecision) {
            LOG_WARN("VideoPipeline: RGBA16F allocation failed, falling back to RGBA8");
            m_highPrecision = false;
            if (!m_source.ensureSize(width, height, RenderTargetFormat::Rgba8)) {
                m_ready = false;
                LOG_ERROR("VideoPipeline disabled: offscreen target unavailable");
                return false;
            }
        } else {
            m_ready = false;
            LOG_ERROR("VideoPipeline disabled: offscreen target unavailable");
            return false;
        }
    }

    m_source.bind();
    m_scaledValid = false;
    glViewport(0, 0, width, height);
    // 源 pass 必须无条件写满靶面：任何残留混合状态都会让结果依赖上一帧。
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return true;
}

bool VideoPipeline::scaleTo(int dstWidth, int dstHeight, ScalerKind scaler) {
    if (!m_ready || !m_scaleShader || scaler == ScalerKind::Bilinear) return false;
    if (dstWidth <= 0 || dstHeight <= 0) return false;
    if (dstWidth == m_source.width() && dstHeight == m_source.height()) return false;

    const RenderTargetFormat format =
        m_highPrecision ? RenderTargetFormat::Rgba16f : RenderTargetFormat::Rgba8;
    if (!m_scaleHorizontal.ensureSize(dstWidth, m_source.height(), format) ||
        !m_scaleOutput.ensureSize(dstWidth, dstHeight, format)) {
        LOG_WARN("VideoPipeline: scale target allocation failed, falling back to bilinear");
        m_scaleShader.reset();
        return false;
    }

    const int kernel = (scaler == ScalerKind::Lanczos3) ? 1 : 0;
    // 缩放比变化时记一条：判断「为什么这一帧变糊了」只需看 tap 数与缩放比是否匹配。
    if (dstWidth != m_lastScaledWidth || dstHeight != m_lastScaledHeight) {
        LOG_INFO(std::string("Scaler: ") + scalerKindName(scaler) +
                 " " + std::to_string(m_source.width()) + "x" + std::to_string(m_source.height()) +
                 " -> " + std::to_string(dstWidth) + "x" + std::to_string(dstHeight) +
                 " (taps " + std::to_string(tapCountFor(static_cast<float>(m_source.width()) / dstWidth)) +
                 "/" + std::to_string(tapCountFor(static_cast<float>(m_source.height()) / dstHeight)) + ")");
        m_lastScaledWidth = dstWidth;
        m_lastScaledHeight = dstHeight;
    }

    // 第一遍：水平。输出宽为目标宽，高保持源高。
    m_scaleHorizontal.bind();
    glViewport(0, 0, dstWidth, m_source.height());
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_source.texture());
    m_scaleShader->use();
    m_scaleShader->setInt("texSrc", 0);
    m_scaleShader->setInt("dir", 0);
    m_scaleShader->setInt("kernel", kernel);
    m_scaleShader->setVec2("srcSize", static_cast<float>(m_source.width()),
                           static_cast<float>(m_source.height()));
    m_scaleShader->setVec2("dstSize", static_cast<float>(dstWidth),
                           static_cast<float>(m_source.height()));
    {
        const float ratio = static_cast<float>(m_source.width()) / dstWidth;
        m_scaleShader->setFloat("ratio", ratio);
        m_scaleShader->setInt("tapCount", tapCountFor(ratio));
    }
    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    m_scaleShader->unuse();

    // 第二遍：垂直。输入是第一遍结果，宽已匹配，只剩高度需要缩。
    m_scaleOutput.bind();
    glViewport(0, 0, dstWidth, dstHeight);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_scaleHorizontal.texture());
    m_scaleShader->use();
    m_scaleShader->setInt("texSrc", 0);
    m_scaleShader->setInt("dir", 1);
    m_scaleShader->setInt("kernel", kernel);
    m_scaleShader->setVec2("srcSize", static_cast<float>(dstWidth),
                           static_cast<float>(m_source.height()));
    m_scaleShader->setVec2("dstSize", static_cast<float>(dstWidth),
                           static_cast<float>(dstHeight));
    {
        const float ratio = static_cast<float>(m_source.height()) / dstHeight;
        m_scaleShader->setFloat("ratio", ratio);
        m_scaleShader->setInt("tapCount", tapCountFor(ratio));
    }
    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    m_scaleShader->unuse();
    glBindTexture(GL_TEXTURE_2D, 0);

    m_scaledValid = true;
    return true;
}

void VideoPipeline::present(const PresentParams& params, int fbWidth, int fbHeight) {
    RenderTarget::unbind();

    if (!m_ready || m_presentShader == nullptr ||
        params.geometry.rect.w <= 0 || params.geometry.rect.h <= 0) {
        glViewport(0, 0, fbWidth, fbHeight);
        return;
    }

    const DisplayRect rect = applyFrameTransform(params.geometry.rect,
                                                 params.transform.scale,
                                                 params.transform.offsetX,
                                                 params.transform.offsetY,
                                                 fbWidth, fbHeight);
    glViewport(rect.x, rect.y, rect.w, rect.h);

    // 截图动画要求半透明；正常播放关掉混合，避免多一次读改写。
    if (params.transform.alpha < 1.0f) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }

    // 缩放成功时呈现缩放结果，否则由 GL_LINEAR 在呈现阶段做双线性。
    const unsigned int sourceTexture = m_scaledValid ? m_scaleOutput.texture()
                                                     : m_source.texture();
    const int sourceWidth = m_scaledValid ? m_scaleOutput.width() : m_source.width();
    const int sourceHeight = m_scaledValid ? m_scaleOutput.height() : m_source.height();

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sourceTexture);

    const UvRect& uv = params.geometry.uv;
    m_presentShader->use();
    m_presentShader->setInt("texVideo", 0);
    m_presentShader->setVec4("uvRect", uv.x, uv.y, uv.w, uv.h);
    m_presentShader->setFloat("alpha", params.transform.alpha);
    m_presentShader->setFloat("ditherAmount", params.dither);
    // 只把低 3 位传给着色器：长时间播放后帧计数会超出 float 精确表示范围。
    m_presentShader->setFloat("frameIndex", static_cast<float>(params.frameIndex & 7u));
    m_presentShader->setVec2("srcSize", static_cast<float>(sourceWidth),
                             static_cast<float>(sourceHeight));

    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);

    m_presentShader->unuse();
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);

    // 恢复整帧缓冲视口：后续 ImGui 绘制依赖它，且不能假设调用方会重置。
    glViewport(0, 0, fbWidth, fbHeight);
}

void VideoPipeline::destroy() {
    if (m_vbo != 0) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_vao != 0) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
    m_source.destroy();
    m_scaleHorizontal.destroy();
    m_scaleOutput.destroy();
    m_scaleShader.reset();
    m_presentShader.reset();
    m_ready = false;
}

} // namespace FluxPlayer
