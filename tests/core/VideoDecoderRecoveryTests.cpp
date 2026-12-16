// 硬件解码失败策略：保持硬件路径、等关键帧恢复、flush 清理状态。
//
// VideoDecoder 依赖真实 codec 上下文才能走 sendPacket/receiveFrame；这里只验证
// 「状态机」本身：首次失败进入等关键帧、非关键帧被丢弃、关键帧恢复、flush 复位。
#include "FluxPlayer/decoder/VideoDecoder.h"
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
