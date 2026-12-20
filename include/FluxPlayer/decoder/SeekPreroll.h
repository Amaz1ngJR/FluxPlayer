#pragma once

#include <cmath>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace FluxPlayer {

// 只累计解码调用成本，不把取包等待、队列背压和渲染算作设备过载。
class SeekDecodeBudget {
public:
    bool begin(bool eligible) {
        elapsed_ = 0;
        tracking_ = eligible && !cooldown_;
        if (!eligible || !cooldown_) return false;
        --cooldown_;
        return true;
    }
    bool tracking() const { return tracking_; }
    // 已经完成约一秒媒体内容，且还剩至少四秒。只在早期一次性止损，避免接近目标重放。
    bool slowStart(double decoded, double remaining) {
        if (!tracking_ || elapsed_ < 180'000'000 || decoded < 0.9 || decoded > 1.6 || remaining < 4.0 ||
            elapsed_ * (decoded + remaining) < 1.25e9 * decoded) return false;
        cooldown_ = 2;
        tracking_ = false;
        return true;
    }
    void account(int64_t ns) {
        if (tracking_ && ns > 0 && (elapsed_ += ns) >= 850'000'000) {
            cooldown_ = 2;
            tracking_ = false;
        }
    }
    void finish() { tracking_ = false; }
private:
    int64_t elapsed_ = 0;
    int cooldown_ = 0;
    bool tracking_ = false;
};

// 各后端共用正式 Seek 的入口和落点。只对有确定显示时间的无重排 MP4 启用。
struct SeekPreroll {
    // 长参考链可由帧级软解并行处理；低核心数机器保留硬件优先。
    static bool softwareCapable(const AVCodecParameters* codec, double fps, unsigned threads) {
        return threads >= 8 && codec && codec->codec_id == AV_CODEC_ID_HEVC &&
               (codec->format == AV_PIX_FMT_YUV420P || codec->format == AV_PIX_FMT_YUVJ420P) &&
               codec->width > 0 && codec->width <= 1920 && codec->height > 0 && codec->height <= 1080 &&
               fps > 0.0 && fps <= 30.1;
    }

    static bool preferSoftwareHls(const AVCodecParameters* codec, double fps, unsigned threads) {
        return softwareCapable(codec, fps, threads);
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
