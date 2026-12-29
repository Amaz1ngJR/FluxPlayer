#pragma once

#include "Mp4Prefetch.h"
#include "FluxPlayer/core/PlaybackTraffic.h"
#include "DashRangeStream.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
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
    // DASH 复用原有压缩块，不复制包。每轨最多四个定位区间，每区间至多 128 块。
    struct Window { int64_t key = -1, start = 0, end = 0; };
    std::array<Window, 4> windows{};
#ifdef FLUX_SEEK_PROBE
    // 仅探针记录最近 4096 次块淘汰，不随视频长度增长。
    std::array<int64_t, 4096> evicted{};
    uint64_t evictions = 0;
    uint64_t duplicateBytes = 0, reloadBytes = 0, insertedBytes = 0;
    const char* track = nullptr;
#endif
    bool protectedBlock(int64_t offset) const {
        if (offset == 0) return true; // 初始化段
        for (const auto& w : windows)
            if (offset >= w.start && offset < w.end) return true;
        return false;
    }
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
#ifdef FLUX_SEEK_PROBE
    ~Mp4CacheData() {
        if (track) std::printf("DASH_CACHE track=%s evictions=%llu duplicateBytes=%llu reloadBytes=%llu insertedBytes=%llu\n",
            track, (unsigned long long)evictions, (unsigned long long)duplicateBytes,
            (unsigned long long)reloadBytes, (unsigned long long)insertedBytes);
    }
#endif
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
    // DASH 候选只共享已提交的块。各自使用独立游标，第一次缺块才打开自己的连接。
    Mp4RangeCache(std::shared_ptr<Mp4CacheData> blocks, AVIOInterruptCB cancel,
                  std::function<AVIOContext*(int64_t)> connect)
        : writable_(std::move(blocks)), data_(writable_), source_(nullptr), cancel_(cancel),
          connect_(std::move(connect)) {
        std::lock_guard<std::mutex> lock(data_->mutex);
        size_ = data_->size;
#ifdef FLUX_SEEK_PROBE
        for (const auto& slot : data_->slots)
            if (slot.offset >= 0) initial_.push_back(slot.offset);
        std::sort(initial_.begin(), initial_.end());
        initialEvictions_ = data_->evictions;
#endif
    }
    explicit Mp4RangeCache(std::shared_ptr<const Mp4CacheData> data, AVIOInterruptCB cancel = {})
        : data_(std::move(data)), source_(nullptr), cancel_(cancel) {
        // A DASH writer can still be publishing a Range response.
        std::lock_guard<std::mutex> lock(data_->mutex);
        size_ = data_->size;
    }
    Mp4RangeCache(const Mp4RangeCache&) = delete;
    Mp4RangeCache& operator=(const Mp4RangeCache&) = delete;
    ~Mp4RangeCache() {
        stream_.reset();
        stopWorker();
        if (io_) {
            av_freep(&io_->buffer);
            avio_context_free(&io_);
        }
    }

    // Bind before opening the reader. Existing blocks, including seek replays,
    // are copied without going through store() and do not count as new traffic.
    void setTraffic(std::shared_ptr<PlaybackTraffic> traffic) { traffic_ = std::move(traffic); }

    AVIOContext* open() {
        if (io_) return io_;
        if (connect_ && !size_ && rangeRead_ && !loadRange(0)) {
            rangeRead_ = {};
            if (cancel_.callback && cancel_.callback(cancel_.opaque)) return nullptr;
        }
        if (connect_ && size_ <= 0) {
            source_ = connect_(0);
            if (!source_) return nullptr;
            if (!(source_->seekable & AVIO_SEEKABLE_NORMAL)) return source_;
            size_ = avio_size(source_);
            if (size_ <= 0) return source_;
            std::lock_guard<std::mutex> lock(data_->mutex);
            if (writable_->size && writable_->size != size_) return nullptr;
            writable_->size = size_;
        }
        if (source_ && !connect_) {
            if (!(source_->seekable & AVIO_SEEKABLE_NORMAL)) return source_;
            writable_->size = size_ = avio_size(source_);
        }
        if (size_ <= 0) return source_;
        auto* buffer = static_cast<uint8_t*>(av_malloc(kBlock));
        if (!buffer) return connect_ ? nullptr : source_;
        io_ = avio_alloc_context(buffer, kBlock, 0, this, read, nullptr, seek);
        if (!io_) { av_free(buffer); return connect_ ? nullptr : source_; }
        return io_;
    }

    bool complete() const { return data_->complete(); }
    bool cachedHeader(uint8_t* dst, int length) const {
        return dst && length > 0 && length <= kBlock && length <= size_ &&
               data_->copy(0, 0, dst, length, false);
    }
    std::shared_ptr<const Mp4CacheData> snapshot() const { return complete() ? data_ : nullptr; }
    std::shared_ptr<const Mp4CacheData> sharedData() const { return io_ ? data_ : nullptr; }
    bool missed() const { return missed_; }

    // size == 0 时由首个完整 Range 响应返回总长；后续请求必须匹配。
    using RangeRead = std::function<bool(int64_t, int64_t&, uint8_t*, int)>;
    void setRangeRead(RangeRead read, int blocks, bool preparing = false) {
        if (connect_ && !source_ && blocks > 0 && blocks <= 32) {
            rangeBuffer_.reset();
            rangeRead_ = std::move(read);
            rangeBlocks_ = blocks;
            preparing_ = preparing;
        }
    }
    void finishRangeSeek() { preparing_ = false; }
#ifdef FLUX_SEEK_PROBE
    void reportGop(double target, const char* track, int64_t end) const {
        if (gopStart_ < 0 || end <= gopStart_ || end > size_) return;
        const auto blocks = 1 + (end - 1 - gopStart_) / kBlock;
        const auto covered = std::lower_bound(initial_.begin(), initial_.end(), end) -
                             std::lower_bound(initial_.begin(), initial_.end(), gopStart_);
        std::lock_guard<std::mutex> lock(data_->mutex);
        writable_->track = track;
        std::printf("DASH_GOP target=%.6f track=%s revisit=%d blocks=%lld cached=%lld full=%d "
                    "windowEvicted=%d evictions=%llu duplicateBytes=%lld reloadBytes=%lld fetched=%lld\n",
                    target, track, revisit_, (long long)blocks, (long long)covered, blocks == covered,
                    windowEvicted_, (unsigned long long)(data_->evictions - initialEvictions_),
                    (long long)duplicates_, (long long)reloads_, (long long)fetched.load());
    }
#endif
    void setPrerollRange(int64_t begin, int64_t end) {
        if (begin >= 0 && begin < end && end <= size_) {
            prerollBegin_ = begin / kBlock * kBlock;
            prerollEnd_ = end;
        }
    }
    void setRangeStream(DashRangeStream::Fetch fetch) {
        stream_ = std::make_unique<DashRangeStream>(std::move(fetch),
            [this](int64_t start, const uint8_t* bytes, int n) {
                if (!streamBlock_) streamBlock_.reset(new (std::nothrow) uint8_t[kBlock]);
                if (!streamBlock_) return;
                std::memcpy(streamBlock_.get(), bytes, n);
                store(start, n, true, streamBlock_);
#ifdef FLUX_SEEK_PROBE
                fetched += n;
#endif
            });
    }

    // 只由校验过首包的候选登记。前一块通常包含 moof；超过预算的尾部走普通 LRU。
    void rememberDashGop(int64_t key, int64_t begin, int64_t end) {
        if (!connect_ || !io_ || key < 0 || key >= size_) return;
        const auto block = key / kBlock * kBlock;
        const auto start = begin >= 0 && begin <= key && key - begin < kBlock
            ? begin / kBlock * kBlock : std::max<int64_t>(0, block - kBlock);
        if (end <= key || end > size_) end = size_;
        end = start + std::min<int64_t>(end - start, 128 * kBlock);
        std::lock_guard<std::mutex> lock(writable_->mutex);
        auto& windows = writable_->windows;
        auto last = std::find_if(windows.begin(), windows.end(),
            [key](const auto& w) { return w.key == key; });
#ifdef FLUX_SEEK_PROBE
        gopStart_ = block;
        revisit_ = last != windows.end();
        windowEvicted_ = !revisit_ && windows.back().key >= 0;
#endif
        if (last == windows.end()) --last;
        std::move_backward(windows.begin(), last, last + 1);
        windows.front() = {key, start, end};
    }

    // DASH 首包之后仅沿已打开的 Range 前进。不移动上层 AVIO 游标、不建新连接。
    bool fillDashBlock(int64_t begin, int64_t end) {
        if (!connect_ || !source_ || !io_ || source_->error || begin < 0 || end <= begin || end > size_) return false;
        const auto start = avio_tell(source_);
        if (start < begin || start > end - kBlock || start % kBlock || start < pos_ ||
            start - pos_ >= 512 * 1024) return false;
        uint8_t dummy;
        if (data_->copy(start, 0, &dummy, 1, false)) return false;
        return fetch({start, 0, &dummy, 1, true}) == 1 && avio_tell(source_) > start;
    }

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
        if (!io_ || !writable_ || connect_ || data_->pump || complete()) return;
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
    std::shared_ptr<PlaybackTraffic> traffic_;
    std::shared_ptr<Mp4CacheData> writable_;
    std::shared_ptr<const Mp4CacheData> data_;
    AVIOContext* source_;
    AVIOContext* io_ = nullptr;
    int64_t size_ = 0, pos_ = 0;
    AVIOInterruptCB cancel_{};
    std::function<AVIOContext*(int64_t)> connect_;
    RangeRead rangeRead_;
#ifdef FLUX_SEEK_PROBE
    std::vector<int64_t> initial_;
    uint64_t initialEvictions_ = 0;
    int64_t gopStart_ = -1, duplicates_ = 0, reloads_ = 0;
    bool revisit_ = false, windowEvicted_ = false;
#endif
    std::unique_ptr<uint8_t[]> streamBlock_;
    std::unique_ptr<DashRangeStream> stream_;
    int rangeBlocks_ = 0;
    bool preparing_ = false;
    int64_t rangeEnd_ = -1;
    int64_t prerollBegin_ = 0, prerollEnd_ = 0;
    std::unique_ptr<uint8_t[]> rangeBuffer_;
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
        if (!cache.data_->copy(start, delta, dst, n, cache.writable_ != nullptr)) {
            Mp4Prefetch::Request job{start, delta, dst, n, cache.writable_ != nullptr};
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

    bool loadRange(int64_t start) {
        // 片内预滚需要连续压缩包。流式读取不必为首包先完成一个小请求再等下一次 RTT。
        const bool preroll = stream_ && preparing_ && start >= prerollBegin_ && start < prerollEnd_;
        const int blocks = preroll || (!preparing_ && start == rangeEnd_) ? rangeBlocks_ : std::min(4, rangeBlocks_);
        int requested = size_ ? int(std::min<int64_t>(size_ - start, blocks * kBlock)) : blocks * kBlock;
        if (stream_ && size_ && start >= stream_->end()) {
            // 回跳可能只缺两个已缓存区间之间的少量块，不重复下载后一个区间。
            std::lock_guard<std::mutex> lock(data_->mutex);
            for (const auto& slot : data_->slots)
                if (slot.offset > start && slot.offset - start < requested) requested = int(slot.offset - start);
        }
        if (!rangeBuffer_) rangeBuffer_.reset(new (std::nothrow) uint8_t[rangeBlocks_ * kBlock]);
        auto total = size_;
        if (!rangeBuffer_) return false;
        int bytes = requested;
        if (stream_ && size_) {
            bytes = stream_->read(start, size_, rangeBuffer_.get(), requested, kBlock, cancel_);
            if (bytes) {
                rangeEnd_ = stream_->end();
                return true;
            }
            if (cancel_.callback && cancel_.callback(cancel_.opaque)) return false;
            // Retry only the missing block via the validated pool before switching protocols.
            requested = std::min(requested, kBlock);
            bytes = requested;
        }
        if (!rangeRead_(start, total, rangeBuffer_.get(), requested) || total <= 0 ||
            (size_ && size_ != total)) return false;
        if (!size_) {
            std::lock_guard<std::mutex> lock(data_->mutex);
            if (data_->size && data_->size != total) return false;
            writable_->size = size_ = total;
        }
        bytes = int(std::min<int64_t>(size_ - start, bytes));
        rangeEnd_ = start + bytes;
        for (int i = 0; i < bytes; i += kBlock) {
            if (!staging_) staging_.reset(new (std::nothrow) uint8_t[kBlock]);
            if (!staging_) break;
            const int n = std::min(kBlock, bytes - i);
            std::memcpy(staging_.get(), rangeBuffer_.get() + i, n);
            store(start + i, n, true, staging_);
        }
#ifdef FLUX_SEEK_PROBE
        fetched += bytes;
#endif
        return true;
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
        const bool opening = !source_;
        const bool reposition = source_ && avio_tell(source_) != start;
#endif
        if (rangeRead_) {
            // 跳转先取小窗口，连续读才扩大，避免首包等待整个大 Range 下载。
            if (loadRange(start)) {
                std::memcpy(job.dst, rangeBuffer_.get() + job.delta, job.count);
#ifdef FLUX_SEEK_PROBE
                ioNs += steadyNowNs() - before;
#endif
                return job.count;
            }
            rangeRead_ = {};
            if (cancel_.callback && cancel_.callback(cancel_.opaque)) return AVERROR_EXIT;
        }
        if (!source_ && connect_) {
            source_ = connect_(start);
            if (!source_) return AVERROR(EIO);
            if (!(source_->seekable & AVIO_SEEKABLE_NORMAL) || avio_size(source_) != size_) {
                source_ = nullptr;
                return AVERROR_INVALIDDATA;
            }
        }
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
#ifdef FLUX_SEEK_PROBE
        if (connect_ && (opening || reposition || steadyNowNs() - before > 50'000'000))
            std::printf("DASH_RANGE size=%lld start=%lld open=%d seek=%d got=%d elapsedMs=%.2f\n",
                (long long)size_, (long long)start, opening, reposition, got, (steadyNowNs() - before) / 1e6);
#endif
        if (got != length) {
            if (src->error >= 0) src->error = got < 0 ? got : AVERROR(EIO);
            return src->error;
        }
        std::memcpy(job.dst, staging_.get() + job.delta, job.count);
        store(start, length, job.main, staging_);
#ifdef FLUX_SEEK_PROBE
        ioNs += steadyNowNs() - before;
        fetched += got;
#endif
        return job.count;
    }

    void store(int64_t start, int length, bool main, std::unique_ptr<uint8_t[]>& block) {
        if (traffic_) traffic_->add(length);
        auto& data = *writable_;
        std::lock_guard<std::mutex> lock(data.mutex);
        // 在途旧输入和候选可能同时补齐同一块，不能重复计入 resident。
        if (connect_) {
            for (const auto& existing : data.slots) {
                if (existing.offset != start) continue;
#ifdef FLUX_SEEK_PROBE
                duplicates_ += length;
                data.duplicateBytes += length;
#endif
                return;
            }
#ifdef FLUX_SEEK_PROBE
            const auto limit = data.evicted.begin() + std::min<uint64_t>(data.evictions, data.evicted.size());
            if (std::find(data.evicted.begin(), limit, start) != limit) {
                reloads_ += length;
                data.reloadBytes += length;
            }
            data.insertedBytes += length;
#endif
        }
        auto victim = std::min_element(data.slots.begin(), data.slots.end(),
            [](const auto& a, const auto& b) { return a.used < b.used; });
        if (connect_ && data.protectedBlock(victim->offset)) {
            // 最多保护半个缓存加文件头，因此满缓存总有可淘汰块。
            for (auto it = data.slots.begin(); it != data.slots.end(); ++it) {
                if (!data.protectedBlock(it->offset) &&
                    (data.protectedBlock(victim->offset) || it->used < victim->used)) victim = it;
            }
        }
        auto& slot = *victim;
#ifdef FLUX_SEEK_PROBE
        if (connect_ && slot.offset >= 0) {
            data.evicted[data.evictions % data.evicted.size()] = slot.offset;
            ++data.evictions;
        }
#endif
        if (slot.offset >= 0) data.resident -= std::min<int64_t>(kBlock, size_ - slot.offset);
        slot.data.swap(block);
        slot.offset = start;
        slot.used = main ? ++data.clock + 1 : 1;
        data.resident += length;
        data.dirty = true;
    }
};

} // namespace FluxPlayer
