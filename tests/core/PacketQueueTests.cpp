// PacketQueue：serial 换代、abort/start、EOF 标记与时长统计。
extern "C" {
#include <libavcodec/packet.h>
#include <libavutil/rational.h>
}

#include "FluxPlayer/core/PacketQueue.h"
#include "TestHarness.h"

using FluxPlayer::PacketQueue;

namespace {

AVPacket* makePacket(int streamIndex, int size, int64_t pts) {
    AVPacket* pkt = av_packet_alloc();
    av_new_packet(pkt, size);
    pkt->stream_index = streamIndex;
    pkt->pts = pts;
    pkt->duration = 1024;
    return pkt;
}

}  // namespace

TEST(PacketQueue_PutAndGetCarriesSerial) {
    PacketQueue q;
    q.setTimeBase(AVRational{1, 48000});

    auto* pkt = makePacket(0, 64, 100);
    CHECK(q.put(pkt));
    CHECK(q.size() == 1);
    CHECK(q.byteSize() > 0);
    CHECK_NEAR(q.duration(), 1024.0 / 48000.0, 1e-9);

    AVPacket* out = av_packet_alloc();
    int serial = -1;
    CHECK(q.get(out, /*block=*/false, &serial) == 1);
    CHECK(serial == q.serial());
    CHECK(out->pts == 100);
    av_packet_free(&out);
    CHECK(q.size() == 0);
}

TEST(PacketQueue_FlushAdvancesSerialAndDropsOldPackets) {
    PacketQueue q;
    const int before = q.serial();
    CHECK(q.put(makePacket(0, 32, 0)));
    q.flush();
    CHECK(q.serial() == before + 1);
    CHECK(q.size() == 0);

    AVPacket* out = av_packet_alloc();
    CHECK(q.get(out, false, nullptr) == -1);  // 非阻塞且为空
    av_packet_free(&out);
}

TEST(PacketQueue_AbortWakesAndStartReenables) {
    PacketQueue q;
    q.abort();
    CHECK(q.isAbort());
    AVPacket* out = av_packet_alloc();
    CHECK(q.get(out, /*block=*/true, nullptr) == 0);  // abort 立即返回
    av_packet_free(&out);

    q.start();
    CHECK(!q.isAbort());
    CHECK(q.put(makePacket(1, 16, 5)));
    AVPacket* again = av_packet_alloc();
    CHECK(q.get(again, false, nullptr) == 1);
    CHECK(again->stream_index == 1);
    av_packet_free(&again);
}

TEST(PacketQueue_NullPacketMarksEof) {
    PacketQueue q;
    q.putNullPacket(2);
    AVPacket* out = av_packet_alloc();
    CHECK(q.get(out, false, nullptr) == 1);
    CHECK(out->data == nullptr);
    CHECK(out->stream_index == 2);
    av_packet_free(&out);
}

TEST(PacketQueue_DurationZeroWithoutTimeBase) {
    PacketQueue q;
    CHECK(q.put(makePacket(0, 8, 0)));
    CHECK_NEAR(q.duration(), 0.0, 1e-12);
}
