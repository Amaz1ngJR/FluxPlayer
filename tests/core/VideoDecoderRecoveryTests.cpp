// 硬件解码失败策略：保持硬件路径、等关键帧恢复、flush 清理状态。
//
// VideoDecoder 依赖真实 codec 上下文才能走 sendPacket/receiveFrame；这里只验证
// 「状态机」本身：首次失败进入等关键帧、非关键帧被丢弃、关键帧恢复、flush 复位。
#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/SeekPreroll.h"
#include "../../src/core/HardwarePreroll.h"
#include "TestHarness.h"

extern "C" {
#include <libavcodec/packet.h>
}

namespace {

AVPacket* makePacket(bool keyframe) {
    AVPacket* pkt = av_packet_alloc();
    av_new_packet(pkt, 32);
    if (keyframe) pkt->flags |= AV_PKT_FLAG_KEY;
    return pkt;
}

}  // namespace

TEST(SeekPreroll_OnlyPureNonReferenceAvcSamplesAreDisposable) {
    uint8_t data[]{0,0,0,2,1,128, 0,0,0,2,1,0};
    AVPacket p{};
    p.data = data;
    p.size = sizeof(data);
    bool skip = false;
    auto check = [&] { return FluxPlayer::SeekPreroll::avcSample(p, false, nullptr, &skip); };
    CHECK(check() && skip);
    data[4] = 9;
    data[11] = 128;
    CHECK(check() && skip);
    data[4] = 1;
    data[11] = 0;
    data[10] = 0x41;
    CHECK(check() && !skip);
    data[10] = 6;
    CHECK(check() && !skip);
    data[10] = 1;
    --p.size;
    CHECK(!check() && !skip);
}

TEST(SeekPreroll_AvcReorderingRequiresClosedIdrAndStableParameters) {
    using FluxPlayer::SeekPreroll;
    uint8_t cfg[] = {1,100,0,40,255,225,0,4,103,100,0,40,1,0,2,104,233};
    AVCodecParameters codec{};
    codec.codec_id = AV_CODEC_ID_H264;
    codec.codec_tag = MKTAG('a','v','c','1');
    codec.format = AV_PIX_FMT_YUV420P;
    codec.field_order = AV_FIELD_PROGRESSIVE;
    codec.extradata = cfg;
    codec.extradata_size = sizeof(cfg);
    uint8_t data[] = {0,0,0,4,103,100,0,40,0,0,0,2,104,233,0,0,0,2,101,128};
    AVPacket p{};
    p.flags = AV_PKT_FLAG_KEY;
    p.data = data;
    p.size = sizeof(data);
    p.pts = 0;
    p.dts = -80;
    auto eligible = [&] { return SeekPreroll::avcEligible(&codec, {1,1000}, p, 5); };
    CHECK(eligible());
    p.pts = 5023;
    p.duration = 33;
    CHECK(eligible());
    p.pts = 5034;
    CHECK(!eligible());
    p.pts = 0;
    data[7] = 41;
    CHECK(!eligible());
    data[7] = 40;
    data[18] = 65;
    CHECK(!eligible());
    data[18] = 101;
    p.size--;
    CHECK(!eligible());
    p.size++;
    p.dts = 1;
    CHECK(!eligible());
    p.dts = -80;
    codec.field_order = AV_FIELD_TT;
    CHECK(!eligible());
}

TEST(AvcSeekWindow_SkipsOnlyFullyObsoleteGopAndPreservesDecodeOrder) {
    FluxPlayer::AvcSeekWindow window;
    auto feed = [&](int dts, int pts, bool key, bool& start) {
        AVPacket* p = makePacket(key);
        p->dts = dts;
        p->pts = pts;
        p->data[0] = p->data[1] = p->data[2] = 0;
        p->data[3] = 28;
        p->data[4] = key ? 101 : 65;
        p->data[5] = 128;
        bool held = window.hold(p, start, nullptr, {1, 10}, 2.0);
        const auto result = held ? -1 : p->pts;
        av_packet_free(&p);
        return result;
    };
    bool start = true;
    CHECK(feed(0, 0, true, start) == -1);
    start = false;
    CHECK(feed(1, 4, false, start) == -1);
    CHECK(feed(2, 2, false, start) == -1);
    CHECK(feed(19, 20, true, start) == 20 && start);
    AVPacket* out = av_packet_alloc();
    CHECK(!window.pop(out));
    window.reset();
    CHECK(feed(0, 0, true, start) == -1);
    start = false;
    CHECK(feed(1, 7, false, start) == -1);
    CHECK(feed(2, 3, false, start) == -1);
    CHECK(feed(3, 21, false, start) == 0 && start);
    for (int pts : {7, 3, 21}) {
        CHECK(window.pop(out) && out->pts == pts);
        av_packet_unref(out);
    }
    CHECK(!window.pop(out));
    av_packet_free(&out);
}

TEST(SeekPreroll_SharedBackendEligibility) {
    using FluxPlayer::SeekPreroll;
    AVCodecParameters codec{};
    codec.codec_id = AV_CODEC_ID_HEVC;
    codec.codec_tag = MKTAG('h','e','v','1');
    codec.format = AV_PIX_FMT_YUV420P;
    AVPacket* p = makePacket(true);
    p->pts = p->dts = 250;
    auto eligible = [&](double target) { return SeekPreroll::eligible(&codec, {1, 30}, p, target); };
    CHECK(eligible(16.5));
    CHECK(!eligible(8.5));
    CHECK(SeekPreroll::eligible(&codec, {1,30}, p, 8.5, 0.0));
    codec.video_delay = 1;
    CHECK(!eligible(16.5));
    codec.video_delay = 0;
    p->dts = 249;
    CHECK(!eligible(16.5));
    p->pts = p->dts = AV_NOPTS_VALUE;
    CHECK(!eligible(16.5));
    p->pts = p->dts = 250;
    p->flags |= AV_PKT_FLAG_CORRUPT;
    CHECK(!eligible(16.5));
    p->flags = 0;
    CHECK(!eligible(16.5));
    av_packet_free(&p);
}

TEST(SeekPreroll_PreserveTargetAndProgressUpdates) {
    using FluxPlayer::SeekPreroll;
    CHECK(SeekPreroll::discardOutput(7.8, false, 8.1, 7.5));
    CHECK(!SeekPreroll::discardOutput(7.8, true, 8.1, 7.5));
    CHECK(!SeekPreroll::discardOutput(8.0, false, 8.1, 7.5));
    CHECK(!SeekPreroll::discardOutput(8.0995, false, 8.1, 8.0));
    CHECK(!SeekPreroll::discardOutput(8.1, false, 8.1, 8.0));
    CHECK(!SeekPreroll::discardOutput(8.2, false, 8.1, 8.0));
}

// 未初始化解码器时 sendPacket 直接失败，但不能因此崩溃或改变状态。
TEST(HwDecode_UninitializedDecoderDoesNotEnterKeyframeWait) {
    FluxPlayer::VideoDecoder decoder;
    auto* pkt = makePacket(false);
    CHECK(!decoder.sendPacket(pkt));
    // 没有硬件上下文，不属于「硬件失败」，不应进入等关键帧状态。
    CHECK(!decoder.isWaitingForKeyframe());
    av_packet_free(&pkt);
}

// 无硬件设备时 isHWAccelActive() 为 false：这决定了失败是否走等关键帧分支。
TEST(HwDecode_HardwareInactiveBeforeInit) {
    FluxPlayer::VideoDecoder decoder;
    CHECK(!decoder.isHWAccelActive());
    CHECK(!decoder.isWaitingForKeyframe());
}

// clearKeyframeWait 必须能复位丢弃计数，且可重复调用。
TEST(HwDecode_ClearKeyframeWaitIsIdempotent) {
    FluxPlayer::VideoDecoder decoder;
    decoder.clearKeyframeWait();
    decoder.clearKeyframeWait();
    CHECK(!decoder.isWaitingForKeyframe());
}

// flush() 在未初始化时不崩溃，且保持「非等关键帧」状态。
TEST(HwDecode_FlushWithoutContextKeepsCleanState) {
    FluxPlayer::VideoDecoder decoder;
    decoder.flush();
    CHECK(!decoder.isWaitingForKeyframe());
}
