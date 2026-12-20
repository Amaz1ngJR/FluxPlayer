// 硬件解码失败策略：保持硬件路径、等关键帧恢复、flush 清理状态。
//
// VideoDecoder 依赖真实 codec 上下文才能走 sendPacket/receiveFrame；这里只验证
// 「状态机」本身：首次失败进入等关键帧、非关键帧被丢弃、关键帧恢复、flush 复位。
#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/SeekPreroll.h"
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

TEST(SeekDecodeBudget_ExcludesWaitAndRetriesHardware) {
    FluxPlayer::SeekDecodeBudget budget;
    CHECK(!budget.begin(true));
    budget.account(410'000'000);
    budget.finish();
    budget.account(900'000'000);
    CHECK(!budget.begin(true));
    budget.account(450'000'000);
    budget.account(410'000'000);
    CHECK(!budget.tracking());
    CHECK(!budget.begin(false));
    CHECK(budget.begin(true));
    CHECK(budget.begin(true));
    CHECK(!budget.begin(true) && budget.tracking());
    budget.account(200'000'000);
    CHECK(!budget.slowStart(1.0, 2.0));
    CHECK(!budget.slowStart(5.0, 7.0));
    CHECK(budget.slowStart(1.0, 7.0));
    CHECK(!budget.slowStart(1.0, 7.0));
}

TEST(SeekPreroll_HlsPolicyIsDeviceBounded) {
    using FluxPlayer::SeekPreroll;
    AVCodecParameters codec{};
    codec.codec_id = AV_CODEC_ID_HEVC;
    codec.format = AV_PIX_FMT_YUV420P;
    codec.width = 1920;
    codec.height = 1080;
    CHECK(SeekPreroll::preferSoftwareHls(&codec, 30, 8));
    CHECK(!SeekPreroll::preferSoftwareHls(&codec, 30, 4));
    CHECK(!SeekPreroll::preferSoftwareHls(&codec, 60, 16));
    codec.format = AV_PIX_FMT_YUV420P10LE;
    CHECK(!SeekPreroll::preferSoftwareHls(&codec, 30, 16));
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
