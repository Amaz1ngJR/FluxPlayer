#pragma once

#include "FluxPlayer/utils/Config.h"
#include "VideoDecodeHardware.h"

namespace FluxPlayer {

// 每次预览只读一次主开关。只下载最终选中的一帧供 swscale 使用。
class PreviewDecoder {
public:
    enum class Mode { Accurate, Keyframe, Browser };
    explicit PreviewDecoder(bool hardware = Config::getInstance().read(&Config::Settings::hwaccel))
        : hardware_(hardware) {}
    ~PreviewDecoder() { avcodec_free_context(&ctx_); }
    PreviewDecoder(const PreviewDecoder&) = delete;
    PreviewDecoder& operator=(const PreviewDecoder&) = delete;

    AVCodecContext* open(const AVCodecParameters* par, Mode mode) {
        if (hardware_ && tryOpen(videoHardware::decoder(par->codec_id), par, mode, true))
            return ctx_;
        return tryOpen(avcodec_find_decoder(par->codec_id), par, mode, false) ? ctx_ : nullptr;
    }

    AVCodecContext* restart() {
        if (ctx_) avcodec_flush_buffers(ctx_);
        return ctx_;
    }

    // 硬件错误可能直到首包或读回时才暴露。调用者可从关键帧重新开始一次。
    bool retrySoftware() {
        if (!ctx_ || !ctx_->hw_device_ctx) return false;
        avcodec_free_context(&ctx_);
        hardware_ = false;
        return true;
    }

    static bool makeReadable(AVFrame* frame, bool& hardwareDecoded) {
        const auto* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
        if (!desc) return false;
        hardwareDecoded = (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) != 0;
        if (!hardwareDecoded) return true;
        if (!frame->hw_frames_ctx) return false;
        auto* cpu = av_frame_alloc();
        if (!cpu) return false;
        const bool ok = av_hwframe_transfer_data(cpu, frame, 0) >= 0;
        if (ok) {
            av_frame_unref(frame);
            av_frame_move_ref(frame, cpu);
        }
        av_frame_free(&cpu);
        return ok;
    }

private:
    AVCodecContext* ctx_ = nullptr;
    bool hardware_;

    bool tryOpen(const AVCodec* codec, const AVCodecParameters* par, Mode mode, bool hardware) {
        avcodec_free_context(&ctx_);
        if (!codec || !(ctx_ = avcodec_alloc_context3(codec)) ||
            avcodec_parameters_to_context(ctx_, par) < 0) return false;
        if (mode != Mode::Accurate) ctx_->thread_count = 1;
        if (mode == Mode::Keyframe) ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
        if (mode == Mode::Browser) ctx_->max_pixels = 4096 * 2304;
        if (hardware) {
            if (av_hwdevice_ctx_create(&ctx_->hw_device_ctx, videoHardware::device, nullptr, nullptr, 0) < 0)
                return false;
            ctx_->get_format = videoHardware::chooseFormat;
        }
        return avcodec_open2(ctx_, codec, nullptr) >= 0;
    }
};
} // namespace FluxPlayer
