#pragma once

#include "FluxPlayer/core/PacketQueue.h"
#include "FluxPlayer/decoder/Frame.h"
#include "FluxPlayer/decoder/SeekPreroll.h"
#include <algorithm>
#include <array>
#include <memory>
extern "C" {
#include <libavutil/hwcontext.h>
}

namespace FluxPlayer {

// 视频线程私有。只保存从请求落点到下一独立访问点的完整短尾，绝不把一张
// 热点截图当作可续播的解码器状态。输入换代销毁 Worker 时一并释放。
class HotGop {
    static constexpr int kFrames = 8;
    static constexpr int kPacketBytes = 6 * 1024 * 1024;
    struct Entry {
        std::array<AVPacket*, 513> packets{};
        std::array<Frame, kFrames> frames;
        int count = 0, first = -1, ready = 0, bytes = 0;
        bool closed = false;
        double target = 0;
        ~Entry() { for (auto* p : packets) av_packet_free(&p); }
    };
    std::unique_ptr<Entry> pending_;
    // 短尾共享原两项的总预算；构建中的候选仍独立限制在 8 帧、6 MiB。
    std::array<std::unique_ptr<Entry>, 4> recent_;
    void publish() {
        auto& e = *pending_;
        if (!e.closed || e.first + e.ready != e.count - 1) return;
        std::rotate(recent_.begin(), recent_.end() - 1, recent_.end());
        recent_[0] = std::move(pending_);
        int frames = 0, bytes = 0;
        for (auto& item : recent_) {
            if (!item) break;
            frames += item->ready;
            bytes += item->bytes;
            if (frames > 2 * kFrames || bytes > 2 * kPacketBytes) item.reset();
        }
    }
public:
    void cancel() { pending_.reset(); }
    // 可从完整短尾的任一后续落点续播。仍校验全部压缩样本，不能跳过参考链校验。
    template<class Emit>
    bool begin(PacketQueue& queue, const AVPacket& key, int serial, double target, Emit emit) {
        cancel();
        for (auto it = recent_.begin(); it != recent_.end(); ++it) {
            const auto& item = *it;
            if (!item || target < item->target) continue;
            auto& e = *item;
            int start = 0;
            while (start < e.ready && SeekPreroll::beforeTarget(e.frames[start].getPTS(), target)) ++start;
            if (start == e.ready) continue;
            std::array<Frame, kFrames> copies;
            for (int i = start; i < e.ready; ++i) if (!copies[i].refFrom(e.frames[i])) return false;
            if (!queue.consumeMatchingGop(key, e.packets.data(), e.count, serial)) break;
            for (int i = start; i < e.ready && queue.serial() == serial; ++i)
                if (!emit(copies[i])) break;
            std::rotate(recent_.begin(), it, it + 1);
            return true;
        }
        pending_.reset(new (std::nothrow) Entry);
        if (pending_) pending_->target = target;
        return false;
    }

    void packet(const AVPacket& p, AVRational tb) {
        if (!pending_ || pending_->closed) return;
        auto& e = *pending_;
        if (!SeekPreroll::validNal(&p, p.flags & AV_PKT_FLAG_KEY) || !SeekPreroll::ordered(p) || p.pos < 0 ||
            p.size > kPacketBytes - e.bytes || e.count >= 513 ||
            (e.count && p.pts <= e.packets[e.count - 1]->pts)) return cancel();
        if (e.count && (p.flags & AV_PKT_FLAG_KEY)) {
            if (e.first < 0) return cancel();
            e.closed = true;
        } else {
            if (e.first < 0 && !SeekPreroll::beforeTarget(p.pts * av_q2d(tb), e.target)) e.first = e.count;
            if (e.first >= 0 && e.count - e.first >= kFrames) return cancel();
        }
        auto* copy = av_packet_clone(&p);
        if (!copy) return cancel();
        e.packets[e.count++] = copy;
        e.bytes += p.size;
        publish();
    }

    void output(const Frame& raw) {
        if (!pending_ || pending_->first < 0 || SeekPreroll::beforeTarget(raw.getPTS(), pending_->target)) return;
        auto& e = *pending_;
        auto* src = raw.getAVFrame();
        const int next = e.first + e.ready;
        if (!src || raw.isPTSEstimated() || src->decode_error_flags || (src->flags & AV_FRAME_FLAG_CORRUPT) ||
            src->width <= 0 || src->height <= 0 || src->width > 1920 || src->height > 1080 ||
            e.ready >= kFrames || next >= e.count || src->pts != e.packets[next]->pts) return cancel();
        auto& dst = e.frames[e.ready];
        if (src->format == AV_PIX_FMT_D3D11) {
            // 不长期占用 FFmpeg 固定大小的 D3D11 解码 surface 池。
            auto* cpu = dst.getAVFrame();
            if (!cpu || !src->hw_frames_ctx || av_hwframe_transfer_data(cpu, src, 0) < 0 ||
                cpu->format != AV_PIX_FMT_NV12 || av_frame_copy_props(cpu, src) < 0) return cancel();
            cpu->width = src->width;
            cpu->height = src->height;
            dst.setPTS(raw.getPTS());
        } else if (!dst.refFrom(raw)) return cancel();
        ++e.ready;
        publish();
    }
};
} // namespace FluxPlayer
