#pragma once

#include <cmath>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace FluxPlayer {

// 各后端共用正式 Seek 的入口和落点。只对有确定显示时间的无重排 MP4 启用。
struct SeekPreroll {
    // HLS 点播的长参考链可由帧级软解并行处理；低核心数机器保留硬件优先。
    static bool preferSoftwareHls(const AVCodecParameters* codec, double fps, unsigned threads) {
        return threads >= 8 && codec && codec->codec_id == AV_CODEC_ID_HEVC &&
               (codec->format == AV_PIX_FMT_YUV420P || codec->format == AV_PIX_FMT_YUVJ420P) &&
               codec->width > 0 && codec->width <= 1920 && codec->height > 0 && codec->height <= 1080 &&
               fps > 0.0 && fps <= 30.1;
    }

    static bool eligible(const AVCodecParameters* codec, AVRational tb, const AVPacket* key,
                         double target) {
        if (!codec || codec->codec_id != AV_CODEC_ID_HEVC || codec->video_delay != 0 ||
            codec->format != AV_PIX_FMT_YUV420P || codec->color_range == AVCOL_RANGE_JPEG ||
            (codec->codec_tag != MKTAG('h','e','v','1') && codec->codec_tag != MKTAG('h','v','c','1')) ||
            tb.num <= 0 || tb.den <= 0 || !std::isfinite(target) || !key || !key->data ||
            !(key->flags & AV_PKT_FLAG_KEY) || !ordered(*key)) return false;
        return target - key->pts * av_q2d(tb) >= 1.0;
    }

    static bool ordered(const AVPacket& p) {
        return p.pts >= 0 && p.pts == p.dts && !p.side_data_elems &&
               !(p.flags & (AV_PKT_FLAG_CORRUPT | AV_PKT_FLAG_DISCARD));
    }

    static bool beforeTarget(double pts, double target) { return pts < target - 0.001; }

    // 快路径定期走完整校验以保留长 GOP 进度续期。估算时间和临界帧一律走原路径。
    static bool discardOutput(double pts, bool estimated, double target, double lastProgress) {
        return !estimated && pts >= 0.0 && pts < lastProgress + 0.5 && beforeTarget(pts, target);
    }
};

} // namespace FluxPlayer
