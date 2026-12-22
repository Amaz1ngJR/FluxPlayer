#pragma once

#include <cmath>
#include <cstdint>
#include "FluxPlayer/decoder/SeekPreroll.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
}

namespace FluxPlayer {

// 只使用文件头内完整、平坦的 sidx。索引仅作为 FFmpeg 的定位提示，不直接构造媒体包。
struct DashSeekIndex {
    struct Fragment { int64_t begin = 0, end = 0; };
    int64_t hintUs = 0;
    int64_t keyPts = AV_NOPTS_VALUE;

    static bool independent(const AVPacket& packet, const AVCodecParameters& codec) {
        if (!(packet.flags & AV_PKT_FLAG_KEY) || (packet.flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD)) ||
            !packet.data || packet.size <= 0 || packet.side_data_elems) return false;
        if (codec.codec_id == AV_CODEC_ID_H264) return SeekPreroll::avcSample(packet, true, &codec);
        const auto* p = packet.data;
        const auto* end = p + packet.size;
        if (codec.codec_id == AV_CODEC_ID_HEVC) {
            if (!codec.extradata || codec.extradata_size < 23 || codec.extradata[0] != 1 ||
                (codec.extradata[21] & 3) != 3) return false;
            bool idr = false;
            while (p < end) {
                if (end - p < 7) return false;
                const auto n = AV_RB32(p);
                p += 4;
                if (n < 3 || n > end - p || (p[0] & 0x81) || p[1] != 1) return false;
                const int type = p[0] >> 1;
                if (type == 19 || type == 20) {
                    if (bool(p[2] & 128) == idr) return false;
                    idr = true;
                } else if (type != 35 && type != 39 && type != 40) return false; // 不接受 CRA / 参数集变更
                p += n;
            }
            return idr;
        }
        if (codec.codec_id != AV_CODEC_ID_AV1) return false;
        // 只接受带正常序列头、显式 OBU 长度、单个可显示 KEY_FRAME 的低开销位流。
        bool sequence = false, frame = false;
        while (p < end) {
            const int header = *p++;
            if ((header & 0x87) != 2) return false;
            const int type = header >> 3;
            uint64_t n = 0;
            for (int shift = 0;; shift += 7) {
                if (p == end || shift >= 56) return false;
                const auto b = *p++;
                n |= uint64_t(b & 127) << shift;
                if (!(b & 128)) break;
            }
            if (n > uint64_t(end - p)) return false;
            if (type == 1) {
                if (sequence || n < 2 || (*p & 0x18)) return false;
                sequence = true;
            } else if (type == 6) {
                if (!sequence || frame || n < 2 || (*p & 0xf0) != 0x10) return false;
                frame = true;
            } else if (type != 2 || n || sequence) return false;
            p += n;
        }
        return frame;
    }

    static DashSeekIndex locate(const uint8_t* data, int size, int64_t fileSize,
                                const AVStream& stream, int64_t targetUs, Fragment* fragment = nullptr) {
        if (fragment) *fragment = {};
        const auto tb = stream.time_base;
        const auto fps = stream.avg_frame_rate;
        if (!data || size < 44 || fileSize < size || targetUs <= 0 || !stream.codecpar ||
            (stream.codecpar->codec_id != AV_CODEC_ID_H264 && stream.codecpar->codec_id != AV_CODEC_ID_HEVC &&
             stream.codecpar->codec_id != AV_CODEC_ID_AV1) || stream.start_time < 0 ||
            tb.num != 1 || tb.den <= 0 || fps.num <= 0 || fps.den <= 0 ||
            stream.r_frame_rate.num != fps.num || stream.r_frame_rate.den != fps.den) return {};
        const double frame = double(fps.den) / fps.num;
        if (frame < 1.0 / 240 || frame > 0.05) return {};
        for (int offset = 0; offset <= size - 8;) {
            const auto* box = data + offset;
            const auto length = AV_RB32(box);
            if (length < 8 || length > unsigned(size - offset)) return {};
            offset += int(length);
            if (AV_RB32(box + 4) != MKBETAG('s','i','d','x')) continue;
            if (length < 44 || box[8] > 1 || AV_RB24(box + 9) || AV_RB32(box + 12) != unsigned(stream.id) ||
                AV_RB32(box + 16) != unsigned(tb.den)) return {};
            const bool wide = box[8] == 1;
            const unsigned base = wide ? 40 : 32;
            const auto first = wide ? AV_RB64(box + 20) : AV_RB32(box + 20);
            const auto skip = wide ? AV_RB64(box + 28) : AV_RB32(box + 24);
            const int count = AV_RB16(box + base - 2);
            if (length != base + 12u * count || skip > uint64_t(fileSize - offset) ||
                first != uint64_t(stream.start_time)) return {};
            int64_t pos = offset + int64_t(skip);
            int64_t pts = stream.start_time;
            for (int i = 0; i < count; ++i) {
                const auto* entry = box + base + 12 * i;
                const auto bytes = AV_RB32(entry);
                const auto duration = AV_RB32(entry + 4);
                const auto sap = AV_RB32(entry + 8);
                // FFmpeg global_sidx 标记 starts_with_SAP 但不写类型，仍须逐包验证。
                if (!bytes || (bytes >> 31) || bytes > fileSize - pos || !duration || pts > INT64_MAX - duration ||
                    (sap != 0x90000000u && sap != 0x80000000u)) return {};
                const double gap = double(pts) / tb.den - targetUs / 1e6;
                if (fragment && gap <= 0 && gap + double(duration) / tb.den > 0)
                    *fragment = {pos, pos + bytes};
                if (gap > frame - 0.001) return {};
                if (i && gap >= -0.25 && double(duration) / tb.den >= 1.0) {
                    // 仅处理紧邻 SAP 的请求；晚于目标的 SAP 必须在下一显示点内。
                    const auto frames = av_rescale_q(pts - stream.start_time, tb, av_inv_q(fps));
                    if (frames <= 0 || av_rescale_q(frames, av_inv_q(fps), tb) != pts - stream.start_time)
                        return {};
                    // MOV 的向后定位按解码时间查找。提示落在该独立片段内；不改变用户目标。
                    const auto hint = av_rescale_q(pts + duration / 4, tb, AVRational{1, AV_TIME_BASE});
                    return hint > targetUs ? DashSeekIndex{hint, pts} : DashSeekIndex{};
                }
                pos += bytes;
                pts += duration;
            }
            return {};
        }
        return {};
    }
};
} // namespace FluxPlayer
