#pragma once

#include "BrowserMediaCatalog.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <memory>
#include <optional>
#include <thread>

namespace FluxPlayer {

// Owned by a single capture window. Only the UI thread accesses the catalog.
class BrowserPreviewService {
public:
    ~BrowserPreviewService();
    bool tick(BrowserMediaCatalog& catalog);
    void cancel();
    void retry(BrowserMediaCatalog& catalog, int slot);

private:
    struct Task {
        uint64_t serial;
        std::string url, headers;
        bool hls;
    };
    void run();
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Task> task_;
    std::vector<uint8_t> pixels_;
    int width_ = 0, height_ = 0;
    double duration_ = 0;
    bool stopping_ = false, ready_ = false;
    std::atomic<uint64_t> active_{0};
    std::thread worker_;
    uint64_t sequence_ = 0, first_ = 0, retry_ = 0;
    unsigned automatic_ = 0;
    std::chrono::steady_clock::time_point start_{};
};
} // namespace FluxPlayer
