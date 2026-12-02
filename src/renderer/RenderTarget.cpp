/**
 * @file RenderTarget.cpp
 * @brief 离屏渲染靶面实现
 */

#include "FluxPlayer/renderer/RenderTarget.h"

#include "FluxPlayer/utils/Logger.h"

#include <glad/glad.h>

#include <string>

namespace FluxPlayer {
namespace {

GLint internalFormat(RenderTargetFormat format) {
    return format == RenderTargetFormat::Rgba16f ? GL_RGBA16F : GL_RGBA8;
}

const char* formatName(RenderTargetFormat format) {
    return format == RenderTargetFormat::Rgba16f ? "RGBA16F" : "RGBA8";
}

/**
 * @brief 创建 1x1 探测纹理 + FBO 并检查完整性
 *
 * 部分驱动对 RGBA16F 的颜色附件支持取决于内部格式与类型组合，只有真实建一次
 * FBO 才能得到确定答案。
 */
bool probeRenderable(GLenum format) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(format), 1, 1, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &texture);
    return status == GL_FRAMEBUFFER_COMPLETE;
}

} // namespace

RenderTarget::~RenderTarget() {
    // 析构时不主动调用 GL：上下文可能已销毁（窗口关闭顺序），
    // 此时调用 glDelete* 会命中已失效的函数指针。必须由拥有者显式 destroy()。
}

bool RenderTarget::ensureSize(int width, int height, RenderTargetFormat format) {
    if (width <= 0 || height <= 0) return false;

    if (m_fbo != 0 && m_width == width && m_height == height && m_format == format) {
        return true;
    }

    // 尺寸/格式变化时先释放旧资源，避免同时持有两套纹理。
    destroy();

    glGenTextures(1, &m_texture);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    // 线性过滤：present 阶段依赖它在离屏纹理上完成缩放，与旧直出路径的
    // GL_LINEAR 行为一致，保证 preset=off 时画面不变。
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat(format), width, height, 0,
                 GL_RGBA, format == RenderTargetFormat::Rgba16f ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE,
                 nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_texture, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOG_WARN(std::string("RenderTarget: incomplete FBO (") + formatName(format) + ", " +
                 std::to_string(width) + "x" + std::to_string(height) +
                 ", status 0x" + std::to_string(static_cast<unsigned>(status)) + ")");
        destroy();
        return false;
    }

    m_width = width;
    m_height = height;
    m_format = format;
    return true;
}

void RenderTarget::bind() const {
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
}

void RenderTarget::unbind() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void RenderTarget::destroy() {
    if (m_fbo != 0) {
        glDeleteFramebuffers(1, &m_fbo);
        m_fbo = 0;
    }
    if (m_texture != 0) {
        glDeleteTextures(1, &m_texture);
        m_texture = 0;
    }
    m_width = 0;
    m_height = 0;
}

bool RenderTarget::isFormatRenderable(RenderTargetFormat format) {
    if (format == RenderTargetFormat::Rgba8) return true;
    return probeRenderable(GL_RGBA16F);
}

} // namespace FluxPlayer
