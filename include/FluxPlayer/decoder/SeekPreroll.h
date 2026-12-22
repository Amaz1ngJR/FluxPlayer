#pragma once

#include <cmath>
#include <cstring>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace FluxPlayer {

// 各后端共用正式 Seek 的入口和落点。
struct SeekPreroll {
    // 只接收四字节长度前缀、每包一幅图像的 AVC。参数集变更交还 FFmpeg。
    static bool avcSample(const AVPacket& p, bool key, const AVCodecParameters* codec,
                          bool* disposable = nullptr) {
        if (disposable) *disposable = false;
        bool nonReference = !key;
        if (!p.data || p.size < 6 || p.pts < 0 || p.dts == AV_NOPTS_VALUE || p.pts < p.dts ||
            p.side_data_elems || (p.flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD))) return false;
        bool slice = false;
        for (int i = 0; i < p.size;) {
            if (p.size - i < 5) return false;
            const auto* b = p.data + i;
            const uint32_t n = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (b[2] << 8) | b[3];
            if (!n || n > uint32_t(p.size - i - 4) || (b[4] & 128)) return false;
            const int type = b[4] & 31;
            // AUD 只划分访问单元。SEI、参数集和任一参考切片均禁止跳过。
            if ((type != 1 && type != 9) || (b[4] & 0x60)) nonReference = false;
            if (type == (key ? 5 : 1)) {
                if (n < 2 || bool(b[5] & 128) == slice) return false;
                slice = true;
            } else if (type == 7 || type == 8) {
                // 分片首包常重复 avcC 中的 SPS/PPS。内容变化或多参数集不能复用会话。
                if (!key || slice || !codec || !codec->extradata || codec->extradata_size < 11) return false;
                const auto* cfg = codec->extradata;
                const int sps = cfg[6] * 256 + cfg[7];
                if ((cfg[5] & 31) != 1 || sps > codec->extradata_size - 11 || cfg[8 + sps] != 1) return false;
                const int off = type == 7 ? 8 : 11 + sps;
                if (n != unsigned(cfg[off-2] * 256 + cfg[off-1]) || n > unsigned(codec->extradata_size - off) ||
                    std::memcmp(b + 4, cfg + off, n)) return false;
            } else if (type != 6 && type != 9 && type != 12) return false;
            i += 4 + int(n);
        }
        if (disposable) *disposable = slice && nonReference;
        return slice;
    }

    static bool avcEligible(const AVCodecParameters* c, AVRational tb, const AVPacket& key, double target) {
        return c && c->codec_id == AV_CODEC_ID_H264 && c->codec_tag == MKTAG('a','v','c','1') &&
            c->format == AV_PIX_FMT_YUV420P && c->color_range != AVCOL_RANGE_JPEG &&
            c->field_order == AV_FIELD_PROGRESSIVE && c->extradata && c->extradata_size >= 7 &&
            c->extradata[0] == 1 && (c->extradata[4] & 3) == 3 && tb.num > 0 && tb.den > 0 &&
            (key.flags & AV_PKT_FLAG_KEY) && avcSample(key, true, c) && std::isfinite(target) &&
            // 分片索引可直接定位到目标之后不足一帧的 IDR；它已经是应显示的首帧。
            (target >= key.pts * av_q2d(tb) - 0.001 ||
             (key.duration > 0 && key.duration * av_q2d(tb) <= 0.05 &&
              target > (key.pts - key.duration) * av_q2d(tb) + 0.001));
    }

    static bool eligible(const AVCodecParameters* codec, AVRational tb, const AVPacket* key,
                         double target, double minPreroll = 1.0) {
        if (!codec || codec->codec_id != AV_CODEC_ID_HEVC || codec->video_delay != 0 ||
            codec->format != AV_PIX_FMT_YUV420P || codec->color_range == AVCOL_RANGE_JPEG ||
            (codec->codec_tag != MKTAG('h','e','v','1') && codec->codec_tag != MKTAG('h','v','c','1')) ||
            tb.num <= 0 || tb.den <= 0 || !std::isfinite(target) || !key || !key->data ||
            !(key->flags & AV_PKT_FLAG_KEY) || !ordered(*key)) return false;
        return target - key->pts * av_q2d(tb) >= minPreroll;
    }

    static bool ordered(const AVPacket& p) {
        return p.pts >= 0 && p.pts == p.dts && !p.side_data_elems &&
               !(p.flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD));
    }

    static bool beforeTarget(double pts, double target) { return pts < target - 0.001; }

    // 简单的四字节长度前缀 HEVC 单切片；多 NAL、参数集更新和开放重排不复用。
    static bool validNal(const AVPacket* p, bool key) {
        if (!p || !p->data || p->size < 7) return false;
        const auto* b = p->data;
        const auto n = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3];
        const int type = b[4] >> 1;
        return n == uint32_t(p->size - 4) && !(b[4] & 1) && b[5] == 1 && (b[6] & 128) &&
               (key ? (type == 19 || type == 20 || type == 21) : (type == 0 || type == 1));
    }

    // 快路径定期走完整校验以保留长 GOP 进度续期。估算时间和临界帧一律走原路径。
    static bool discardOutput(double pts, bool estimated, double target, double lastProgress) {
        return !estimated && pts >= 0.0 && pts < lastProgress + 0.5 && beforeTarget(pts, target);
    }
};

} // namespace FluxPlayer
