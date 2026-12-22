#pragma once

#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}

namespace FluxPlayer {

// 单个 Seek 候选私有。交接压缩包所有权，不共享 FFmpeg 输入或设备对象。
class DashPacketSource {
public:
    DashPacketSource() = default;
    DashPacketSource(const DashPacketSource&) = delete;
    DashPacketSource& operator=(const DashPacketSource&) = delete;
    ~DashPacketSource() {
        for (auto& p : ring_) av_packet_unref(&p);
        clearHistory();
    }

    // 由 Demuxer 在首次 read 前启用。历史只由读取线程访问，不跨媒体或画质共享。
    void enableHistory() { keepHistory_ = true; }

    // 只复用已经消费的连续区间；回放到末端后自然接上未消费的环形队列。
    // 失败时不改变现有回放游标。视频按 DTS 验证覆盖，避免把未来的 P 帧当成已覆盖的 B 帧。
    bool rewind(double target, AVRational video, AVRational audio) {
        if (!keepHistory_ || target <= 0 || video.num <= 0 || video.den <= 0 ||
            audio.num <= 0 || audio.den <= 0) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        if (done_ && result_ != AVERROR_EOF) return false;
        size_t key = history_.size();
        bool videoCovered = false, audioCovered = false, audioStart = false;
        for (size_t i = history_.size(); i > 0; --i) {
            const auto* p = history_[i - 1];
            if (p->stream_index == 0) {
                videoCovered |= p->dts * av_q2d(video) >= target;
                if ((p->flags & AV_PKT_FLAG_KEY) && p->pts * av_q2d(video) <= target) {
                    key = i - 1;
                    break;
                }
            } else {
                audioCovered |= p->pts * av_q2d(audio) >= target;
                audioStart |= p->pts * av_q2d(audio) <= target;
            }
        }
        if (key == history_.size() || !videoCovered || !audioCovered || !audioStart) return false;
        cursor_ = key;
        return true;
    }

    static bool compatible(const AVStream* expected, const AVStream* actual) {
        if (!expected || !actual || !expected->codecpar || !actual->codecpar ||
            expected->time_base.num <= 0 || expected->time_base.den <= 0 ||
            actual->time_base.num <= 0 || actual->time_base.den <= 0) return false;
        const auto& a = *expected->codecpar;
        const auto& b = *actual->codecpar;
        if (a.codec_id == AV_CODEC_ID_NONE || a.codec_id != b.codec_id || a.codec_type != b.codec_type ||
            a.extradata_size < 0 || a.extradata_size != b.extradata_size ||
            (a.extradata_size && (!a.extradata || !b.extradata ||
                                  std::memcmp(a.extradata, b.extradata, a.extradata_size)))) return false;
        if (a.codec_type == AVMEDIA_TYPE_VIDEO)
            return a.width > 0 && a.height > 0 && a.width == b.width && a.height == b.height;
        if (a.codec_type != AVMEDIA_TYPE_AUDIO || a.sample_rate <= 0 || a.sample_rate != b.sample_rate)
            return false;
#if LIBAVCODEC_VERSION_MAJOR >= 59
        return a.ch_layout.nb_channels == b.ch_layout.nb_channels;
#else
        return a.channels == b.channels;
#endif
    }

    template<class Cancel>
    bool push(AVPacket* packet, Cancel cancelled) {
        if (!packet || !packet->data || packet->size <= 0) return false;
        std::unique_lock<std::mutex> lock(mutex_);
        // 超过预算的单个大关键帧只允许独占空队列，不复制负载。
        while (!done_ && !cancelled() && (count_ == ring_.size() ||
               (count_ && bytes_ > kMaxBytes - packet->size)))
            changed_.wait_for(lock, std::chrono::milliseconds(10));
        if (done_ || cancelled()) return false;
        bytes_ += packet->size;
        av_packet_move_ref(&ring_[(head_ + count_) % ring_.size()], packet);
        ++count_;
        changed_.notify_one();
        return true;
    }

    template<class Cancel>
    int read(AVPacket* packet, Cancel cancelled) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (cursor_ < history_.size()) {
            if (cancelled()) return AVERROR_EXIT;
            av_packet_unref(packet);
            const int ret = av_packet_ref(packet, history_[cursor_]);
            if (ret == 0) ++cursor_;
            return ret;
        }
        while (!count_ && !done_ && !cancelled()) changed_.wait_for(lock, std::chrono::milliseconds(10));
        if (cancelled()) return AVERROR_EXIT;
        if (!count_) return result_;
        av_packet_unref(packet);
        av_packet_move_ref(packet, &ring_[head_]);
        head_ = (head_ + 1) % ring_.size();
        --count_;
        bytes_ -= packet->size;
        changed_.notify_one();
        lock.unlock();
        if (keepHistory_) remember(packet);
        return 0;
    }

    void finish(bool success) {
        std::lock_guard<std::mutex> lock(mutex_);
        done_ = true;
        result_ = success ? AVERROR_EOF : AVERROR(EIO);
        changed_.notify_all();
    }

private:
    static constexpr int kHistoryBytes = 12 * 1024 * 1024;
    std::deque<AVPacket*> history_;
    size_t cursor_ = 0;
    int historyBytes_ = 0;
    int64_t lastDts_[2] = {AV_NOPTS_VALUE, AV_NOPTS_VALUE};
    bool keepHistory_ = false;

    void clearHistory() {
        for (auto* p : history_) av_packet_free(&p);
        history_.clear();
        cursor_ = historyBytes_ = 0;
        lastDts_[0] = lastDts_[1] = AV_NOPTS_VALUE;
    }

    void remember(const AVPacket* packet) {
        const int track = packet->stream_index;
        if (track < 0 || track > 1 || packet->size > kHistoryBytes || packet->side_data_elems ||
            packet->pts == AV_NOPTS_VALUE || packet->dts == AV_NOPTS_VALUE ||
            (packet->flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD))) return clearHistory();
        if (packet->dts <= lastDts_[track]) clearHistory();
        if (history_.empty() && (track != 0 || !(packet->flags & AV_PKT_FLAG_KEY))) return;
        auto* copy = av_packet_clone(packet);
        if (!copy) return clearHistory();
        lastDts_[track] = packet->dts;
        history_.push_back(copy);
        historyBytes_ += packet->size;
        while (history_.size() > 2048 || historyBytes_ > kHistoryBytes) {
            historyBytes_ -= history_.front()->size;
            av_packet_free(&history_.front());
            history_.pop_front();
        }
        cursor_ = history_.size();
    }

    static constexpr int kMaxBytes = 8 * 1024 * 1024;
    std::array<AVPacket, 256> ring_{};
    std::mutex mutex_;
    std::condition_variable changed_;
    size_t head_ = 0, count_ = 0;
    int bytes_ = 0, result_ = AVERROR(EIO);
    bool done_ = false;
};
} // namespace FluxPlayer
