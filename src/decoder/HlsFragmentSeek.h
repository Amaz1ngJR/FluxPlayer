#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
extern "C" {
#include <libavutil/intreadwrite.h>
}

namespace FluxPlayer {

// A single moof followed by a single mdat, with explicit sample tables
// and offsets relative to moof. All other layouts stay on native HLS.
struct HlsFragmentSeek {
    using Bytes = std::vector<uint8_t>;
    struct Run {
        uint32_t box, count, stride, offset, skip = 0;
        uint64_t dts;
    };
    struct Track {
        uint32_t tfdt = 0;
        uint64_t time = 0;
        std::vector<Run> runs;
    };

    // On success only metadata changes. The decoder consumes one continuous
    // suffix of mdat. No data from a second media response is appended.
    static uint32_t trim(Bytes& header, int64_t size, double target, int videoScale, int audioScale) {
        if (header.size() < 40 || header.size() > 128 * 1024 || size <= int64_t(header.size()) ||
            size > INT32_MAX || videoScale <= 0 || audioScale <= 0 || !std::isfinite(target)) return 0;
        auto* b = header.data();
        const uint32_t end = static_cast<uint32_t>(header.size() - 8);
        if (AV_RB32(b) != end || std::memcmp(b + 4, "moof", 4) ||
            AV_RB32(b + end) != size - end || std::memcmp(b + end + 4, "mdat", 4) ||
            AV_RB32(b + 8) != 16 || std::memcmp(b + 12, "mfhd", 4)) return 0;

        Track tracks[2];
        std::vector<std::pair<uint32_t, uint32_t>> spans;
        uint32_t pos = 24;
        for (unsigned t = 0; t < 2; ++t) {
            if (end - pos < 44) return 0;
            const uint32_t len = AV_RB32(b + pos);
            if (len < 44 || len > end - pos || std::memcmp(b + pos + 4, "traf", 4)) return 0;
            const uint32_t limit = pos + len;
            pos += 8;
            if (AV_RB32(b + pos) != 16 || std::memcmp(b + pos + 4, "tfhd", 4) ||
                AV_RB32(b + pos + 8) != 0x020000 || AV_RB32(b + pos + 12) != t + 1) return 0;
            pos += 16;
            if (AV_RB32(b + pos) != 20 || std::memcmp(b + pos + 4, "tfdt", 4) ||
                AV_RB32(b + pos + 8) != 0x01000000) return 0;
            auto& track = tracks[t];
            track.tfdt = pos + 12;
            track.time = AV_RB64(b + track.tfdt);
            if (track.time > INT64_MAX) return 0;
            pos += 20;
            const uint32_t stride = t ? 8 : 16;
            while (pos < limit) {
                if (limit - pos < 20 || std::memcmp(b + pos + 4, "trun", 4) ||
                    AV_RB32(b + pos + 8) != (t ? 0x301u : 0x01000f01u)) return 0;
                const uint32_t n = AV_RB32(b + pos + 12), off = AV_RB32(b + pos + 16);
                if (!n || n > (limit - pos - 20) / stride || AV_RB32(b + pos) != 20 + n * stride) return 0;
                if (!track.runs.empty() && off <= track.runs.back().offset) return 0;
                track.runs.push_back({pos, n, stride, off, 0, track.time});
                uint64_t next = off;
                for (uint32_t i = 0; i < n; ++i) {
                    const auto* p = b + pos + 20 + i * stride;
                    const auto duration = AV_RB32(p), bytes = AV_RB32(p + 4);
                    if (!duration || !bytes || duration > uint32_t(t ? audioScale : videoScale)) return 0;
                    track.time += duration;
                    next += bytes;
                }
                if (next > uint64_t(size)) return 0;
                spans.emplace_back(off, static_cast<uint32_t>(next));
                pos += 20 + n * stride;
            }
            if (track.runs.empty()) return 0;
        }
        if (pos != end) return 0;
        std::sort(spans.begin(), spans.end());
        uint32_t cursor = end + 8;
        for (auto span : spans) {
            if (span.first != cursor) return 0;
            cursor = span.second;
        }
        if (cursor != size) return 0;

        double key = -1;
        uint32_t cut[2] = {cursor, cursor};
        for (unsigned t = 0; t < 2; ++t) {
            auto& track = tracks[t];
            const double scale = t ? audioScale : videoScale;
            if (target < track.runs.front().dts / scale - 0.25 || target > track.time / scale + 0.25) return 0;
            bool found = false;
            for (auto& r : track.runs) {
                uint64_t dts = r.dts;
                uint32_t offset = r.offset;
                for (uint32_t i = 0; i < r.count; ++i) {
                    const auto* p = b + r.box + 20 + i * r.stride;
                    if (!t) {
                        const double pts = (double(dts) + int32_t(AV_RB32(p + 12))) / scale;
                        if ((AV_RB32(p + 8) & 0x03010000) == 0x02000000 && pts <= target - 0.05) {
                            key = pts;
                            cut[0] = offset;
                            found = true;
                        }
                    } else if (!found && (dts + AV_RB32(p)) / scale >= key - 0.08) {
                        cut[1] = offset;
                        found = true;
                    }
                    offset += AV_RB32(p + 4);
                    dts += AV_RB32(p);
                }
            }
            if (!found || key < 0) return 0;
        }
        const uint32_t first = std::min(cut[0], cut[1]);
        const auto skipped = first - (end + 8);
        if (!skipped) return 0;
        // Retain all audio samples from the cut and the first sync video
        // sample at/after the cut. Preserve box positions with free boxes.
        for (unsigned t = 0; t < 2; ++t) {
            bool kept = false;
            auto& track = tracks[t];
            for (auto& r : track.runs) {
                auto* box = b + r.box;
                auto* samples = box + 20;
                while (!kept && r.skip < r.count) {
                    const auto* p = samples + r.skip * r.stride;
                    if (r.offset == cut[t]) {
                        kept = true;
                        AV_WB64(b + track.tfdt, r.dts);
                        break;
                    }
                    r.dts += AV_RB32(p);
                    r.offset += AV_RB32(p + 4);
                    ++r.skip;
                }
                if (r.skip == r.count) {
                    std::memcpy(box + 4, "free", 4);
                    continue;
                }
                const auto bytes = (r.count - r.skip) * r.stride;
                AV_WB32(box + 16, r.offset - skipped);
                if (r.skip) {
                    std::memmove(samples, samples + r.skip * r.stride, bytes);
                    AV_WB32(box, bytes + 20);
                    AV_WB32(box + 12, r.count - r.skip);
                    AV_WB32(samples + bytes, r.skip * r.stride);
                    std::memcpy(samples + bytes + 4, "free", 4);
                }
            }
            if (!kept) return 0;
        }
        AV_WB32(b + end, size - end - skipped);
        return first;
    }
};

} // namespace FluxPlayer
