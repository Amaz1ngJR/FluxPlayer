#include "FluxPlayer/audio/AudioTempo.h"
#include "FluxPlayer/utils/Logger.h"
#include <algorithm>
#include <cmath>
#include <string>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

namespace FluxPlayer {
AudioTempo::~AudioTempo() { reset(); }

void AudioTempo::reset() {
    avfilter_graph_free(&graph_);
    source_ = sink_ = nullptr;
    samples_ = 0;
    output_.unreference();
}

bool AudioTempo::open(const AVFrame& pcm, double rate) {
    graph_ = avfilter_graph_alloc();
    if (!graph_) return false;
    graph_->nb_threads = 1;
    const auto hz = std::to_string(pcm.sample_rate);
    char layout[128] = {};
#if LIBAVUTIL_VERSION_MAJOR >= 57
    if (av_channel_layout_describe(&pcm.ch_layout, layout, sizeof(layout)) < 0) return false;
#else
    av_get_channel_layout_string(layout, sizeof(layout), pcm.channels, pcm.channel_layout);
#endif
    const auto args = "time_base=1/" + hz + ":sample_rate=" + hz + ":sample_fmt=s16:channel_layout=" + layout;
    auto create = [&](AVFilterContext** ctx, const char* filter, const char* name, const char* options) {
        auto* type = avfilter_get_by_name(filter);
        return type && avfilter_graph_create_filter(ctx, type, name, options, nullptr, graph_) >= 0;
    };
    if (!create(&source_, "abuffer", "pcm", args.c_str()) ||
        !create(&sink_, "abuffersink", "output", nullptr)) return false;
    // 单级 atempo 超过 2 倍会跳样；级联保证每级都在 0.5～2 倍内。
    AVFilterContext* prev = source_;
    double remaining = rate;
    for (int i = 0; remaining != 1.0; ++i) {
        const double step = std::min(remaining, 2.0);
        AVFilterContext* filter = nullptr;
        if (!create(&filter, "atempo", ("tempo" + std::to_string(i)).c_str(), std::to_string(step).c_str()) ||
            avfilter_link(prev, 0, filter, 0) < 0) return false;
        prev = filter;
        remaining /= step;
    }
    rate_ = rate;
    return avfilter_link(prev, 0, sink_, 0) >= 0 && avfilter_graph_config(graph_, nullptr) >= 0;
}

bool AudioTempo::pull(const Sink& sink) {
    for (;;) {
        output_.unreference();
        AVFrame* av = output_.getAVFrame();
        // 固定队列槽位的设备采样数，避免高速时每槽只剩几十个采样。
        const int ret = av_buffersink_get_samples(sink_, av, 1024);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) return true;
        if (ret < 0) return false;
        output_.setType(FrameType::AUDIO);
        output_.setPTS(nextPTS_);
        output_.setAudioTempo(rate_);
        nextPTS_ += av->nb_samples * rate_ / av->sample_rate;
        if (!sink(output_)) return false;
    }
}

bool AudioTempo::finish(const Sink& sink) {
    if (!graph_) return true;
    const bool ok = av_buffersrc_add_frame_flags(source_, nullptr, 0) >= 0 && pull(sink);
    reset();
    return ok;
}

bool AudioTempo::push(Frame& pcm, double rate, const Sink& sink) {
    AVFrame* av = pcm.getAVFrame();
    if (!av || av->sample_rate <= 0 || !std::isfinite(rate) || rate < 0.5 || rate > 16.0) return false;
    if (graph_ && (rate != rate_ || std::abs(pcm.getPTS() - inputEnd_) > 0.1)) {
        if (!finish(sink)) return false;
    }
    if (rate == 1.0) return sink(pcm);
    if (!graph_) {
        if (!open(*av, rate)) {
            reset();
            LOG_ERROR("Failed to initialize FFmpeg atempo");
            return false;
        }
        nextPTS_ = pcm.getPTS();
    }
    inputEnd_ = pcm.getPTS() + static_cast<double>(av->nb_samples) / av->sample_rate;
    av->pts = samples_;
    samples_ += av->nb_samples;
    if (av_buffersrc_add_frame_flags(source_, av, 0) < 0 || !pull(sink)) {
        reset();
        return false;
    }
    return true;
}
} // namespace FluxPlayer
