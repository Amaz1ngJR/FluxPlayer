#pragma once

#include "FluxPlayer/decoder/Frame.h"
#include <functional>

struct AVFilterGraph;
struct AVFilterContext;

namespace FluxPlayer {

// 解码线程独占。每次 seek 丢弃滤镜历史，切速和自然 EOF 则先输出尾音。
class AudioTempo {
public:
    using Sink = std::function<bool(Frame&)>;
    AudioTempo() = default;
    ~AudioTempo();
    AudioTempo(const AudioTempo&) = delete;
    AudioTempo& operator=(const AudioTempo&) = delete;
    void reset();
    bool push(Frame& pcm, double rate, const Sink& sink);
    bool finish(const Sink& sink);

private:
    bool open(const AVFrame& pcm, double rate);
    bool pull(const Sink& sink);
    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* source_ = nullptr;
    AVFilterContext* sink_ = nullptr;
    double rate_ = 1.0;
    double nextPTS_ = 0.0;
    double inputEnd_ = 0.0;
    int64_t samples_ = 0;
    Frame output_;
};
} // namespace FluxPlayer
