#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
}

namespace FluxPlayer {

// 单一协议所有者。优先级按任务而非线程设置：主读 > 预览 > 连续预取。
// 每类读最多挂一个同步请求；调用者在 worker 归还请求前不释放目标缓冲。
class Mp4Prefetch {
public:
    ~Mp4Prefetch() { stop(); }
    struct Request {
        int64_t start;
        int delta;
        uint8_t* dst;
        int count;
        bool main;
        int result = AVERROR_EXIT;
        bool cancelled = false;
        bool done = false;
    };

    template<class Fetch, class Fill>
    void start(Fetch fetch, Fill fill) {
        worker_ = std::thread([this, fetch, fill] {
            std::unique_lock<std::mutex> lock(mutex_);
            while (true) {
                cv_.wait(lock, [this] { return stopping_ || main_ || preview_ || idle_; });
                if (stopping_) break;
                auto* job = main_ ? main_ : preview_;
                const bool background = !main_;
                abort_.store(false);
                deadline_.store(background ? nowMs() + (job ? 5000 : 500) : 0);
                const bool skip = job && job->cancelled;
                const auto ahead = ahead_;
                lock.unlock();
                const int result = skip ? AVERROR_EXIT : job ? fetch(*job) : int(fill(ahead));
                lock.lock();
                deadline_.store(0);
                if (!job) {
                    if (ahead == ahead_ && (!result || ahead >= 0)) idle_ = false;
                } else if (!job->main && result < 0 && main_ && !job->cancelled) {
                    // 被主读抢占的预览仍可重试，不重开另一条 HTTP 输入。
                    continue;
                } else {
                    job->result = job->cancelled ? AVERROR_EXIT : result;
                    job->done = true;
                    (job->main ? main_ : preview_) = nullptr;
                    cv_.notify_all();
                }
            }
            if (main_) main_->done = true;
            if (preview_) preview_->done = true;
            main_ = preview_ = nullptr;
            cv_.notify_all();
        });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            abort_.store(true);
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void resume(int64_t ahead = -1) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopping_ && !main_ && (!idle_ || (ahead < 0 && ahead_ >= 0))) {
            ahead_ = ahead;
            idle_ = true;
            cv_.notify_all();
        }
    }

    int submit(Request& job, AVIOInterruptCB cancel) {
        auto cancelled = [&] { return cancel.callback && cancel.callback(cancel.opaque); };
        std::unique_lock<std::mutex> lock(mutex_);
        auto& slot = job.main ? main_ : preview_;
        while (slot && !stopping_ && !cancelled()) cv_.wait_for(lock, std::chrono::milliseconds(10));
        if (stopping_ || cancelled()) return AVERROR_EXIT;
        const bool sameBlock = preview_ ? preview_->start == job.start : idle_ && ahead_ == job.start;
        slot = &job;
        if (job.main) idle_ = false;
        // 允许已经开始的 TLS 记录在短窗口内完成，避免每次相邻主读都强制重连。
        if (const auto deadline = deadline_.load(); deadline && !abort_.load()) {
            const auto limit = nowMs() + (sameBlock ? 250 : 60);
            if (deadline > limit) deadline_.store(limit);
        }
        cv_.notify_all();
        while (!job.done) {
            if (!cancel.callback) cv_.wait(lock);
            else {
                cv_.wait_for(lock, std::chrono::milliseconds(10));
                if (!job.done && cancelled()) {
                    job.cancelled = true;
                    if (deadline_.load()) abort_.store(true);
                }
            }
        }
        return job.result;
    }

    // 仅底层协议回调使用。后台任务绝不借用主读临时的 generation 指针。
    int backgroundInterrupt() const {
        const auto deadline = deadline_.load();
        if (!deadline) return -1;
        return abort_.load() || nowMs() >= deadline;
    }

private:
    static int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    Request* main_ = nullptr;
    Request* preview_ = nullptr;
    bool idle_ = false, stopping_ = false;
    int64_t ahead_ = -1;
    std::atomic<bool> abort_{false};
    std::atomic<int64_t> deadline_{0};
};

} // namespace FluxPlayer
