// FrameQueue：提交代际、消费凭证、keep-last 与音频相位。
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/audio/AudioTempo.h"
#include "FluxPlayer/decoder/Frame.h"
#include "TestHarness.h"

#include <cmath>
#include <vector>

using FluxPlayer::Frame;
using FluxPlayer::FrameQueue;

namespace {

// 真实队列要求帧持有已分配缓冲：提交后生产者的 AVFrame 被换空。
Frame makeVideoFrame(double pts) {
    Frame f;
    f.allocate(16, 16, AV_PIX_FMT_YUV420P);
    f.setPTS(pts);
    return f;
}

Frame makeAudioFrame(double pts, int sampleRate, int channels, int nbSamples) {
    Frame f;
    f.allocate(sampleRate, channels, nbSamples);
    f.setPTS(pts);
    return f;
}

/// renderAudio 的 pts/end 是逐输出样本的跨度数组，长度必须 ≥ 请求帧数。
struct AudioSink {
    explicit AudioSink(size_t frames, int channels)
        : pcm(frames * static_cast<size_t>(channels) * sizeof(int16_t), 0),
          pts(frames, 0.0), end(frames, 0.0) {}
    std::vector<uint8_t> pcm;
    std::vector<double> pts;
    std::vector<double> end;

    size_t render(FrameQueue& q, size_t frames, int channels, int sampleRate, double rate) {
        return q.renderAudio(pcm.data(), frames, channels, sampleRate, rate, pts.data(), end.data());
    }
};

}  // namespace

TEST(FrameQueue_SubmitThenConsume) {
    FrameQueue q(4, /*keepLast=*/false);
    // 队列初始期望 serial 为 0；flush(serial) 才是切换期望值的方式。
    const auto tag = q.outputTag(0);
    auto f = makeVideoFrame(1.5);
    CHECK(q.trySubmit(f, tag) == FrameQueue::SubmitResult::Committed);
    CHECK(q.numReadable() == 1);

    Frame out;
    FrameQueue::ReadToken token;
    CHECK(q.peekRef(out, token));
    CHECK_NEAR(out.getPTS(), 1.5, 1e-9);
    CHECK(q.consume(token));
    CHECK(q.numReadable() == 0);
}

TEST(FrameQueue_ForwardSeekPreservesLastAndProducerAcrossWrap) {
    FrameQueue q(4, true);
    const auto tag = q.outputTag(0);
    Frame out;
    FrameQueue::ReadToken token;
    for (int i = 0; i < 6; ++i) {
        auto frame = makeVideoFrame(i * 0.04);
        CHECK(q.trySubmit(frame, tag) == FrameQueue::SubmitResult::Committed);
        if (i < 3) {
            CHECK(q.peekRef(out, token));
            CHECK(q.consume(token));
        }
    }
    CHECK(q.peekRef(out, token));
    double pts = -1;
    CHECK(!q.trySeekForward(0.08, pts));
    CHECK(!q.trySeekForward(0.21, pts));
    CHECK(q.isCurrent(token));
    CHECK(q.trySeekForward(0.19, pts));
    CHECK_NEAR(pts, 0.20, 1e-9);
    CHECK(!q.consume(token));
    CHECK(q.numReadable() == 1);
    CHECK(q.peekLastRef(out));
    CHECK_NEAR(out.getPTS(), 0.08, 1e-9);
    auto next = makeVideoFrame(0.24);
    CHECK(q.trySubmit(next, tag) == FrameQueue::SubmitResult::Committed);
    CHECK(q.peekRef(out, token));
    CHECK_NEAR(out.getPTS(), 0.20, 1e-9);
    CHECK(q.consume(token));
    CHECK(q.peekRef(out, token));
    CHECK_NEAR(out.getPTS(), 0.24, 1e-9);
}

TEST(FrameQueue_ForwardSeekRequiresUnplayedPCMAndTrimsAtSample) {
    FrameQueue video(4, true), audio(3, false);
    for (int i = 0; i < 4; ++i) {
        auto frame = makeVideoFrame(i * 0.04);
        CHECK(video.trySubmit(frame, video.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    }
    Frame out;
    FrameQueue::ReadToken token;
    CHECK(video.peekRef(out, token));
    CHECK(video.consume(token));
    CHECK(video.peekRef(out, token));
    auto first = makeAudioFrame(0.0, 48000, 2, 1920);
    CHECK(audio.trySubmit(first, audio.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    AudioSink sink(480, 2);
    CHECK(sink.render(audio, 480, 2, 48000, 1.0) == 480);
    double pts = -1;
    CHECK(!video.trySeekForward(0.005, pts, &audio, 48000, 2));
    CHECK(!video.trySeekForward(0.075, pts, &audio, 48000, 2));
    CHECK(video.isCurrent(token));
    CHECK(sink.render(audio, 1, 2, 48000, 1.0) == 1);
    CHECK_NEAR(sink.pts[0], 0.01, 1e-9);
    auto second = makeAudioFrame(0.04, 48000, 2, 1920);
    CHECK(audio.trySubmit(second, audio.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    CHECK(video.trySeekForward(0.075, pts, &audio, 48000, 2));
    CHECK_NEAR(pts, 0.08, 1e-9);
    CHECK(sink.render(audio, 1, 2, 48000, 1.0) == 1);
    CHECK_NEAR(sink.pts[0], 0.075, 1e-9);
}

TEST(FrameQueue_StaleSerialIsRejected) {
    FrameQueue q(4, false);
    q.flush(/*serial=*/3);
    auto f = makeVideoFrame(2.0);
    CHECK(q.trySubmit(f, FrameQueue::Tag{2, q.outputTag(2).epoch}) ==
          FrameQueue::SubmitResult::Stale);
    CHECK(q.numReadable() == 0);
}

TEST(FrameQueue_ConsumeTokenInvalidAfterFlush) {
    FrameQueue q(4, false);
    auto f = makeVideoFrame(1.0);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);

    Frame out;
    FrameQueue::ReadToken token;
    CHECK(q.peekRef(out, token));
    q.flush();
    // flush 后旧凭证不能消费新一代元素。
    CHECK(!q.consume(token));

    auto g = makeVideoFrame(2.0);
    CHECK(q.trySubmit(g, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    CHECK(!q.consume(token));
    CHECK(q.numReadable() == 1);
}

TEST(FrameQueue_FullAndAbort) {
    FrameQueue q(1, false);
    auto a = makeVideoFrame(0.0);
    CHECK(q.trySubmit(a, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    auto b = makeVideoFrame(1.0);
    CHECK(q.trySubmit(b, q.outputTag(0)) == FrameQueue::SubmitResult::Full);

    q.abort();
    CHECK(q.trySubmit(b, q.outputTag(0)) == FrameQueue::SubmitResult::Aborted);
    Frame out;
    FrameQueue::ReadToken token;
    CHECK(!q.peekRef(out, token));

    q.start();
    // start() 只解除 abort；队列仍满，先消费腾出空位再提交。
    CHECK(q.trySubmit(b, q.outputTag(0)) == FrameQueue::SubmitResult::Full);
    Frame shown;
    FrameQueue::ReadToken token2;
    CHECK(q.peekRef(shown, token2));
    CHECK(q.consume(token2));
    CHECK(q.trySubmit(b, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
}

TEST(FrameQueue_KeepLastKeepsDisplayedFrame) {
    FrameQueue q(4, /*keepLast=*/true);
    auto f = makeVideoFrame(3.0);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    Frame shown;
    FrameQueue::ReadToken token;
    CHECK(q.peekRef(shown, token));
    CHECK(q.consume(token));

    // 消费后视频保留帧仍可再次取出（暂停重绘依赖此行为）。
    Frame last;
    CHECK(q.peekLastRef(last));
    CHECK_NEAR(last.getPTS(), 3.0, 1e-9);
    CHECK(q.size() == 1);
    CHECK(q.numReadable() == 0);

    q.flush();
    Frame none;
    CHECK(!q.peekLastRef(none));
}

TEST(FrameQueue_NoKeepLastDropsOnConsume) {
    FrameQueue q(2, false);
    auto f = makeVideoFrame(4.0);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    Frame shown;
    FrameQueue::ReadToken token;
    CHECK(q.peekRef(shown, token));
    CHECK(q.consume(token));
    Frame last;
    CHECK(!q.peekLastRef(last));
    CHECK(q.size() == 0);
}

TEST(FrameQueue_AudioPhaseAdvancesAcrossCalls) {
    FrameQueue q(4, false);
    // 单声道、8kHz、1.5 秒音频，PTS 从 10s 开始。
    auto f = makeAudioFrame(10.0, 8000, 1, 12000);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);

    AudioSink sink(5000, 1);
    const size_t first = sink.render(q, 5000, 1, 8000, 1.0);
    CHECK(first == 5000);
    CHECK_NEAR(sink.pts[0], 10.0, 1e-6);
    CHECK_NEAR(sink.pts[4999], 10.0 + 4999.0 / 8000.0, 1e-6);

    // 第二次调用消费同一帧的后半段，相位必须延续而不是从 0 重新开始。
    AudioSink next(1000, 1);
    CHECK(next.render(q, 1000, 1, 8000, 1.0) == 1000);
    CHECK(next.pts[0] > sink.pts[4999]);
    CHECK_NEAR(next.pts[0], 10.0 + 5000.0 / 8000.0, 1e-6);

    // 耗尽后不再输出，且不会越过帧尾伪造覆盖。
    AudioSink tail(20000, 1);
    const size_t rest = tail.render(q, 20000, 1, 8000, 1.0);
    // 剩余有效样本为 12000-5000-1000=6000，输出覆盖不得越过帧尾。
    CHECK(rest == 6000);
    CHECK_NEAR(tail.end[rest - 1], 11.5, 1e-6);

    // flush 重置相位，新帧从自身 PTS 起算。
    q.flush();
    auto g = makeAudioFrame(20.0, 8000, 1, 8000);
    CHECK(q.trySubmit(g, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    AudioSink after(1000, 1);
    CHECK(after.render(q, 1000, 1, 8000, 1.0) == 1000);
    CHECK_NEAR(after.pts[0], 20.0, 1e-6);
}

TEST(FrameQueue_TempoBelongsToQueuedPcmAcrossSpeedChange) {
    FrameQueue q(4, false);
    auto fast = makeAudioFrame(10.0, 8000, 1, 40);
    fast.setAudioTempo(4.0);
    auto normal = makeAudioFrame(10.02, 8000, 1, 40);
    CHECK(q.trySubmit(fast, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    CHECK(q.trySubmit(normal, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    AudioSink sink(80, 1);
    CHECK(sink.render(q, 80, 1, 8000, 1.0) == 80);
    CHECK_NEAR(sink.end[39], 10.02, 1e-9);
    CHECK_NEAR(sink.pts[40], 10.02, 1e-9);
    CHECK_NEAR(sink.end[79], 10.025, 1e-9);
}

TEST(AudioTempo_SeekDropsHistoryAndSwitchDrainsOldRate) {
    FluxPlayer::AudioTempo tempo;
    int outputs = 0;
    auto sink = [&](Frame& f) {
        CHECK(f.getPTS() >= 20.0);
        if (f.getPTS() < 21.0) CHECK(f.audioTempo() == 4.0);
        else CHECK(f.audioTempo() == 1.0);
        ++outputs;
        return true;
    };
    auto push = [&](double start, double rate) {
        auto f = makeAudioFrame(start, 48000, 1, 960);
        av_samples_set_silence(f.getAVFrame()->data, 0, 960, 1, AV_SAMPLE_FMT_S16);
        CHECK(tempo.push(f, rate, sink));
    };
    push(0.0, 4.0);
    tempo.reset();
    for (int i = 0; i < 50; ++i) push(20.0 + i * 0.02, 4.0);
    CHECK(outputs > 0);
    const int before = outputs;
    push(21.0, 1.0);
    CHECK(outputs > before + 1);
    CHECK(tempo.finish(sink));
}

TEST(AudioTempo_PreservesPitchAndMediaTime) {
    constexpr int hz = 48000;
    for (double rate : {0.5, 1.0, 1.5, 2.0, 4.0, 8.0, 16.0}) {
        FluxPlayer::AudioTempo tempo;
        int count = 0, crossings = 0, last = 0;
        auto sink = [&](Frame& f) {
            CHECK_NEAR(f.getPTS(), count * rate / hz, 1e-6);
            CHECK_NEAR(f.audioTempo(), rate, 1e-9);
            const auto* av = f.getAVFrame();
            const auto* samples = reinterpret_cast<const int16_t*>(av->data[0]);
            for (int i = 0; i < av->nb_samples; ++i) {
                if (last <= 0 && samples[i] > 0) ++crossings;
                last = samples[i];
            }
            count += av->nb_samples;
            return true;
        };
        for (int start = 0; start < 4 * hz; start += 960) {
            auto f = makeAudioFrame(double(start) / hz, hz, 1, 960);
            auto* samples = reinterpret_cast<int16_t*>(f.getAVFrame()->data[0]);
            for (int i = 0; i < 960; ++i)
                samples[i] = static_cast<int16_t>(12000 * std::sin(6.283185307 * 440 * (start + i) / hz));
            CHECK(tempo.push(f, rate, sink));
        }
        CHECK(tempo.finish(sink));
        CHECK_NEAR(double(count) / hz, 4.0 / rate, 0.05);
        CHECK(count > 0);
        if (count) CHECK_NEAR(double(crossings) * hz / count, 440.0, 8.0);
    }
}

TEST(FrameQueue_AudioRejectsMismatchedFormat) {
    FrameQueue q(4, false);
    auto f = makeAudioFrame(0.0, 44100, 2, 1000);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    // 设备以 48kHz 单声道请求：格式不匹配的帧被丢弃，不得产生错误覆盖。
    AudioSink sink(512, 1);
    CHECK(sink.render(q, 512, 1, 48000, 1.0) == 0);
}
