#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#ifdef FLUX_SEEK_PROBE
#include <cstdio>
#endif
extern "C" {
#include <libavformat/avio.h>
}

namespace FluxPlayer {

// 仅同一媒体会话的旧播放让路；失败时原请求可继续，不将调度暂停当作 EOF。
class DashRangePriority {
public:
    class Seek {
    public:
        explicit Seek(DashRangePriority* gate) : gate_(gate) { if (gate_) ++gate_->pending_; }
        Seek(const Seek&) = delete;
        ~Seek() { release(); }
        void release() {
            if (gate_) { --gate_->pending_; gate_ = nullptr; }
        }
    private:
        DashRangePriority* gate_;
    };
    bool wait(AVIOInterruptCB cancel) const {
        while (pending_.load()) {
            if (cancel.callback && cancel.callback(cancel.opaque)) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }
    bool pending() const { return pending_.load() != 0; }
private:
    std::atomic<unsigned> pending_{0};
};

// 单读者、单在途窗口。curl 只追加未发布的字节，读者仅复制已发布的完整前缀。
class DashRangeStream {
public:
    using Publish = std::function<void(size_t)>;
    using Fetch = std::function<bool(int64_t, int64_t, uint8_t*, int, AVIOInterruptCB, const Publish&)>;

    using Commit = std::function<void(int64_t, const uint8_t*, int)>;
    explicit DashRangeStream(Fetch fetch, Commit commit = {})
        : fetch_(std::move(fetch)), commit_(std::move(commit)) {}
    ~DashRangeStream() { stop(); }
    int64_t end() const { return end_; }

    int read(int64_t start, int64_t size, uint8_t* dst, int length, int block, AVIOInterruptCB cancel) {
        if (length <= 0 || block <= 0 || start < 0 || size < length || start > size - length ||
            start % block || (length % block && start != size - length)) return 0;
        if (start < begin_ || start >= end_) {
            stop();
            if (cancel.callback && cancel.callback(cancel.opaque)) return 0;
            if (capacity_ < length) {
                auto* p = new (std::nothrow) uint8_t[length];
                if (!p) return 0;
                buffer_.reset(p);
                capacity_ = length;
            }
            begin_ = start;
            end_ = start + length;
            available_ = 0;
            done_ = ok_ = false;
            stop_.store(false);
            try {
                worker_ = std::thread([this, start, size, length, block] {
                    bool success = false;
                    int published = 0;
                    auto expose = [&](int complete) {
                        if (complete <= published) return;
                        while (published < complete) {
                            const int n = std::min(block, complete - published);
                            if (commit_) commit_(start + published, buffer_.get() + published, n);
                            published += n;
                        }
                        std::lock_guard<std::mutex> lock(mutex_);
                        available_ = published;
                        changed_.notify_one();
                    };
                    try {
                        success = fetch_(start, size, buffer_.get(), length, {interrupt, this}, [&](size_t bytes) {
                            // 最后一块（含 EOF 短块）必须等 curl 确认传输完整。
                            const int complete = int(std::min(bytes, size_t(length - 1))) / block * block;
                            expose(complete);
                        });
                        if (success) expose(length);
                    } catch (...) { /* 退回同步协议栈 */ }
                    std::lock_guard<std::mutex> lock(mutex_);
                    done_ = true;
                    ok_ = success;
                    if (success) available_ = length;
                    changed_.notify_one();
                });
            } catch (const std::system_error&) { end_ = 0; return 0; }
        }
        const int offset = int(start - begin_);
        std::unique_lock<std::mutex> lock(mutex_);
        while (!done_ && available_ <= offset) {
            if (cancel.callback && cancel.callback(cancel.opaque)) { stop_.store(true); return 0; }
            changed_.wait_for(lock, std::chrono::milliseconds(10));
        }
        if ((done_ && !ok_) || available_ <= offset) {
            // Discard the failed window so the next block can start a new stream.
            end_ = 0;
            return 0;
        }
        const int bytes = std::min(length, available_ - offset);
        std::memcpy(dst, buffer_.get() + offset, bytes);
#ifdef FLUX_SEEK_PROBE
        if (!offset) std::printf("DASH_STREAM window=%lld delivered=%d early=%d\n",
                                 (long long)(end_ - begin_), bytes, bytes < end_ - begin_);
#endif
        return bytes;
    }

private:
    static int interrupt(void* p) { return static_cast<DashRangeStream*>(p)->stop_.load(); }
    void stop() {
        stop_.store(true);
        if (worker_.joinable()) worker_.join();
        end_ = 0;
    }
    Fetch fetch_;
    Commit commit_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::unique_ptr<uint8_t[]> buffer_;
    int64_t begin_ = 0, end_ = 0;
    int capacity_ = 0, available_ = 0;
    bool done_ = false, ok_ = false;
};
} // namespace FluxPlayer
