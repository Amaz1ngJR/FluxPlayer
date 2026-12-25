#pragma once

#include "FluxPlayer/subtitle/Danmaku.h"
#include <future>

namespace FluxPlayer {

class DanmakuOverlay {
public:
    explicit DanmakuOverlay(Danmaku::Source source) : source_(std::move(source)) {}
    ~DanmakuOverlay() { cancel_.store(true); }

    void toggle();
    void render(double seconds, bool showNotice = true);
    const char* label() const;
    bool enabled() const { return enabled_; }

private:
    Danmaku::Source source_;
    bool enabled_ = false;
    bool failed_ = false;
    double noticeUntil_ = 0;
    std::optional<Danmaku::Comments> comments_;
    Danmaku::Layout layout_;
    Danmaku::Settings layoutSettings_;
    float width_ = 0, height_ = 0;
    // The future joins before cancel_ is destroyed, including during media changes.
    std::atomic_bool cancel_{false};
    std::future<std::optional<Danmaku::Comments>> pending_;
};

} // namespace FluxPlayer
