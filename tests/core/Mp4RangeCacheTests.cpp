#include "../../src/decoder/Mp4RangeCache.h"
#include "TestHarness.h"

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

TEST(Mp4RangeCache_BackwardHitWithoutModuloConflict) {
    Source src;
    FluxPlayer::Mp4RangeCache cache(src.io);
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
    check(kSize - 17, 17);
    check(0, 64);
    CHECK(src.bytes == before + 17);
    CHECK(!cache.fillNext());
    CHECK(!cache.complete());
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
