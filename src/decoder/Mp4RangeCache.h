#pragma once

#include "Mp4Prefetch.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <system_error>
#include <vector>
#include <cmath>
#include <new>
extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}
#ifdef FLUX_SEEK_PROBE
#include "FluxPlayer/core/TimeUtils.h"
#endif

namespace FluxPlayer {

// 读者只在复制已提交块时持锁，网络 I/O 和 AVIO 游标始终归各自的读取器所有。
class Mp4CacheData {
    friend class Mp4RangeCache;
    static constexpr int kBlock = 32 * 1024;
    struct Slot {
        int64_t offset = -1;
        mutable uint64_t used = 0;
        std::unique_ptr<uint8_t[]> data;
    };
    std::array<Slot, 1024> slots;
    mutable std::mutex mutex;
    mutable uint64_t clock = 0;
    int64_t size = 0;
    int64_t resident = 0;
    std::shared_ptr<Mp4Prefetch> pump;
    struct Sample { int64_t start, end; double from, to; bool key; };
    std::vector<Sample> samples;
    mutable std::vector<std::pair<double,double>> ranges;
    mutable bool dirty = false;

    bool copy(int64_t start, int delta, uint8_t* dst, int n, bool touch) const {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& slot : slots) if (slot.offset == start) {
            if (touch) slot.used = ++clock + 1; // 预览/预取的冷块为 1，主播放的热块从 2 开始。
            std::memcpy(dst, slot.data.get() + delta, n);
            return true;
        }
        return false;
    }

public:
    bool complete() const {
        std::lock_guard<std::mutex> lock(mutex);
        return size > 0 && resident == size;
    }

    // 从连续驻留的字节区间内寻找完整样本；不按平均码率猜测 VBR 的时间位置。
    std::vector<std::pair<double,double>> timeRanges() const {
        std::lock_guard<std::mutex> lock(mutex);
        if (!dirty || samples.empty()) return ranges;
        ranges.clear();
        std::array<int64_t, 1024> offsets;
        size_t count = 0;
        for (const auto& slot : slots) if (slot.offset >= 0) offsets[count++] = slot.offset;
        std::sort(offsets.begin(), offsets.begin() + count);
        for (size_t i = 0; i < count;) {
            const auto start = offsets[i++];
            while (i < count && offsets[i] - offsets[i-1] == kBlock) ++i;
            const auto end = offsets[i-1] + std::min<int64_t>(kBlock, size - offsets[i-1]);
            auto first = std::lower_bound(samples.begin(), samples.end(), start,
                [](const Sample& s, int64_t pos) { return s.start < pos; });
            auto last = std::upper_bound(first, samples.end(), end,
                [](int64_t pos, const Sample& s) { return pos < s.end; });
            while (first != last && !first->key) ++first;
            if (first != last) ranges.emplace_back(first->from, (last-1)->to);
        }
        dirty = false;
        return ranges;
    }
};

// 每个上层 AVIO 拥有自己的游标；启动后仅 pump 访问主输入的底层 AVIO。
class Mp4RangeCache {
public:
    // 借用底层 AVIO；连接与中断回调的生命周期由 Demuxer 管理。
    explicit Mp4RangeCache(AVIOContext* source)
        : writable_(std::make_shared<Mp4CacheData>()), data_(writable_), source_(source) {}
    explicit Mp4RangeCache(std::shared_ptr<const Mp4CacheData> data, AVIOInterruptCB cancel = {})
        : data_(std::move(data)), source_(nullptr), size_(data_->size), cancel_(cancel) {}
    Mp4RangeCache(const Mp4RangeCache&) = delete;
    Mp4RangeCache& operator=(const Mp4RangeCache&) = delete;
    ~Mp4RangeCache() {
        stopWorker();
        if (io_) {
            av_freep(&io_->buffer);
            avio_context_free(&io_);
        }
    }

    AVIOContext* open() {
        if (io_) return io_;
        if (source_) {
            if (!(source_->seekable & AVIO_SEEKABLE_NORMAL)) return source_;
            writable_->size = size_ = avio_size(source_);
        }
        if (size_ <= 0) return source_;
        auto* buffer = static_cast<uint8_t*>(av_malloc(kBlock));
        if (!buffer) return source_;
        io_ = avio_alloc_context(buffer, kBlock, 0, this, read, nullptr, seek);
        if (!io_) { av_free(buffer); return source_; }
        return io_;
    }

    bool complete() const { return data_->complete(); }
    std::shared_ptr<const Mp4CacheData> snapshot() const { return complete() ? data_ : nullptr; }
    std::shared_ptr<const Mp4CacheData> sharedData() const { return io_ ? data_ : nullptr; }
    bool missed() const { return missed_; }

    // 仅在发布给其他线程之前，由解复用器按文件顺序建立索引。
    bool addSample(int64_t offset, int length, double from, double to, bool key) {
        auto& samples = writable_->samples;
        if (offset < 0 || length <= 0 || offset > size_ - length || !std::isfinite(from) ||
            !std::isfinite(to) || to <= from || (!samples.empty() &&
            (offset < samples.back().end || from < samples.back().to))) return false;
        samples.push_back({offset, offset + length, from, to, key});
        writable_->dirty = true;
        return true;
    }

    // 建索引后、发布 sharedData 前交接；创建线程失败时保留原同步主读。
    void startWorker() {
        if (!io_ || !writable_ || data_->pump || complete()) return;
        try {
            auto pump = std::make_shared<Mp4Prefetch>();
            pump->start([this](Mp4Prefetch::Request& job) { return fetch(job); },
                        [this](int64_t ahead) {
                            if (ahead < 0) return fillNextBlock();
                            // 播放中的预读不回跳 HTTP 游标，也不争用主动缺块请求。
                            if (source_->error < 0 || avio_tell(source_) != ahead) return false;
                            uint8_t dummy;
                            return fetch({ahead, 0, &dummy, 1, false}) > 0;
                        });
            writable_->pump = std::move(pump);
        } catch (const std::system_error&) {
        } catch (const std::bad_alloc&) {
        }
    }
    void stopWorker() {
        if (writable_ && data_->pump) data_->pump->stop();
    }
    int backgroundInterrupt() const {
        return data_->pump ? data_->pump->backgroundInterrupt() : -1;
    }
    void prefetch(bool sequential = false) {
        if (!data_->pump || size_ > int64_t(kBlock) * 1024) return;
        if (sequential && (pos_ >= size_ || pos_ % kBlock || pos_ == requestedAhead_)) return;
        requestedAhead_ = pos_;
        data_->pump->resume(sequential ? pos_ : -1);
    }

    // 仅供未交接底层 AVIO 的同步读取器使用。
    bool fillNext() {
        return !data_->pump && fillNextBlock();
    }

#ifdef FLUX_SEEK_PROBE
    std::atomic<int64_t> hits{0}, fetched{0}, ioNs{0};
#endif

private:
    bool fillNextBlock() {
        if (!writable_ || !io_ || size_ > int64_t(kBlock) * 1024 || fillPos_ >= size_ || complete()) return false;
        uint8_t dummy;
        while (fillPos_ < size_ && data_->copy(fillPos_, 0, &dummy, 1, false)) fillPos_ += kBlock;
        if (fillPos_ >= size_) return false;
        Mp4Prefetch::Request job{fillPos_, 0, &dummy, 1, false};
        const int got = fetch(job);
        if (got > 0) fillPos_ += kBlock;
        else if (backgroundInterrupt() != 1) fillPos_ = size_;
        return got > 0;
    }

    static constexpr int kBlock = Mp4CacheData::kBlock;
    std::shared_ptr<Mp4CacheData> writable_;
    std::shared_ptr<const Mp4CacheData> data_;
    AVIOContext* source_;
    AVIOContext* io_ = nullptr;
    int64_t size_ = 0, pos_ = 0;
    AVIOInterruptCB cancel_{};
    int64_t fillPos_ = 0;
    int64_t requestedAhead_ = -1;
    bool missed_ = false;
    std::unique_ptr<uint8_t[]> staging_;

    static int64_t seek(void* opaque, int64_t offset, int whence) {
        auto& cache = *static_cast<Mp4RangeCache*>(opaque);
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE) return cache.size_;
        const int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? cache.pos_ :
                             whence == SEEK_END ? cache.size_ : -1;
        if (base < 0 || offset < -base || offset > cache.size_ - base) return AVERROR(EINVAL);
        return cache.pos_ = base + offset;
    }

    static int read(void* opaque, uint8_t* dst, int count) {
        auto& cache = *static_cast<Mp4RangeCache*>(opaque);
        if (cache.cancel_.callback && cache.cancel_.callback(cache.cancel_.opaque)) return AVERROR_EXIT;
        if (cache.pos_ >= cache.size_) return AVERROR_EOF;
        const auto index = cache.pos_ / kBlock;
        const auto start = index * kBlock;
        const int length = static_cast<int>(std::min<int64_t>(kBlock, cache.size_ - start));
        const int delta = static_cast<int>(cache.pos_ - start);
        const int n = std::min(count, length - delta);
        if (!cache.data_->copy(start, delta, dst, n, cache.source_ != nullptr)) {
            Mp4Prefetch::Request job{start, delta, dst, n, cache.source_ != nullptr};
            const auto& pump = cache.data_->pump;
            const int result = pump ? pump->submit(job, cache.cancel_) :
                cache.writable_ ? cache.fetch(job) : AVERROR(EIO);
            if (result < 0) {
                if (!cache.writable_) cache.missed_ = true;
                return result;
            }
        }
#ifdef FLUX_SEEK_PROBE
        else cache.hits += n;
#endif
        cache.pos_ += n;
        return n;
    }

    int fetch(const Mp4Prefetch::Request& job) {
        const auto start = job.start;
        const int length = static_cast<int>(std::min<int64_t>(kBlock, size_ - start));
        // 排队期间前一请求可能已经提交了同一块。
        if (data_->copy(start, job.delta, job.dst, job.count, job.main)) return job.count;
        if (!staging_) staging_.reset(new (std::nothrow) uint8_t[kBlock]);
        if (!staging_) return AVERROR(ENOMEM);
#ifdef FLUX_SEEK_PROBE
        const auto before = steadyNowNs();
#endif
        auto* src = source_;
        // TLS 可能将中断映射为 EIO；失败后强制 Range 重定位，不续读残缺记录。
        const bool recover = src->error < 0;
        if (recover || avio_tell(src) != start) {
            const int direct = src->direct;
            if (recover) src->direct = 1;
            const auto at = avio_seek(src, start, SEEK_SET);
            src->direct = direct;
            if (at != start) {
                src->error = at < 0 ? static_cast<int>(at) : AVERROR(EIO);
                return src->error;
            }
            if (recover) { src->error = 0; src->eof_reached = 0; }
        }
        const int got = avio_read(src, staging_.get(), length);
        if (got != length) {
            if (src->error >= 0) src->error = got < 0 ? got : AVERROR(EIO);
            return src->error;
        }
        std::memcpy(job.dst, staging_.get() + job.delta, job.count);
        auto& data = *writable_;
        std::lock_guard<std::mutex> lock(data.mutex);
        auto& slot = *std::min_element(data.slots.begin(), data.slots.end(),
            [](const auto& a, const auto& b) { return a.used < b.used; });
        if (slot.offset >= 0) data.resident -= std::min<int64_t>(kBlock, size_ - slot.offset);
        slot.data.swap(staging_);
        slot.offset = start;
        slot.used = job.main ? ++data.clock + 1 : 1;
        data.resident += length;
        data.dirty = true;
#ifdef FLUX_SEEK_PROBE
        ioNs += steadyNowNs() - before;
        fetched += got;
#endif
        return job.count;
    }
};

} // namespace FluxPlayer
