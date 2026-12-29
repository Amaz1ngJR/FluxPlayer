/**
 * @file VideoDecoder.h
 * @brief 视频解码器，将压缩视频数据解码并转换为 YUV420P 格式
 */

#pragma once

#include "Frame.h"
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libavutil/hwcontext.h>
}

namespace FluxPlayer {

/**
 * @brief 视频解码器，基于 FFmpeg libavcodec 和 libswscale
 *
 * 负责将压缩的视频数据包（H.264/H.265/VP9等）解码为原始帧，
 * 并通过 SwsContext 转换为 YUV420P 格式供 GLRenderer 渲染。
 * 采用 FFmpeg 异步解码模式：先 sendPacket() 再 receiveFrame()。
 */
class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();

    /**
     * @brief 初始化视频解码器
     * @param codecParams 从 Demuxer 获取的视频编解码器参数
     * @param timeBase    视频流的时间基准，用于将 PTS 转换为秒
     * @return 成功返回 true，失败返回 false
     */
    bool init(const AVCodecParameters* codecParams, AVRational timeBase, bool forceSoftware = false);

    /** @brief 关闭解码器，释放解码器上下文和格式转换器 */
    void close();

    /**
     * @brief 向解码器发送压缩的视频数据包
     * @param packet 待解码的 AVPacket（来自 Demuxer）
     * @return 仅包被接受返回 true；false 时查询 lastResult()，EAGAIN 须取帧后重发原包
     */
    bool sendPacket(AVPacket* packet);

    /**
     * @brief 从解码器接收一帧解码后的视频数据
     *
     * 接收成功后会自动设置帧的 PTS 和类型。
     * @param frame 用于接收解码数据的 Frame 对象
     * @return 成功返回 true，需要更多数据或出错返回 false
     */
    bool receiveFrame(Frame& frame);

    /// 最近一次 send/receive 的 FFmpeg 返回码；仅解码所属线程访问。
    int lastResult() const { return lastResult_; }

    /** @brief 刷新解码器缓冲区，seek 操作后必须调用以清除残留帧 */
    void flush();
    // 仅解码线程在送包前调用，参考帧判定交给 codec。
    void setSkipNonReference(bool skip);
    bool canSkipDuringSeek(const AVPacket* packet, double target, double interval) const;

    // ==================== 视频属性 ====================

    /** @brief 获取视频宽度（像素） */
    int getWidth() const { return m_width; }

    /** @brief 获取视频高度（像素） */
    int getHeight() const { return m_height; }

    /**
     * @brief 获取解码后的原始像素格式
     * @return FFmpeg 像素格式枚举（如 AV_PIX_FMT_YUV420P）
     */
    AVPixelFormat getPixelFormat() const { return m_pixelFormat; }

    /**
     * @brief 将解码帧准备为队列可持有的格式
     *
     * 硬件解码帧：直接引用原始 GPU AVFrame，保留到渲染线程
     * 软件解码帧：YUV420P 直接引用；其他格式通过 sws_scale 转换
     * @param srcFrame 源帧（解码器输出）
     * @param dstFrame 目标帧（可渲染格式）
     * @return 成功返回 true，失败返回 false
     */
    bool prepareFrame(AVFrame* srcFrame, Frame& dstFrame);

    /// 当前输入打开时的选择。设备不可用、格式协商失败或重建软解均不改变它。
    bool hardwareRequested() const { return hardwareRequested_; }

    /** @brief 是否正在使用硬件加速解码 */
    bool isHWAccelActive() const { return m_hwDeviceCtx && !softwareOutput_; }

    /** @brief 获取当前硬件加速设备类型，未启用时返回 AV_HWDEVICE_TYPE_NONE */
    AVHWDeviceType getHWDeviceType() const;

    /** @brief 获取 FFmpeg 硬件设备上下文的借用指针，所有权仍归 VideoDecoder */
    AVBufferRef* getHWDeviceContext() const { return m_hwDeviceCtx; }
    const AVCodecParameters* codecParameters() const { return m_savedCodecParams; }
    AVRational timeBase() const { return m_timeBase; }

    /**
     * @brief 在播放线程启动前将已打开的硬件解码器重建为软件解码器
     *
     * 当 OpenGL 与硬件设备没有原生互操作能力时调用。这样可避免使用
     * av_hwframe_transfer_data 形成伪零拷贝链路。
     */
    bool disableHardwareAcceleration();

private:
    bool hardwareRequested_ = false;
    bool softwareOutput_ = false; // 仅解码线程跟踪协商结果，保留设备引用供后续格式切换使用
    bool openCodec(const AVCodecParameters* codecParams, AVRational timeBase, bool tryHardware);
    int lastResult_ = 0;
    AVCodecContext* m_codecCtx;     ///< 视频解码器上下文
    SwsContext* m_swsCtx;           ///< 图像格式转换上下文（延迟初始化）
    AVRational m_timeBase;          ///< 视频流时间基准，用于 PTS 计算

    int m_width;                    ///< 视频宽度（像素）
    int m_height;                   ///< 视频高度（像素）
    AVPixelFormat m_pixelFormat;    ///< 解码后的原始像素格式

    // ==================== 硬件加速 ====================
    AVBufferRef*  m_hwDeviceCtx;    ///< 硬件设备上下文，null = 软件解码

    // ==================== 硬件降级 ====================
    /// 保存原始参数供降级重建使用，由 init() 填充，close() 释放
    AVCodecParameters* m_savedCodecParams;
    /// 连续 sendPacket 失败计数，仅用于日志节流；硬件路径不因失败自动降级
    int m_hwFailCount;
    /// 硬件解码遇到坏包后进入「等关键帧」状态：丢弃至下一个 IDR 再恢复喂包，
    /// 避免参考帧链断裂后持续报错。点播/直播共用，由 flush() 与 seek 清除。
    bool m_waitingForKeyframe = false;
    /// 本次「等关键帧」期间丢弃的包数，仅用于一次性诊断日志
    int m_droppedUntilKeyframe = 0;
    /// 连续缺失 PTS 计数，用于日志节流；收到有效时间戳后清零
    int m_missingPtsCount;

    /** @brief 按平台优先级尝试初始化硬件解码设备 */
    bool initHWAccel(AVCodecContext* codecCtx);

    /**
     * @brief 硬件解码不可恢复时，降级为纯软件解码并重建解码器上下文
     * VideoToolbox 参考帧丢失后整个线程池损坏，flush 无效，必须完全重建
     *
     * 仅在启动期由调用方显式请求（如零拷贝互操作不可用）时使用；
     * 运行中的解码失败不会自动走到这里。
     */
    bool reinitAsSoftware();

public:
    /// 是否处于「等待关键帧恢复」状态（诊断/测试用）。
    bool isWaitingForKeyframe() const { return m_waitingForKeyframe; }
    /// 取消「等待关键帧」状态（测试与外部恢复路径用）。
    void clearKeyframeWait() { m_waitingForKeyframe = false; m_droppedUntilKeyframe = 0; }
};

} // namespace FluxPlayer
