#pragma once

#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/SeekPreroll.h"
#include "FluxPlayer/decoder/Frame.h"
#ifdef __APPLE__
#include <VideoToolbox/VideoToolbox.h>
#endif
#include <atomic>
#include <deque>
#include <map>
#include <utility>
#ifdef FLUX_SEEK_PROBE
#include "../../tests/integration/SeekTrace.h"
#endif

namespace FluxPlayer {

// 对长预滚先检查压缩包。只有遇到第二个独立 IDR，且之前所有显示时间都早于目标，
// 才能整段跳过。中途命中、时间轴异常、EOF、超预算时按原顺序还给解码器。
class AvcSeekWindow {
public:
    AvcSeekWindow() = default;
    AvcSeekWindow(const AvcSeekWindow&) = delete;
    AvcSeekWindow& operator=(const AvcSeekWindow&) = delete;
    ~AvcSeekWindow() { reset(); }

    void reset() {
        for (auto* p : packets_) av_packet_free(&p);
        packets_.clear();
        bytes_ = 0;
        draining_ = false;
    }

    bool pop(AVPacket* out) {
        if (!draining_ || packets_.empty()) return false;
        av_packet_move_ref(out, packets_.front());
        av_packet_free(&packets_.front());
        packets_.pop_front();
        return true;
    }

    bool hold(AVPacket* p, bool& start, const AVCodecParameters* codec, AVRational tb, double target) {
        if (draining_ || (!start && packets_.empty())) return false;
        const bool key = (p->flags & AV_PKT_FLAG_KEY) != 0;
        const bool ok = SeekPreroll::avcSample(*p, key, codec) &&
            (packets_.empty() || p->dts > packets_.back()->dts);
        if (ok && key && !packets_.empty()) {
            reset();
            start = true;
#ifdef FLUX_SEEK_PROBE
            std::printf("DECODE skipped-gop=1\n");
#endif
        }
        const double pts = p->pts * av_q2d(tb);
        if (packets_.empty() && (!ok || !key || target - pts < 1.0)) return false;
        if (ok && SeekPreroll::beforeTarget(pts, target) && packets_.size() < 256 &&
            p->size <= 6 * 1024 * 1024 - bytes_) {
            if (auto* saved = av_packet_alloc()) {
                bytes_ += p->size;
                av_packet_move_ref(saved, p);
                packets_.push_back(saved);
                return true;
            }
        }
        if (packets_.empty()) return false;
        auto* first = packets_.front();
        packets_.pop_front();
        std::swap(*first, *p);
        packets_.push_back(first);
        draining_ = true;
        start = true;
        return false;
    }

private:
    std::deque<AVPacket*> packets_;
    int bytes_ = 0;
    bool draining_ = false;
};

// DecodeWorker 独占。支持无重排 HEVC 和以 IDR 开始的渐进式 AVC。
// 共享历史、取消和重放。D3D11VA 使用 FFmpeg 管理的参考池；VT 另有独立会话。
class HardwarePreroll {
public:
    enum class Result { Normal, Consumed, Output };
    HardwarePreroll() = default;
    HardwarePreroll(const HardwarePreroll&) = delete;
    HardwarePreroll& operator=(const HardwarePreroll&) = delete;
    ~HardwarePreroll() { reset(); }

    void reset() {
        close();
        av_packet_free(&boundary_);
        ffmpeg_ = nullptr;
        for (auto* p : history_) av_packet_free(&p);
        history_.clear();
        bytes_ = 0;
        replay_ = false;
        completedPTS_ = -1.0;
        delivered_ = AV_NOPTS_VALUE;
    }

    // 只报告已排空的批次或实际取出的旧帧，提交到驱动不代表完成解码。
    double completedPTS() const { return completedPTS_; }
    void advanceTarget(double target) {
        // 同一 GOP 内再次前跳时延用已有参考链，不为中间每一帧等待显示 surface。
        if (nativeActive() && delivered_ != AV_NOPTS_VALUE && target > target_) {
            target_ = target;
            completedPTS_ = -1.0;
        }
    }
    bool hasReplay() const { return replay_ && !history_.empty(); }
    bool replay(AVPacket* out) {
        if (boundary_) {
            av_packet_move_ref(out, boundary_);
            av_packet_free(&boundary_);
            return true;
        }
        if (!replay_ || history_.empty()) return false;
        auto* p = history_.front();
        history_.pop_front();
        av_packet_move_ref(out, p);
        av_packet_free(&p);
        return true;
    }

    bool alreadyDelivered(int64_t pts) {
        if (!replay_ || delivered_ == AV_NOPTS_VALUE || pts == AV_NOPTS_VALUE) return false;
        if (pts <= delivered_) return true;
        delivered_ = AV_NOPTS_VALUE;
        return false;
    }

    Result process(VideoDecoder& decoder, AVPacket* p, bool start, bool aligning, double target, Frame& out) {
        if (replay_) return Result::Normal;
        const bool key = p->flags & AV_PKT_FLAG_KEY;
        const bool active = ffmpeg_ || nativeActive();
        if (!active && !start) return Result::Normal;
        const bool avc = decoder.codecParameters()->codec_id == AV_CODEC_ID_H264;
        if (active && (key || !p->data)) {
            if (avc && key && !SeekPreroll::avcSample(*p, true, decoder.codecParameters())) return fallback(p);
#ifdef __APPLE__
            if (!pending_.empty()) {
                // 保留下一 IDR/EOF，排空当前 GOP 后再交给 FFmpeg。
                boundary_ = av_packet_alloc();
                if (!boundary_) return fallback(p);
                av_packet_move_ref(boundary_, p);
                return emit(out);
            }
            if (avc && nativeActive() && (VTDecompressionSessionWaitForAsynchronousFrames(session_) || failed_))
                return fallback(p);
#endif
            // 目标刚好位于下一个 IDR 时，继续用已初始化的同一硬解会话。
            // IDR 不依赖上一 GOP，后续恢复只需保留这个新起点。
            if (!avc || !key || !nativeActive() || !aligning || p->dts <= last_) {
                if (!avc && !ffmpeg_ && delivered_ == AV_NOPTS_VALUE) return fallback(p);
                reset();
                return Result::Normal;
            }
            for (auto* old : history_) av_packet_free(&old);
            history_.clear();
            bytes_ = 0;
            delivered_ = AV_NOPTS_VALUE;
            target_ = target;
        }
        if (!active && (!start || !key)) return Result::Normal;
#ifdef FLUX_SEEK_PROBE
        if (Probe::disableNativeSeek) return Result::Normal;
        if (Probe::failNativeSeek && active && history_.size() == 32) {
            Probe::prerollFaultInjected = true;
            return fallback(p);
        }
#endif
        const auto tb = decoder.timeBase();
        const double pts = p->pts * av_q2d(tb);
        // 不猜测分片、参数集变更或开放 GOP 的前导帧排序。
        bool disposable = false;
        const bool valid = avc ? SeekPreroll::avcSample(*p, key, decoder.codecParameters(), &disposable) :
            SeekPreroll::ordered(*p) && SeekPreroll::validNal(p, key);
        if (!valid || (active && p->dts <= last_) || history_.size() >= 512 ||
            p->size > 16 * 1024 * 1024 - bytes_)
            return active ? fallback(p) : Result::Normal;
        if (!active) {
            bool pipeline = decoder.getHWDeviceType() == AV_HWDEVICE_TYPE_D3D11VA;
#ifdef FLUX_SEEK_PROBE
            pipeline = pipeline || Probe::forcePacketPipeline;
#endif
            if (pipeline) {
                ffmpeg_ = &decoder;
                decoder.setSkipNonReference(false);
            } else {
#ifdef __APPLE__
                if (decoder.getHWDeviceType() != AV_HWDEVICE_TYPE_VIDEOTOOLBOX ||
                    !open(decoder.codecParameters())) { close(); return Result::Normal; }
#else
                return Result::Normal;
#endif
            }
            target_ = target;
        }
        // 在目标前交还同一个 FFmpeg 上下文，不 flush、不重送，保留解码器在途帧。
        if (ffmpeg_ && pts >= target_ - 0.5) {
#ifdef FLUX_SEEK_PROBE
            std::printf("DECODE pipeline packets=%zu\n", history_.size());
            Probe::packetPipelineUsed = true;
#endif
            reset();
            return Result::Normal;
        }
        auto* saved = av_packet_clone(p);
        if (!saved) return fallback(p);
        history_.push_back(saved);
        bytes_ += p->size;
        last_ = p->dts;
        // 保留完整重放链；仅在尚未提交目标及其后重排帧时跳过无引用的旧图像。
        if (disposable && aligning && SeekPreroll::beforeTarget(pts, target_) &&
            delivered_ == AV_NOPTS_VALUE && !submittedTarget_) {
#ifdef FLUX_SEEK_PROBE
            ++discarded_;
#endif
            return Result::Consumed;
        }
        if (!SeekPreroll::beforeTarget(pts, target_)) submittedTarget_ = true;
        if (ffmpeg_) {
            // 优先填满设备提交队列。仅遇反压时取出已解码的旧帧，不能跳过参考包。
            if (submitPacket(saved, out)) return Result::Consumed;
            av_packet_free(&history_.back());
            history_.pop_back();
            return fallback(p);
        }
#ifdef __APPLE__
        const bool skip = SeekPreroll::beforeTarget(pts, target_);
        if (!submit(saved, skip)) {
            close();
            av_packet_free(&history_.back());
            history_.pop_back();
            return fallback(p);
        }
        if (skip) {
            if (submitted_ % kBatch == 0) completedPTS_ = p->dts * av_q2d(tb);
            if (avc && !pending_.empty() && pending_.begin()->first <= p->dts) return emit(out);
            return Result::Consumed;
        }
        auto* frame = out.getAVFrame();
        out.unreference();
        frame->buf[0] = av_buffer_create(reinterpret_cast<uint8_t*>(image_), 1,
            [](void*, uint8_t* ptr) { CVPixelBufferRelease(reinterpret_cast<CVPixelBufferRef>(ptr)); },
            nullptr, AV_BUFFER_FLAG_READONLY);
        if (!frame->buf[0]) {
            av_packet_free(&history_.back());
            history_.pop_back();
            return fallback(p);
        }
        frame->data[3] = reinterpret_cast<uint8_t*>(image_);
        frame->format = AV_PIX_FMT_VIDEOTOOLBOX;
        frame->width = static_cast<int>(CVPixelBufferGetWidth(image_));
        frame->height = static_cast<int>(CVPixelBufferGetHeight(image_));
        frame->pts = frame->best_effort_timestamp = p->pts;
        frame->sample_aspect_ratio = decoder.codecParameters()->sample_aspect_ratio;
        image_ = nullptr;
        out.setPTS(pts);
        out.setPTSEstimated(false);
        if (avc) {
            // 严格递增 DTS 且 PTS >= DTS，未来包不可能在当前 DTS 前显示。
            auto [it, inserted] = pending_.try_emplace(p->pts);
            if (!inserted || pending_.size() > 16 || !it->second.refFrom(out)) {
                out.unreference();
                av_packet_free(&history_.back());
                history_.pop_back();
                return fallback(p);
            }
            out.unreference();
            return pending_.begin()->first <= p->dts ? emit(out) : Result::Consumed;
        }
        delivered_ = p->pts;
        return Result::Output;
#else
        return Result::Normal;
#endif
    }

private:
    bool nativeActive() const {
#ifdef __APPLE__
        return session_ != nullptr;
#else
        return false;
#endif
    }

    bool submitPacket(AVPacket* packet, Frame& out) {
        while (!ffmpeg_->sendPacket(packet)) {
            if (ffmpeg_->lastResult() != AVERROR(EAGAIN) || !ffmpeg_->receiveFrame(out)) return false;
            const bool old = !out.isPTSEstimated() && SeekPreroll::beforeTarget(out.getPTS(), target_);
            if (old) completedPTS_ = out.getPTS();
            out.unreference();
            if (!old) return false;
        }
        return true;
    }

#ifdef __APPLE__
    Result emit(Frame& out) {
        auto it = pending_.begin();
        delivered_ = it->first;
        std::swap(out, it->second);
        pending_.erase(it);
        return Result::Output;
    }

    bool open(const AVCodecParameters* c) {
        if (c->codec_id == AV_CODEC_ID_H264) {
            if (c->extradata_size > 1024 * 1024) return false;
            const auto* b = c->extradata;
            const int len = c->extradata_size;
            if (len < 11 || (b[5] & 31) != 1) return false;
            const int sps = b[6] * 256 + b[7];
            if (sps < 4 || sps > len - 11 || b[8 + sps] != 1) return false;
            const int pps = b[9 + sps] * 256 + b[10 + sps];
            if (pps < 2 || pps > len - 11 - sps) return false;
            const uint8_t* sets[] = {b + 8, b + 11 + sps};
            const size_t sizes[] = {size_t(sps), size_t(pps)};
            if (CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, 2, sets, sizes, 4, &format_))
                return false;
            return createSession();
        }
        if (c->width <= 0 || c->height <= 0 || c->extradata_size > 1024 * 1024 ||
            c->extradata_size < 23 || !c->extradata ||
            c->extradata[0] != 1 || (c->extradata[21] & 3) != 3) return false;
        const uint8_t* sets[3]{};
        size_t sizes[3]{};
        const auto* b = c->extradata;
        int pos = 23;
        for (int a = 0; a < b[22]; ++a) {
            if (pos + 3 > c->extradata_size) return false;
            const int index = (b[pos] & 63) - 32;
            const int count = b[pos + 1] * 256 + b[pos + 2];
            pos += 3;
            for (int i = 0; i < count; ++i) {
                if (pos + 2 > c->extradata_size) return false;
                const int size = b[pos] * 256 + b[pos + 1];
                pos += 2;
                if (size < 2 || size > c->extradata_size - pos) return false;
                if (index >= 0 && index < 3) {
                    if (sets[index]) return false;
                    sets[index] = b + pos;
                    sizes[index] = size;
                }
                pos += size;
            }
        }
        if (!sets[0] || !sets[1] || !sets[2] ||
            CMVideoFormatDescriptionCreateFromHEVCParameterSets(nullptr, 3, sets, sizes, 4, nullptr, &format_)) return false;
        return createSession();
    }

    bool createSession() {
        VTDecompressionOutputCallbackRecord callback{output, this};
        const void* key = kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder;
        const void* value = kCFBooleanTrue;
        auto spec = CFDictionaryCreate(nullptr, &key, &value, 1, nullptr, nullptr);
        if (!spec) return false;
        const auto status = VTDecompressionSessionCreate(nullptr, format_, spec, nullptr, &callback, &session_);
        CFRelease(spec);
        if (!status) VTSessionSetProperty(session_, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
        failed_ = false;
        return status == noErr;
    }

    static void output(void* opaque, void* ref, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image,
                       CMTime, CMTime) {
        auto* self = static_cast<HardwarePreroll*>(opaque);
        if (status) self->failed_ = true;
        else if (ref && image) self->image_ = CVPixelBufferRetain(image);
    }

    static constexpr size_t kBatch = 32;
    size_t submitted_ = 0;
    bool submit(AVPacket* p, bool skip) {
        CMBlockBufferRef block = nullptr;
        // history_ 持有 AVPacket，直到 WaitForAsynchronousFrames 完成。
        if (CMBlockBufferCreateWithMemoryBlock(nullptr, p->data, p->size, kCFAllocatorNull,
                nullptr, 0, p->size, 0, &block)) return false;
        CMSampleBufferRef sample = nullptr;
        const size_t size = p->size;
        auto status = CMSampleBufferCreateReady(nullptr, block, format_, 1, 0, nullptr, 1, &size, &sample);
        CFRelease(block);
        if (status) return false;
        // 允许驱动流水执行，目标前的回调不持有 surface。定期收敛在途工作，限制抢占延迟。
        // 参考帧仍完整解码，跳过不需要显示的输出 surface。
        const VTDecodeFrameFlags flags = kVTDecodeFrame_EnableAsynchronousDecompression |
            (skip ? kVTDecodeFrame_DoNotOutputFrame : 0);
        status = VTDecompressionSessionDecodeFrame(session_, sample, flags, skip ? nullptr : this, nullptr);
        CFRelease(sample);
        ++submitted_;
        if (!status && (!skip || submitted_ % kBatch == 0))
            status = VTDecompressionSessionWaitForAsynchronousFrames(session_);
        return !status && !failed_ && (skip || (image_ && CVPixelBufferGetIOSurface(image_) &&
            CVPixelBufferGetPixelFormatType(image_) == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
    }

#endif
    void close() {
        submittedTarget_ = false;
#ifdef FLUX_SEEK_PROBE
        if (discarded_) std::printf("DASH_AVC target=%.6f discarded=%d\n", target_, discarded_);
        discarded_ = 0;
#endif
#ifdef __APPLE__
        submitted_ = 0;
        pending_.clear();
        if (session_) {
            VTDecompressionSessionWaitForAsynchronousFrames(session_);
            VTDecompressionSessionInvalidate(session_);
            CFRelease(session_);
            session_ = nullptr;
        }
        if (format_) { CFRelease(format_); format_ = nullptr; }
        if (image_) { CVPixelBufferRelease(image_); image_ = nullptr; }
#endif
    }

    Result fallback(AVPacket* p) {
        close();
        if (ffmpeg_) { ffmpeg_->flush(); ffmpeg_ = nullptr; }
        if (history_.empty()) return Result::Normal;
#ifdef FLUX_SEEK_PROBE
        std::printf("DECODE fallback packets=%zu\n", history_.size());
#endif
        // 交换当前包与首包，后续按原序送回已 flush 的 FFmpeg，保留 EOF。
        auto* first = history_.front();
        history_.pop_front();
        std::swap(*first, *p);
        history_.push_back(first);
        replay_ = true;
        return Result::Normal;
    }

#ifdef __APPLE__
    VTDecompressionSessionRef session_ = nullptr;
    std::map<int64_t, Frame> pending_;
    CMVideoFormatDescriptionRef format_ = nullptr;
    CVPixelBufferRef image_ = nullptr;
    std::atomic<bool> failed_{false};
#endif
    VideoDecoder* ffmpeg_ = nullptr; // 借用 DecodeWorker 所属解码器，不跨线程。
    std::deque<AVPacket*> history_;
    bool submittedTarget_ = false;
#ifdef FLUX_SEEK_PROBE
    int discarded_ = 0;
#endif
    AVPacket* boundary_ = nullptr;
    int bytes_ = 0;
    double target_ = 0.0;
    double completedPTS_ = -1.0;
    int64_t last_ = 0, delivered_ = AV_NOPTS_VALUE;
    bool replay_ = false;
};
} // namespace FluxPlayer
