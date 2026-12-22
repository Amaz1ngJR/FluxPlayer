/**
 * @file PacketQueue.cpp
 * @brief 线程安全压缩数据包队列实现，对标 ffplay PacketQueue
 */

#include "FluxPlayer/core/PacketQueue.h"
#include "FluxPlayer/utils/Logger.h"
#include <cmath>
#include <chrono>
#include <cstring>

extern "C" {
#include <libavutil/avutil.h>
}

namespace FluxPlayer {

PacketQueue::PacketQueue()
    : first_(nullptr)
    , last_(nullptr)
    , nbPackets_(0)
    , byteSize_(0)
    , durationTs_(0)
    , serial_(0)
    , timeBase_{0, 1} {
}

PacketQueue::~PacketQueue() {
    abort();
    std::lock_guard<std::mutex> lock(mutex_);
    flushLocked();
}

void PacketQueue::setTimeBase(AVRational tb) {
    std::lock_guard<std::mutex> lock(mutex_);
    timeBase_ = tb;
}

bool PacketQueue::put(AVPacket* pkt) {
    if (abort_.load()) {
        // abort 状态丢弃包数据，避免调用方残留引用
        av_packet_unref(pkt);
        return false;
    }

    Node* node = new (std::nothrow) Node;
    if (!node) {
        LOG_ERROR("PacketQueue::put: 节点内存分配失败");
        av_packet_unref(pkt);
        return false;
    }
    node->pkt = av_packet_alloc();
    if (!node->pkt) {
        LOG_ERROR("PacketQueue::put: AVPacket 分配失败");
        delete node;
        av_packet_unref(pkt);
        return false;
    }
    // 转移数据所有权：调用方的 pkt 返回后变为空包，可直接复用
    av_packet_move_ref(node->pkt, pkt);
    node->next = nullptr;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        node->serial = serial_;
        if (last_) {
            last_->next = node;
        } else {
            first_ = node;
        }
        last_ = node;
        ++nbPackets_;
        byteSize_ += node->pkt->size + static_cast<int64_t>(sizeof(Node));
        durationTs_ += node->pkt->duration;
    }
    cond_.notify_one();
    return true;
}

void PacketQueue::putNullPacket(int streamIndex) {
    // EOF 标记：data=NULL, size=0 的空包，stream_index 标记所属流。
    // 解码线程取到后向解码器送入 drain 信号，取尽残留帧后结束。
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) {
        LOG_ERROR("PacketQueue::putNullPacket: AVPacket 分配失败");
        return;
    }
    pkt->data = nullptr;
    pkt->size = 0;
    pkt->stream_index = streamIndex;
    put(pkt);
    av_packet_free(&pkt);
}

void PacketQueue::popLocked(AVPacket* out) {
    Node* node = first_;
    first_ = node->next;
    if (!first_) last_ = nullptr;
    --nbPackets_;
    byteSize_ -= node->pkt->size + static_cast<int64_t>(sizeof(Node));
    durationTs_ -= node->pkt->duration;
    if (out) av_packet_move_ref(out, node->pkt);
    av_packet_free(&node->pkt);
    delete node;
}

int PacketQueue::skipToKeyframe(double clock, int expectedSerial, double lead) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!first_ || abort_.load() || serial_ != expectedSerial || !std::isfinite(clock) ||
        timeBase_.num <= 0 || timeBase_.den <= 0) return 0;
    const double unit = av_q2d(timeBase_);
    const auto head = first_->pkt->pts;
    if (head == AV_NOPTS_VALUE || head * unit >= clock + lead - 0.25) return 0;

    Node* target = nullptr;
    for (auto* node = first_; node && node->pkt->data; node = node->next) {
        const auto* pkt = node->pkt;
        if (pkt->pts == AV_NOPTS_VALUE) break;
        // 含 B 帧时 PTS 不是单调的，只在关键帧处判断是否越过时钟。
        if (!(pkt->flags & AV_PKT_FLAG_KEY)) continue;
        if (pkt->pts * unit > clock + lead) break;
        if (pkt->pts > head) target = node;
    }
    if (!target) return 0;
    const int before = nbPackets_;
    while (first_ != target) popLocked(nullptr);
    return before - nbPackets_;
}

int PacketQueue::get(AVPacket* pkt, bool block, int* serial) {
    std::unique_lock<std::mutex> lock(mutex_);

    for (;;) {
        if (abort_.load()) {
            return 0;
        }

        if (first_) {
            if (serial) *serial = first_->serial;
            popLocked(pkt);
            return 1;
        }

        if (!block) {
            return -1;
        }
        // 队列空且需阻塞：等待 put / abort / flush 唤醒
        cond_.wait(lock);
    }
}

void PacketQueue::flushLocked() {
    Node* node = first_;
    while (node) {
        Node* next = node->next;
        av_packet_free(&node->pkt);
        delete node;
        node = next;
    }
    first_ = nullptr;
    last_ = nullptr;
    nbPackets_ = 0;
    byteSize_ = 0;
    durationTs_ = 0;
}

void PacketQueue::beginDashPreroll() {
    std::lock_guard<std::mutex> lock(mutex_);
    provisional_.store(serial_);
}

void PacketQueue::commitDashPreroll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provisional_.store(-1);
    }
    cond_.notify_all();
}

void PacketQueue::waitDashCommit(int serial) {
    std::unique_lock<std::mutex> lock(mutex_);
    cond_.wait(lock, [&] { return abort_.load() || !dashPreroll(serial); });
}

void PacketQueue::flush() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        flushLocked();
        // serial 自增：标记 flush 边界，消费者据此 flush 自身解码器/帧队列
        ++serial_;
        provisional_.store(-1);
    }
    // 唤醒可能阻塞的消费者，使其重新检查状态（serial 变化）
    cond_.notify_all();
}

void PacketQueue::abort() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        abort_.store(true);
    }
    cond_.notify_all();
}

void PacketQueue::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        abort_.store(false);
        // serial 自增：重新启用队列等同一次 flush 边界
        ++serial_;
        provisional_.store(-1);
    }
    cond_.notify_all();
}

int PacketQueue::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return nbPackets_;
}

int64_t PacketQueue::byteSize() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return byteSize_;
}

// 只复用时间连续、无重排、且目标仍在队列内的短距离前向窗口。
bool PacketQueue::coversForward(double current, double target, bool reorderedVideo) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (abort_ || !first_ || timeBase_.num <= 0 || timeBase_.den <= 0 ||
        !(target > current && target - current <= 2.0)) return false;
    const auto scale = av_q2d(timeBase_);
    double expected = 0.0;
    int seen = 0;
    for (auto* node = first_; node && seen < 512; node = node->next, ++seen) {
        const auto* p = node->pkt;
        if (node->serial != serial_ || !p || !p->data || p->pts < 0 ||
            (reorderedVideo ? (p->dts < 0 || p->pts < p->dts || p->side_data_elems) : p->pts != p->dts) ||
            p->duration <= 0 || (p->flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD))) return false;
        // 重排视频用连续的解码时间确认覆盖；不能看到一个未来 P 帧就判定目标已缓存。
        const double timestamp = p->dts * scale;
        if (!seen) {
            // 留出在途解码和音频转换余量。
            if (timestamp < current - 0.1 || p->pts * scale > target - 0.15) return false;
        } else if (std::abs(timestamp - expected) > 0.002) return false;
        if (timestamp >= target) return seen >= 3 && timestamp - target < 0.1;
        expected = timestamp + p->duration * scale;
    }
    return false;
}

bool PacketQueue::consumeMatchingGop(const AVPacket& first, AVPacket* const* packets,
                                     int count, int serial) {
    auto same = [](const AVPacket& a, const AVPacket* b) {
        return b && a.data && b->data && !a.side_data_elems && !b->side_data_elems &&
            a.pts == b->pts && a.dts == b->dts && a.flags == b->flags && a.pos == b->pos &&
            a.stream_index == b->stream_index && a.duration == b->duration &&
            a.size > 0 && a.size == b->size && std::memcmp(a.data, b->data, a.size) == 0;
    };
    if (!packets || count < 3 || count > 513 || !same(first, packets[0]) ||
        !packets[count-1] || !(packets[count-1]->flags & AV_PKT_FLAG_KEY)) return false;
    std::unique_lock<std::mutex> lock(mutex_);
    // 给内存解复用一个短窗口，不等待网络补齐。只有完整匹配才允许跳过参考链。
    cond_.wait_for(lock, std::chrono::milliseconds(12), [&] {
        return abort_.load() || serial_ != serial || nbPackets_ >= count - 1;
    });
    if (abort_.load() || serial_ != serial || nbPackets_ < count - 1) return false;
    auto* node = first_;
    for (int i = 1; i < count; ++i, node = node->next)
        if (!node || !same(*node->pkt, packets[i])) return false;
    for (int i = 1; i < count - 1; ++i) popLocked(nullptr);
    return true; // 保留下一个关键帧给已刷新解码器。
}

double PacketQueue::duration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (timeBase_.num == 0) {
        return 0.0;
    }
    return static_cast<double>(durationTs_) * av_q2d(timeBase_);
}

int PacketQueue::serial() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return serial_;
}

} // namespace FluxPlayer
