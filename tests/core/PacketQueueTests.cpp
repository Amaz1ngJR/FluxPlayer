// PacketQueue：serial 换代、abort/start、EOF 标记与时长统计。
extern "C" {
#include <libavcodec/packet.h>
#include <libavutil/rational.h>
}

#include "FluxPlayer/core/PacketQueue.h"
#include "../../src/core/HotGop.h"
#include "../../src/core/DashPacketSource.h"
#include <cstring>
#include <future>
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

TEST(PacketQueue_DashTargetWaitsForCommitOrInvalidation) {
    PacketQueue queue;
    queue.start();
    for (int action = 0; action < 3; ++action) {
        const int serial = queue.serial();
        queue.beginDashPreroll();
        CHECK(queue.dashPreroll(serial));
        auto waiting = std::async(std::launch::async, [&] {
            queue.waitDashCommit(serial);
            return !queue.isAbort() && queue.serial() == serial;
        });
        const auto before = waiting.wait_for(std::chrono::milliseconds(10));
        if (action == 0) queue.commitDashPreroll();
        if (action == 1) queue.flush();
        if (action == 2) queue.abort();
        CHECK(before == std::future_status::timeout);
        CHECK(waiting.get() == (action == 0));
    }
}

TEST(DashPacketSource_ReplaysFromKeyAndRejoinsLiveCursor) {
    FluxPlayer::DashPacketSource source;
    source.enableHistory();
    auto active = [] { return false; };
    const AVRational tb{1, 1000};
    auto* out = av_packet_alloc();
    for (int i = 0; i < 12; ++i) {
        auto* p = makePacket(i % 2, 8, i / 2 * 100);
        p->dts = p->pts;
        p->duration = 100;
        if (!i || i == 6) p->flags = AV_PKT_FLAG_KEY;
        CHECK(source.push(p, active));
        av_packet_free(&p);
        if (i < 10) CHECK(source.read(out, active) == 0);
    }
    CHECK(!source.rewind(.45, tb, tb));
    CHECK(source.rewind(.15, tb, tb));
    CHECK(source.read(out, [] { return true; }) == AVERROR_EXIT);
    CHECK(source.read(out, active) == 0 && out->pts == 0);
    CHECK(source.rewind(.35, tb, tb));
    CHECK(!source.rewind(.7, tb, tb));
    source.finish(true);
    for (int i = 6; i < 12; ++i) {
        CHECK(source.read(out, active) == 0);
        CHECK(out->pts == i / 2 * 100 && out->stream_index == i % 2);
    }
    CHECK(source.read(out, active) == AVERROR_EOF);
    av_packet_free(&out);
}

TEST(DashPacketSource_EvictedKeyAndFailedInputCannotReplay) {
    FluxPlayer::DashPacketSource source;
    source.enableHistory();
    auto active = [] { return false; };
    const AVRational tb{1, 1000};
    auto* out = av_packet_alloc();
    for (int i = 0; i < 2052; ++i) {
        auto* p = makePacket(i % 2, 8, i / 2);
        p->dts = p->pts;
        if (!i || i == 2000) p->flags = AV_PKT_FLAG_KEY;
        CHECK(source.push(p, active));
        CHECK(source.read(out, active) == 0);
        av_packet_free(&p);
    }
    CHECK(!source.rewind(.5, tb, tb));
    source.finish(false);
    CHECK(!source.rewind(1.01, tb, tb));
    av_packet_free(&out);
}

TEST(DashPacketSource_MovesPacketsAndDrainsBeforeEof) {
    FluxPlayer::DashPacketSource source;
    auto active = [] { return false; };
    auto cancelled = [] { return true; };
    auto* input = makePacket(0, 32, 300);
    input->dts = 200;
    const auto* bytes = input->data;
    CHECK(source.push(input, active));
    CHECK(!input->data);
    CHECK(source.read(input, cancelled) == AVERROR_EXIT);
    source.finish(true);
    CHECK(source.read(input, active) == 0);
    CHECK(input->pts == 300 && input->dts == 200 && input->data == bytes);
    CHECK(source.read(input, active) == AVERROR_EOF);
    CHECK(!source.push(input, active));
    av_packet_free(&input);
}

TEST(DashPacketSource_RejectsChangedCodecConfiguration) {
    AVCodecParameters a{}, b{};
    uint8_t first[] = {1, 100, 0, 40, 255, 225, 0};
    uint8_t second[] = {1, 100, 0, 40, 255, 225, 0};
    a.codec_type = b.codec_type = AVMEDIA_TYPE_VIDEO;
    a.codec_id = b.codec_id = AV_CODEC_ID_H264;
    a.width = b.width = 1920;
    a.height = b.height = 1080;
    a.extradata = first;
    b.extradata = second;
    a.extradata_size = b.extradata_size = sizeof(first);
    AVStream left{}, right{};
    left.codecpar = &a;
    right.codecpar = &b;
    left.time_base = {1, 1000};
    right.time_base = {1, 90000};
    CHECK(FluxPlayer::DashPacketSource::compatible(&left, &right));
    second[3] = 42;
    CHECK(!FluxPlayer::DashPacketSource::compatible(&left, &right));
}

TEST(DashPacketSource_CompatibleWithoutCodecPrivateData) {
    AVCodecParameters a{}, b{};
    a.codec_type = b.codec_type = AVMEDIA_TYPE_VIDEO;
    a.codec_id = b.codec_id = AV_CODEC_ID_VP9;
    a.width = b.width = 640;
    a.height = b.height = 360;
    AVStream left{}, right{};
    left.codecpar = &a;
    right.codecpar = &b;
    left.time_base = right.time_base = {1, 1000};
    CHECK(FluxPlayer::DashPacketSource::compatible(&left, &right));
    b.width = 320;
    CHECK(!FluxPlayer::DashPacketSource::compatible(&left, &right));
    b.width = 640;
    b.codec_id = AV_CODEC_ID_HEVC;
    CHECK(!FluxPlayer::DashPacketSource::compatible(&left, &right));
}

TEST(DashPacketSource_LargePacketExclusivelyOccupiesQueue) {
    FluxPlayer::DashPacketSource source;
    auto active = [] { return false; };
    auto* big = makePacket(0, 8 * 1024 * 1024 + 1, 1);
    auto* next = makePacket(1, 8, 2);
    CHECK(source.push(big, active));
    int polls = 0;
    CHECK(!source.push(next, [&] { return ++polls > 1; }));
    CHECK(source.read(big, active) == 0 && big->pts == 1);
    CHECK(source.push(next, active));
    av_packet_free(&big);
    av_packet_free(&next);
}

TEST(DashPacketSource_BoundedQueueWrapsWithoutReordering) {
    FluxPlayer::DashPacketSource source;
    auto active = [] { return false; };
    for (int i = 0; i < 256; ++i) {
        auto* packet = makePacket(i % 2, 8, i);
        CHECK(source.push(packet, active));
        av_packet_free(&packet);
    }
    auto* last = makePacket(0, 8, 256);
    int polls = 0;
    CHECK(!source.push(last, [&] { return ++polls > 1; }));
    CHECK(last->pts == 256 && last->size == 8);
    auto* out = av_packet_alloc();
    CHECK(source.read(out, active) == 0 && out->pts == 0);
    CHECK(source.push(last, active));
    source.finish(true);
    for (int i = 1; i <= 256; ++i) {
        CHECK(source.read(out, active) == 0);
        CHECK(out->pts == i && out->stream_index == i % 2);
    }
    CHECK(source.read(out, active) == AVERROR_EOF);
    av_packet_free(&out);
    av_packet_free(&last);
}

TEST(DashPacketSource_CancelAndFailureAreNotEof) {
    FluxPlayer::DashPacketSource source;
    auto* input = makePacket(1, 24, 20);
    CHECK(!source.push(input, [] { return true; }));
    CHECK(input->size == 24);
    source.finish(false);
    CHECK(source.read(input, [] { return false; }) == AVERROR(EIO));
    av_packet_free(&input);
}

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
    q.flush();
    for (int i = 1; i <= 5; ++i) {
        auto* p = make(i);
        CHECK(q.put(p));
        av_packet_free(&p);
    }
    CHECK(!cache.begin(q, *first, q.serial(), 2.9, emit));
    CHECK(!cache.begin(q, *first, q.serial(), 4.1, emit));
    CHECK(q.size() == 5);
    emitted = 1;
    CHECK(cache.begin(q, *first, q.serial(), 3.5, emit));
    CHECK(emitted == 2 && q.size() == 1);
    av_packet_free(&first);
}

TEST(HotGop_ShortTailsShareLruAndRespectFrameAndPacketBudgets) {
    PacketQueue q;
    auto visit = [&](FluxPlayer::HotGop& cache, int base, int frames, int bytes) {
        auto sample = [&](int i) {
            auto* p = makePacket(0, bytes, base + i);
            p->dts = p->pos = p->pts;
            const bool key = i == 0 || i == frames + 1;
            if (key) p->flags = AV_PKT_FLAG_KEY;
            std::memset(p->data, 0, bytes);
            for (int j = 0; j < 4; ++j) p->data[3 - j] = (bytes - 4) >> (8 * j);
            p->data[4] = key ? 38 : 2;
            p->data[5] = 1;
            p->data[6] = 128;
            return p;
        };
        q.flush();
        for (int i = 1; i <= frames + 1; ++i) {
            auto* p = sample(i);
            CHECK(q.put(p));
            av_packet_free(&p);
        }
        auto* first = sample(0);
        int emitted = 0;
        const bool hit = cache.begin(q, *first, q.serial(), base + 1, [&](FluxPlayer::Frame& f) {
            ++emitted;
            CHECK(f.getPTS() == base + emitted);
            return true;
        });
        av_packet_free(&first);
        CHECK(emitted == (hit ? frames : 0));
        CHECK(q.size() == (hit ? 1 : frames + 1));
        if (hit) return true;
        for (int i = 0; i <= frames + 1; ++i) {
            auto* p = sample(i);
            cache.packet(*p, {1, 1});
            av_packet_free(&p);
            if (!i || i > frames) continue;
            FluxPlayer::Frame f;
            auto* av = f.getAVFrame();
            av->pts = base + i;
            av->format = AV_PIX_FMT_YUV420P;
            av->width = av->height = 16;
            CHECK(av_frame_get_buffer(av, 32) == 0);
            f.setPTS(base + i);
            cache.output(f);
        }
        return false;
    };
    FluxPlayer::HotGop shortTails;
    for (int base : {0, 10, 20, 30}) CHECK(!visit(shortTails, base, 2, 16));
    CHECK(visit(shortTails, 0, 2, 16));
    CHECK(!visit(shortTails, 40, 2, 16));
    CHECK(visit(shortTails, 20, 2, 16));
    CHECK(!visit(shortTails, 10, 2, 16));

    FluxPlayer::HotGop longTails, largePackets;
    for (int base : {0, 10, 20, 0}) {
        CHECK(!visit(longTails, base, 8, 16));
        CHECK(!visit(largePackets, base, 1, 1536 * 1024));
    }
}

TEST(PacketQueue_ReorderedVideoNeedsContinuousDtsThroughTarget) {
    PacketQueue q;
    q.setTimeBase({1, 1000});
    for (int i = 0; i <= 10; ++i) {
        auto* p = makePacket(0, 64, 1100 + 40 * i + (i % 3 ? 0 : 120));
        p->dts = 1100 + 40 * i;
        p->duration = 40;
        CHECK(q.put(p));
        av_packet_free(&p);
        if (i == 9) CHECK(!q.coversForward(1, 1.5, true));
    }
    CHECK(q.coversForward(1, 1.5, true));
    CHECK(!q.coversForward(1, 1.5));
    CHECK(q.size() == 11);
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
