#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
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

// 块全部驻留后不再发生替换；此时才允许同一次播放的预览器借用只读快照。
class Mp4CacheData {
    friend class Mp4RangeCache;
    struct Slot {
        int64_t offset = -1;
        std::unique_ptr<uint8_t[]> data;
    };
    std::array<Slot, 1024> slots;
    int64_t size = 0;
};

// 每个 AVIO 拥有自己的游标；仅主输入可回源。
class Mp4RangeCache {
public:
    // 借用底层 AVIO；连接与中断回调的生命周期由 Demuxer 管理。
    explicit Mp4RangeCache(AVIOContext* source)
        : writable_(std::make_shared<Mp4CacheData>()), data_(writable_), source_(source) {}
    explicit Mp4RangeCache(std::shared_ptr<const Mp4CacheData> data)
        : data_(std::move(data)), source_(nullptr), size_(data_->size) {}
    Mp4RangeCache(const Mp4RangeCache&) = delete;
    Mp4RangeCache& operator=(const Mp4RangeCache&) = delete;
    ~Mp4RangeCache() {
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

    bool complete() const { return size_ > 0 && residentBytes_ == size_; }
    std::shared_ptr<const Mp4CacheData> snapshot() const { return complete() ? data_ : nullptr; }

#ifdef FLUX_SEEK_PROBE
    int64_t hits = 0, fetched = 0, ioNs = 0;
#endif

private:
    // 按需分配，最多 32 MiB；块号冲突时替换，命中不移动底层 HTTP 游标。
    static constexpr int kBlock = 32 * 1024;
    std::shared_ptr<Mp4CacheData> writable_;
    std::shared_ptr<const Mp4CacheData> data_;
    AVIOContext* source_;
    AVIOContext* io_ = nullptr;
    int64_t size_ = 0, pos_ = 0;
    int64_t residentBytes_ = 0;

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
        if (cache.pos_ >= cache.size_) return AVERROR_EOF;
        const auto index = cache.pos_ / kBlock;
        const auto start = index * kBlock;
        const int length = static_cast<int>(std::min<int64_t>(kBlock, cache.size_ - start));
        const int delta = static_cast<int>(cache.pos_ - start);
        const int n = std::min(count, length - delta);
        const auto id = index % cache.data_->slots.size();
        const auto& block = cache.data_->slots[id];
        if (block.offset != start) {
            if (!cache.writable_) return AVERROR(EIO);
            auto& slot = cache.writable_->slots[id];
            if (!slot.data) slot.data.reset(new (std::nothrow) uint8_t[kBlock]);
            if (!slot.data) return AVERROR(ENOMEM);
            if (slot.offset >= 0)
                cache.residentBytes_ -= std::min<int64_t>(kBlock, cache.size_ - slot.offset);
            slot.offset = -1;
#ifdef FLUX_SEEK_PROBE
            const auto before = steadyNowNs();
#endif
            auto* src = cache.source_;
            // 中断可能由 TLS 映射为 EIO。下次缺块时强制底层 Range 重定位，
            // 不从被中断的协议记录中间继续读，也不让旧错误污染新请求。
            const bool recover = src->error < 0;
            if (recover || avio_tell(src) != start) {
                const int direct = src->direct;
                if (recover) src->direct = 1;
                const auto at = avio_seek(src, start, SEEK_SET);
                src->direct = direct;
                if (at != start) return at < 0 ? static_cast<int>(at) : AVERROR(EIO);
                if (recover) { src->error = 0; src->eof_reached = 0; }
            }
            const int got = avio_read(src, slot.data.get(), length);
            // 中断/短读不得把残缺块暴露给后续 Seek。
            if (got < 0) return got;
            if (got != length) return src->error < 0 ? src->error : AVERROR(EIO);
            slot.offset = start;
            cache.residentBytes_ += length;
#ifdef FLUX_SEEK_PROBE
            cache.ioNs += steadyNowNs() - before;
            cache.fetched += got;
#endif
        }
#ifdef FLUX_SEEK_PROBE
        else cache.hits += n;
#endif
        std::memcpy(dst, block.data.get() + delta, n);
        cache.pos_ += n;
        return n;
    }
};

} // namespace FluxPlayer
