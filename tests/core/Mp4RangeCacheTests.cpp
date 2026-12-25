#include "../../src/decoder/Mp4RangeCache.h"
#include "../../src/decoder/DashSeekIndex.h"
#include "../../src/decoder/DashHttpPool.h"
#include "TestHarness.h"
#include <future>

namespace {
constexpr int64_t kSize = 32 * 1024 * 1024 + 17;

struct Source {
    int64_t size = kSize;
    int64_t pos = 0, bytes = 0;
    bool interrupt = false;
    static int read(void* opaque, uint8_t* dst, int n) {
        auto& s = *static_cast<Source*>(opaque);
        if (s.interrupt) return AVERROR_EXIT;
        if (s.pos >= s.size) return AVERROR_EOF;
        n = static_cast<int>(std::min<int64_t>(n, s.size - s.pos));
        for (int i = 0; i < n; ++i) dst[i] = (s.pos + i) % 251;
        s.pos += n;
        s.bytes += n;
        return n;
    }
    static int64_t seek(void* opaque, int64_t offset, int whence) {
        if (whence == AVSEEK_SIZE) return static_cast<Source*>(opaque)->size;
        if (whence != SEEK_SET) return AVERROR(EINVAL);
        return static_cast<Source*>(opaque)->pos = offset;
    }
    AVIOContext* io = avio_alloc_context(static_cast<uint8_t*>(av_malloc(4096)), 4096, 0,
                                         this, read, nullptr, seek);
    ~Source() { av_freep(&io->buffer); avio_context_free(&io); }
};
}

TEST(DashRangeStream_FullPrefixBeforeTransferEndsAndShortTail) {
    using namespace std::chrono_literals;
    std::promise<void> finish;
    auto release = finish.get_future();
    std::atomic<int> committed{0};
    FluxPlayer::DashRangeStream stream([&](int64_t, int64_t, uint8_t* dst, int, AVIOInterruptCB,
                                           const FluxPlayer::DashRangeStream::Publish& publish) {
        std::memset(dst, 23, 5);
        publish(3);
        publish(5);
        release.wait();
        std::memset(dst + 5, 42, 4);
        return true;
    }, [&](int64_t, const uint8_t*, int n) { committed += n; });
    uint8_t data[9]{};
    auto first = std::async(std::launch::async, [&] { return stream.read(0, 9, data, 9, 4, {}); });
    const auto early = first.wait_for(2s);
    const int before = committed.load();
    finish.set_value();
    CHECK(early == std::future_status::ready && first.get() == 4);
    CHECK(before == 4 && data[3] == 23);
    CHECK(stream.read(4, 9, data + 4, 5, 4, {}) == 5);
    CHECK(committed == 9 && data[4] == 23 && data[8] == 42);
}

TEST(DashRangeStream_TruncatedTailNeverPublished) {
    int committed = 0;
    FluxPlayer::DashRangeStream stream([](int64_t, int64_t, uint8_t* dst, int, AVIOInterruptCB,
                                          const FluxPlayer::DashRangeStream::Publish& publish) {
        std::memset(dst, 42, 7);
        publish(7);
        return false;
    }, [&](int64_t, const uint8_t*, int n) { committed += n; });
    uint8_t data[8]{};
    CHECK(stream.read(4, 8, data, 4, 4, {[](void*) { return 1; }, nullptr}) == 0);
    stream.read(0, 8, data, 8, 4, {});
    CHECK(stream.read(4, 8, data, 4, 4, {}) == 0);
    CHECK(committed == 4);
}

TEST(Mp4RangeCache_StreamStopsAtResidentWindowAndReusesPrefix) {
    constexpr int block = 32768;
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    Source original;
    FluxPlayer::Mp4RangeCache first(blocks, {}, [&](int64_t) { return original.io; });
    auto* src = first.open();
    CHECK(avio_seek(src, 6 * block, SEEK_SET) == 6 * block);
    CHECK(avio_r8(src) == 6 * block % 251);
    auto noConnection = [](int64_t) -> AVIOContext* { return nullptr; };
    FluxPlayer::Mp4RangeCache reader(blocks, {}, noConnection);
    reader.setRangeRead([](int64_t, int64_t&, uint8_t*, int) { return false; }, 16, true);
    std::atomic<int> requested{0};
    reader.setRangeStream([&](int64_t start, int64_t, uint8_t* dst, int bytes, AVIOInterruptCB,
                              const FluxPlayer::DashRangeStream::Publish& publish) {
        requested.store(bytes);
        for (int i = 0; i < bytes; ++i) dst[i] = (start + i) % 251;
        publish(bytes);
        return true;
    });
    reader.setPrerollRange(0, 16 * block);
    auto* io = reader.open();
    CHECK(io && avio_r8(io) == 0);
    CHECK(requested == 6 * block);
    FluxPlayer::Mp4RangeCache other(blocks, {}, noConnection);
    auto* cached = other.open();
    CHECK(avio_seek(cached, 4 * block, SEEK_SET) == 4 * block);
    CHECK(avio_r8(cached) == 4 * block % 251);
}

TEST(DashRangePriority_ReleaseAndCancellation) {
    FluxPlayer::DashRangePriority gate;
    {
        FluxPlayer::DashRangePriority::Seek first(&gate), second(&gate);
        first.release();
        CHECK(gate.pending());
        CHECK(!gate.wait({[](void*) { return 1; }, nullptr}));
    }
    CHECK(!gate.pending() && gate.wait({}));
}

TEST(DashHttpPool_RequiresExactRangeAndObjectSize) {
    using FluxPlayer::dashInitialSize;
    CHECK(dashInitialSize("bytes 0-131071/68105300", 131072) == 68105300);
    CHECK(dashInitialSize("bytes 0-16/17", 131072) == 17);
    CHECK(!dashInitialSize("bytes 0-15/17", 131072));
    CHECK(!dashInitialSize("bytes 1-16/17", 131072));
    CHECK(!dashInitialSize("bytes 0-16/*", 131072));
    CHECK(!dashInitialSize("bytes 0-16/9223372036854775808", 131072));
    using FluxPlayer::dashContentRange;
    CHECK(dashContentRange("bytes 32768-65535/65536", 32768, 32768, 65536));
    CHECK(!dashContentRange("bytes 32768-65536/65536", 32768, 32768, 65536));
    CHECK(!dashContentRange("bytes 32768-65535/*", 32768, 32768, 65536));
    CHECK(!dashContentRange("bytes 32768-65535/65537", 32768, 32768, 65536));
    CHECK(!dashContentRange("bytes 32768-65535/65536x", 32768, 32768, 65536));
    CHECK(!dashContentRange("bytes 0-1/20", 0, 0, 20));
    CHECK(!dashContentRange("bytes 0-1/20", INT64_MAX, 2, INT64_MAX));
}

TEST(Mp4RangeCache_OpenWarmsFirstRangeWithoutSecondConnection) {
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    int connects = 0, reads = 0;
    auto fallback = [&](int64_t) -> AVIOContext* { ++connects; return nullptr; };
    FluxPlayer::Mp4RangeCache first(blocks, {}, fallback);
    first.setRangeRead([&](int64_t start, int64_t& size, uint8_t* dst, int bytes) {
        ++reads;
        CHECK(start == 0 && !size && bytes == 131072);
        size = 32769;
        std::memset(dst, 42, size);
        return true;
    }, 16, true);
    auto* io = first.open();
    CHECK(io && avio_size(io) == 32769 && first.complete());
    CHECK(avio_r8(io) == 42);
    FluxPlayer::Mp4RangeCache candidate(blocks, {}, fallback);
    auto* next = candidate.open();
    CHECK(next && avio_seek(next, 32768, SEEK_SET) == 32768 && avio_r8(next) == 42);
    CHECK(avio_tell(io) == 1 && reads == 1 && connects == 0);
}

TEST(Mp4RangeCache_StreamFailureRetriesOnlyMissingBlock) {
    constexpr int block = 32768;
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    FluxPlayer::Mp4RangeCache reader(blocks, {}, [](int64_t) -> AVIOContext* { return nullptr; });
    int calls = 0;
    reader.setRangeRead([&](int64_t start, int64_t& size, uint8_t* dst, int bytes) {
        ++calls;
        size = 16 * block;
        if (start && (start != 8 * block || bytes != block)) return false;
        std::memset(dst, start ? 42 : 1, bytes);
        return true;
    }, 16, true);
    reader.setRangeStream([](int64_t start, int64_t, uint8_t* dst, int bytes, AVIOInterruptCB,
                             const FluxPlayer::DashRangeStream::Publish&) {
        if (start == 9 * block) {
            std::memset(dst, 43, bytes);
            return true;
        }
        dst[0] = 255;
        return false;
    });
    auto* io = reader.open();
    CHECK(io && avio_seek(io, 8 * block, SEEK_SET) == 8 * block);
    CHECK(avio_r8(io) == 42 && calls == 2);
    CHECK(avio_seek(io, 9 * block, SEEK_SET) == 9 * block);
    CHECK(avio_r8(io) == 43 && calls == 2);
}

TEST(Mp4RangeCache_InitialRangeFailureDoesNotPublishPartialData) {
    Source original;
    FluxPlayer::Mp4RangeCache cache(std::make_shared<FluxPlayer::Mp4CacheData>(), {},
                                   [&](int64_t) { return original.io; });
    cache.setRangeRead([](int64_t, int64_t& size, uint8_t* dst, int) {
        size = 17;
        dst[0] = 255;
        return false;
    }, 4, true);
    auto* io = cache.open();
    CHECK(io && avio_size(io) == kSize && avio_r8(io) == 0);
}

TEST(Mp4RangeCache_PooledWindowReuseAndFailedReadFallback) {
    constexpr int block = 32768;
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    Source original, fallback;
    FluxPlayer::Mp4RangeCache first(blocks, {}, [&](int64_t) { return original.io; });
    CHECK(first.open());
    int calls = 0, connects = 0;
    FluxPlayer::Mp4RangeCache next(blocks, {}, [&](int64_t) { ++connects; return fallback.io; });
    auto* io = next.open();
    CHECK(io);
    next.setRangeRead([&](int64_t start, int64_t size, uint8_t* dst, int bytes) {
        ++calls;
        CHECK(size == kSize);
        CHECK(bytes == (calls == 1 ? 4 : 8) * block);
        if (calls == 2) { dst[0] = 255; return false; }
        for (int i = 0; i < bytes; ++i) dst[i] = (start + i) % 251;
        return true;
    }, 8);
    uint8_t data[block];
    for (int i = 0; i < 4; ++i) CHECK(avio_read(io, data, block) == block && data[0] == i * block % 251);
    CHECK(calls == 1 && !connects);
    CHECK(avio_r8(io) == 4 * block % 251 && calls == 2 && connects == 1);
    FluxPlayer::Mp4RangeCache shared(first.sharedData());
    auto* cached = shared.open();
    CHECK(avio_seek(cached, 3 * block, SEEK_SET) == 3 * block);
    CHECK(avio_r8(cached) == 3 * block % 251 && !shared.missed());
}

TEST(DashSeekIndex_OnlyHintsAtIndependentPresentationBoundary) {
    AVStream stream{};
    AVCodecParameters params{};
    params.codec_id = AV_CODEC_ID_H264;
    stream.codecpar = &params;
    stream.id = 1;
    stream.start_time = 368;
    stream.time_base = {1, 16000};
    stream.avg_frame_rate = stream.r_frame_rate = {30, 1};
    uint8_t header[64]{};
    AV_WB32(header, 8);
    AV_WB32(header + 4, MKBETAG('f','t','y','p'));
    auto* s = header + 8;
    AV_WB32(s, 56);
    AV_WB32(s + 4, MKBETAG('s','i','d','x'));
    AV_WB32(s + 12, 1);
    AV_WB32(s + 16, 16000);
    AV_WB32(s + 20, 368);
    AV_WB16(s + 30, 2);
    for (int offset : {32, 44}) {
        AV_WB32(s + offset, 1024);
        AV_WB32(s + offset + 4, 80000);
        AV_WB32(s + offset + 8, 0x90000000u);
    }
    auto locate = [&](int64_t us) {
        return FluxPlayer::DashSeekIndex::locate(header, sizeof(header), 2112, stream, us);
    };
    CHECK(locate(5000000).keyPts == 80368);
    CHECK(locate(5023000).hintUs > 5023000);
    CHECK(!locate(4980000).hintUs);
    CHECK(locate(5100000).keyPts == 80368);
    CHECK(!locate(5500000).hintUs);
    FluxPlayer::DashSeekIndex::Fragment fragment;
    CHECK(!FluxPlayer::DashSeekIndex::locate(header, 64, 2112, stream, 7000000, &fragment).hintUs);
    CHECK(fragment.begin == 1088 && fragment.end == 2112);
    CHECK(!FluxPlayer::DashSeekIndex::locate(header, 63, 2112, stream, 5000000).hintUs);
    CHECK(!FluxPlayer::DashSeekIndex::locate(header, 64, 2111, stream, 5000000).hintUs);
    stream.avg_frame_rate = {24, 1};
    CHECK(!locate(5000000).hintUs);
    stream.avg_frame_rate = stream.r_frame_rate;
    s[52] = 0xa0;
    CHECK(!locate(5000000).hintUs);
    s[52] = 0x90;
    s[32] = 0x80;
    CHECK(!locate(5000000).hintUs);
    s[32] = 0;
    AV_WB32(s + 36, 79990);
    CHECK(!locate(5000000).hintUs);
}

TEST(DashSeekIndex_WideOffsetsAndCodecAccessPoints) {
    using FluxPlayer::DashSeekIndex;
    AVCodecParameters codec{};
    AVStream stream{};
    stream.codecpar = &codec;
    stream.id = 1;
    stream.time_base = {1, 12800};
    stream.avg_frame_rate = stream.r_frame_rate = {25, 1};
    uint8_t s[64]{};
    AV_WB32(s, 64);
    AV_WB32(s + 4, MKBETAG('s','i','d','x'));
    s[8] = 1;
    AV_WB32(s + 12, 1);
    AV_WB32(s + 16, 12800);
    AV_WB16(s + 38, 2);
    for (int i : {40, 52}) {
        AV_WB32(s + i, 1024);
        AV_WB32(s + i + 4, 12800);
        AV_WB32(s + i + 8, 0x80000000u);
    }
    auto hint = [&] { return DashSeekIndex::locate(s, 64, 2112, stream, 1000000); };
    codec.codec_id = AV_CODEC_ID_VP9;
    CHECK(!hint().hintUs);
    codec.codec_id = AV_CODEC_ID_HEVC;
    CHECK(hint().hintUs == 1250000);
    uint8_t hvcc[23]{1};
    hvcc[21] = 3;
    codec.extradata = hvcc;
    codec.extradata_size = sizeof(hvcc);
    AVPacket packet{};
    packet.flags = AV_PKT_FLAG_KEY;
    uint8_t hevc[]{0,0,0,3,40,1,0x80};
    packet.data = hevc;
    packet.size = sizeof(hevc);
    CHECK(DashSeekIndex::independent(packet, codec));
    hevc[4] = 42; // CRA
    CHECK(!DashSeekIndex::independent(packet, codec));
    hevc[4] = 38;
    hevc[3] = 4;
    CHECK(!DashSeekIndex::independent(packet, codec));
    codec.codec_id = AV_CODEC_ID_AV1;
    CHECK(hint().keyPts == 12800);
    uint8_t av1[]{0x0a,2,0,0,0x32,2,0x14,0};
    packet.data = av1;
    packet.size = sizeof(av1);
    CHECK(DashSeekIndex::independent(packet, codec));
    av1[6] = 0x80; // show_existing_frame
    CHECK(!DashSeekIndex::independent(packet, codec));
    av1[6] = 0x14;
    av1[5] = 0xff;
    CHECK(!DashSeekIndex::independent(packet, codec));
    s[28] = 0xff;
    CHECK(!hint().hintUs);
}

TEST(Mp4RangeCache_DashFragmentAheadBoundedAndShared) {
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    Source a;
    FluxPlayer::Mp4RangeCache first(blocks, {}, [&](int64_t) { return a.io; });
    auto* input = first.open();
    CHECK(input && avio_r8(input) == 0);
    CHECK(!first.fillDashBlock(0, 65535));
    CHECK(!first.fillDashBlock(65536, a.size));
    for (int i = 0; i < 16; ++i) CHECK(first.fillDashBlock(0, a.size));
    CHECK(!first.fillDashBlock(0, a.size));
    CHECK(avio_tell(input) == 1);
    FluxPlayer::Mp4RangeCache next(first.sharedData());
    auto* cached = next.open();
    CHECK(avio_seek(cached, 524288, SEEK_SET) == 524288);
    CHECK(avio_r8(cached) == 524288 % 251 && !next.missed());
}

TEST(Mp4RangeCache_DashIndependentReadersAndLazyMiss) {
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    Source a, b;
    int connects = 0;
    FluxPlayer::Mp4RangeCache first(blocks, {}, [&](int64_t) { return a.io; });
    auto* left = first.open();
    CHECK(left && avio_r8(left) == 0);
    int64_t requested = -1;
    FluxPlayer::Mp4RangeCache next(blocks, {}, [&](int64_t start) { requested = start; ++connects; return b.io; });
    auto* right = next.open();
    CHECK(right && avio_size(right) == kSize);
    CHECK(avio_r8(right) == 0 && connects == 0);
    uint8_t header[64]{};
    CHECK(next.cachedHeader(header, sizeof(header)) && header[63] == 63);
    CHECK(avio_tell(right) == 1 && connects == 0);
    CHECK(!next.cachedHeader(header, 32769));
    constexpr int64_t offset = 1024 * 1024;
    CHECK(avio_seek(right, offset, SEEK_SET) == offset);
    CHECK(avio_r8(right) == offset % 251 && connects == 1 && requested == offset);
    CHECK(avio_tell(left) == 1);
    const auto before = a.bytes;
    CHECK(avio_seek(left, offset, SEEK_SET) == offset);
    CHECK(avio_r8(left) == offset % 251 && a.bytes == before);
    Source changed;
    changed.size--;
    FluxPlayer::Mp4RangeCache stale(blocks, {}, [&](int64_t) { return changed.io; });
    auto* other = stale.open();
    CHECK(other && avio_seek(other, 2 * offset, SEEK_SET) == 2 * offset);
    uint8_t byte;
    CHECK(avio_read(other, &byte, 1) < 0 && changed.bytes == 0);
    AVIOInterruptCB cancel{[](void*) { return 1; }, nullptr};
    FluxPlayer::Mp4RangeCache cancelled(blocks, cancel, [&](int64_t) { ++connects; return b.io; });
    CHECK(avio_read(cancelled.open(), &byte, 1) == AVERROR_EXIT && connects == 1);
}

TEST(Mp4RangeCache_BackwardHitWithoutModuloConflict) {
    Source src;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto traffic = std::make_shared<FluxPlayer::PlaybackTraffic>();
    cache.setTraffic(traffic);
    auto* io = cache.open();
    CHECK(io != src.io);
    CHECK(avio_size(io) == kSize);
    auto check = [&](int64_t offset, int expected) {
        uint8_t bytes[64]{};
        CHECK(avio_seek(io, offset, SEEK_SET) == offset);
        CHECK(avio_read(io, bytes, sizeof(bytes)) == expected);
        for (int i = 0; i < expected; ++i) CHECK(bytes[i] == (offset + i) % 251);
    };
    check(32760, 64);
    check(1024 * 1024, 64);
    const auto before = src.bytes;
    check(32760, 64);
    CHECK(src.bytes == before);
    CHECK(traffic->bytes.load() == static_cast<uint64_t>(before));
    check(kSize - 17, 17);
    check(0, 64);
    CHECK(src.bytes == before + 17);
    CHECK(traffic->bytes.load() == static_cast<uint64_t>(before + 17));
    CHECK(!cache.fillNext());
    CHECK(!cache.complete());
}

TEST(Mp4RangeCache_DashKeepsFourRegionsWithinExistingBudget) {
    auto blocks = std::make_shared<FluxPlayer::Mp4CacheData>();
    Source src;
    constexpr int block = 32768;
    src.size = 1030LL * block;
    FluxPlayer::Mp4RangeCache cache(blocks, {}, [&](int64_t) { return src.io; });
    auto* io = cache.open();
    for (int i : {1, 2, 3, 4, 1, 5}) cache.rememberDashGop(i * block, i * block, (i + 1) * block);
    uint8_t bytes[block];
    for (int i = 0; i < 1025; ++i) CHECK(avio_read(io, bytes, block) == block);
    const auto before = src.bytes;
    // 反向读取，避免 AVIO 的短距离前跳顺读被淘汰的第 2 块。
    for (int i : {5, 4, 3, 1, 0}) {
        CHECK(avio_seek(io, i * block, SEEK_SET) == i * block);
        CHECK(avio_r8(io) == i * block % 251);
    }
    CHECK(src.bytes == before);
    CHECK(avio_seek(io, 2 * block, SEEK_SET) == 2 * block);
    CHECK(avio_r8(io) == 2 * block % 251 && src.bytes > before);
}

TEST(Mp4RangeCache_EvictsColdBlockAtCapacity) {
    Source src;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    uint8_t bytes[32768];
    for (int i = 0; i < 1024; ++i) CHECK(avio_read(io, bytes, sizeof(bytes)) == 32768);
    CHECK(avio_seek(io, 0, SEEK_SET) == 0 && avio_read(io, bytes, 1) == 1);
    CHECK(avio_seek(io, kSize - 17, SEEK_SET) == kSize - 17 && avio_read(io, bytes, 1) == 1);
    const auto before = src.bytes;
    CHECK(avio_seek(io, 0, SEEK_SET) == 0 && avio_read(io, bytes, 1) == 1);
    CHECK(before == src.bytes);
    CHECK(avio_seek(io, 32768, SEEK_SET) == 32768 && avio_read(io, bytes, 1) == 1);
    CHECK(src.bytes > before);
}

TEST(Mp4RangeCache_PartialPreviewRangesAndIdleFill) {
    Source src;
    constexpr int block = 32768;
    src.size = 3 * block + 17;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    for (int i = 0; i < 4; ++i) CHECK(cache.addSample(i * block, 17, i, i+1, i != 1));
    uint8_t byte;
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(avio_seek(io, 3 * block, SEEK_SET) == 3 * block);
    CHECK(avio_read(io, &byte, 1) == 1);
    const auto shared = cache.sharedData();
    const auto ranges = shared->timeRanges();
    CHECK(ranges.size() == 2);
    CHECK(ranges[0].second == 1 && ranges[1].first == 3);
    const auto pos = avio_tell(io), before = src.bytes;
    FluxPlayer::Mp4RangeCache preview(shared);
    auto* reader = preview.open();
    CHECK(avio_read(reader, &byte, 1) == 1 && byte == 0);
    // 超过 AVIO 顺序短跳阈值，让缺块发生在 read 而非 seek 内部。
    CHECK(avio_seek(reader, 2 * block + 1, SEEK_SET) == 2 * block + 1);
    CHECK(avio_read(reader, &byte, 1) < 0 && preview.missed());
    CHECK(src.bytes == before);
    CHECK(cache.fillNext() && !shared->complete());
    CHECK(cache.fillNext() && shared->complete());
    CHECK(!cache.fillNext() && avio_tell(io) == pos);
    CHECK(shared->timeRanges().size() == 1);
}

TEST(Mp4Prefetch_MainReadPreemptsBackgroundAndCancelledPreview) {
    FluxPlayer::Mp4Prefetch pump;
    std::atomic<bool> active{false};
    std::atomic<int> backgroundCalls{0};
    pump.start([](auto& request) { return request.main ? 1 : 2; }, [&](int64_t) {
        active = true;
        ++backgroundCalls;
        while (pump.backgroundInterrupt() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return false;
    });
    pump.resume();
    for (int i = 0; i < 200 && !active.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(active.load());
    uint8_t byte;
    FluxPlayer::Mp4Prefetch::Request main{0, 0, &byte, 1, true};
    FluxPlayer::Mp4Prefetch::Request preview{65536, 0, &byte, 1, false};
    CHECK(pump.submit(preview, {[](void*) { return 1; }, nullptr}) == AVERROR_EXIT);
    CHECK(pump.submit(main, {}) == 1);
    CHECK(pump.submit(preview, {}) == 2);
    pump.stop();
    CHECK(backgroundCalls.load() == 1);
}

TEST(Mp4RangeCache_WorkerFillsPreviewHoleWithoutMovingPlayback) {
    Source src;
    constexpr int block = 32768;
    src.size = 9 * block + 17;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    uint8_t byte = 0;
    CHECK(avio_read(io, &byte, 1) == 1);
    cache.startWorker();
    FluxPlayer::Mp4RangeCache preview(cache.sharedData());
    auto* reader = preview.open();
    CHECK(avio_seek(reader, 5 * block, SEEK_SET) == 5 * block);
    CHECK(avio_read(reader, &byte, 1) == 1 && byte == (5 * block) % 251);
    CHECK(avio_tell(io) == 1 && !cache.complete());
    const auto bytes = src.bytes;
    CHECK(avio_seek(io, 5 * block, SEEK_SET) == 5 * block);
    CHECK(avio_read(io, &byte, 1) == 1 && src.bytes == bytes);
    cache.prefetch();
    for (int i = 0; i < 200 && !cache.complete(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    cache.stopWorker();
    CHECK(cache.complete());
    // 底层 AVIO 的短跳允许顺序读过预览已驻留的那一块。
    CHECK(src.bytes >= src.size && src.bytes <= src.size + block);
    CHECK(avio_tell(io) == 5 * block + 1);
}

TEST(Mp4RangeCache_StoppedWorkerRejectsMissButKeepsResidentBlocks) {
    Source src;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    cache.startWorker();
    uint8_t byte;
    CHECK(avio_read(io, &byte, 1) == 1);
    FluxPlayer::Mp4RangeCache preview(cache.sharedData());
    auto* reader = preview.open();
    cache.stopWorker();
    CHECK(avio_read(reader, &byte, 1) == 1);
    CHECK(avio_seek(reader, 1024 * 1024, SEEK_SET) == 1024 * 1024);
    CHECK(avio_read(reader, &byte, 1) < 0 && preview.missed());
}

TEST(Mp4RangeCache_OnlyCompleteAfterFillingHole) {
    Source src;
    // 避开 AVIO 的短距离顺序预读，确保首尾之间确实有未读块。
    src.size = 3 * 32768 + 17;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    uint8_t byte = 0;
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(avio_seek(io, 3 * 32768, SEEK_SET) == 3 * 32768);
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(avio_seek(io, 0, SEEK_SET) == 0);
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(!cache.complete());
    CHECK(!cache.snapshot());
    CHECK(avio_seek(io, 32768, SEEK_SET) == 32768);
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(!cache.complete());
    CHECK(avio_seek(io, 65536, SEEK_SET) == 65536);
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(cache.complete());
    const auto before = src.bytes;
    const auto pos = avio_tell(io);
    FluxPlayer::Mp4RangeCache preview(cache.snapshot());
    auto* other = preview.open();
    CHECK(avio_seek(other, 65540, SEEK_SET) == 65540);
    CHECK(avio_read(other, &byte, 1) == 1);
    CHECK(byte == 65540 % 251);
    CHECK(avio_tell(io) == pos);
    CHECK(src.bytes == before);
}

TEST(Mp4RangeCache_InterruptedReadIsNotCached) {
    Source src;
    FluxPlayer::Mp4RangeCache cache(src.io);
    auto* io = cache.open();
    src.interrupt = true;
    uint8_t byte = 0;
    CHECK(avio_read(io, &byte, 1) == AVERROR_EXIT);
    src.interrupt = false;
    io->error = io->eof_reached = 0;
    CHECK(avio_read(io, &byte, 1) == 1);
    CHECK(src.bytes >= 32768);
}

TEST(Mp4RangeCache_NonSeekablePassThrough) {
    Source src;
    src.io->seekable = 0;
    FluxPlayer::Mp4RangeCache cache(src.io);
    CHECK(cache.open() == src.io);
}
