// PacketQueue：serial 换代、abort/start、EOF 标记与时长统计。
extern "C" {
#include <libavcodec/packet.h>
#include <libavutil/rational.h>
}

#include "FluxPlayer/core/PacketQueue.h"
#include "../../src/core/HotGop.h"
#include <cstring>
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

TEST(HotGop_ValidatesEntireGopAndLeavesNextKey) {
    FluxPlayer::HotGop cache;
    PacketQueue q;
    auto make = [](int i) {
        auto* p = makePacket(0, 16, i);
        p->dts = p->pos = i;
        std::memset(p->data, 0, 16);
        p->data[3] = 12;
        p->data[4] = i == 0 || i == 5 ? 38 : 2;
        p->data[5] = 1;
        p->data[6] = 128;
        if (i == 0 || i == 5) p->flags = AV_PKT_FLAG_KEY;
        return p;
    };
    auto* first = make(0);
    int emitted = 0;
    auto emit = [&](FluxPlayer::Frame& f) {
        CHECK(f.getPTS() == 3 + emitted);
        ++emitted;
        return true;
    };
    CHECK(!cache.begin(q, *first, q.serial(), 3, emit));
    for (int i = 0; i <= 5; ++i) {
        auto* p = make(i);
        cache.packet(*p, {1,1});
        av_packet_free(&p);
        if (i != 3 && i != 4) continue;
        FluxPlayer::Frame f;
        auto* av = f.getAVFrame();
        av->pts = i;
        av->format = AV_PIX_FMT_YUV420P;
        av->width = av->height = 16;
        CHECK(av_frame_get_buffer(av, 32) == 0);
        f.setPTS(i);
        cache.output(f);
    }
    for (bool mismatch : {true, false}) {
        q.flush();
        for (int i = 1; i <= 5; ++i) {
            auto* p = make(i);
            if (mismatch && i == 2) p->data[10] = 1;
            CHECK(q.put(p));
            av_packet_free(&p);
        }
        CHECK(cache.begin(q, *first, q.serial(), 3, emit) == !mismatch);
        CHECK(q.size() == (mismatch ? 5 : 1));
    }
    CHECK(emitted == 2);
    av_packet_free(&first);
}

TEST(PacketQueue_ForwardCoverageRequiresContiguousOrderedPackets) {
    PacketQueue q;
    q.setTimeBase({1, 1000});
    const int serial = q.serial();
    for (int i = 0; i < 40; ++i) {
        auto* p = makePacket(0, 64, 1100 + i * 40 + (i >= 30 ? 40 : 0));
        p->dts = p->pts;
        p->duration = 40;
        CHECK(q.put(p));
        av_packet_free(&p);
    }
    CHECK(q.coversForward(1.0, 2.0));
    CHECK(!q.coversForward(1.0, 1.2));
    CHECK(!q.coversForward(1.0, 2.5));
    CHECK(!q.coversForward(1.0, 0.8));
    CHECK(q.serial() == serial && q.size() == 40);
}

TEST(PacketQueue_FastPlaybackKeepsLatestDueKeyAndEof) {
    PacketQueue q;
    q.setTimeBase(AVRational{1, 1000});
    for (int i = 0; i < 9; ++i) {
        auto* p = makePacket(1, 64, i * 100);
        p->duration = 100;
        if (i % 3 == 0) p->flags |= AV_PKT_FLAG_KEY;
        CHECK(q.put(p));
        av_packet_free(&p);
    }
    q.putNullPacket(1);
    const int serial = q.serial();
    const auto bytes = q.byteSize();
    CHECK(q.skipToKeyframe(0.7, serial + 1) == 0);
    CHECK(q.skipToKeyframe(0.29, serial) == 0);
    CHECK(q.skipToKeyframe(0.7, serial) == 6);
    CHECK(q.size() == 4 && q.serial() == serial && q.byteSize() < bytes);
    CHECK_NEAR(q.duration(), 0.3, 1e-9);
    auto* out = av_packet_alloc();
    for (int i = 6; i < 9; ++i) {
        CHECK(q.get(out, false, nullptr) == 1 && out->pts == i * 100);
        av_packet_unref(out);
    }
    CHECK(q.get(out, false, nullptr) == 1 && !out->data);
    CHECK(q.byteSize() == 0);
    av_packet_free(&out);
}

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
