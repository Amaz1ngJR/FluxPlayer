// FrameQueue：提交代际、消费凭证、keep-last 与音频相位。
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/decoder/Frame.h"
#include "TestHarness.h"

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

TEST(FrameQueue_AudioRejectsMismatchedFormat) {
    FrameQueue q(4, false);
    auto f = makeAudioFrame(0.0, 44100, 2, 1000);
    CHECK(q.trySubmit(f, q.outputTag(0)) == FrameQueue::SubmitResult::Committed);
    // 设备以 48kHz 单声道请求：格式不匹配的帧被丢弃，不得产生错误覆盖。
    AudioSink sink(512, 1);
    CHECK(sink.render(q, 512, 1, 48000, 1.0) == 0);
}
