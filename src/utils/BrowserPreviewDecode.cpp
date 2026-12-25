#include "BrowserPreviewDecode.h"
#include "PreviewDecoder.h"
#include "BrowserMediaCatalog.h"
#include <cstring>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace FluxPlayer {
namespace {
struct Reader {
    const PreviewBytes& data;
    int64_t position = 0;
    static int read(void* opaque, uint8_t* dst, int requested) {
        auto& r = *static_cast<Reader*>(opaque);
        const bool head = r.position < static_cast<int64_t>(r.data.head.size());
        const auto& block = head ? r.data.head : r.data.tail;
        const int64_t offset = head ? r.position : r.position - (r.data.size - static_cast<int64_t>(block.size()));
        if (offset < 0 || offset >= static_cast<int64_t>(block.size())) return AVERROR_EOF;
        const int n = std::min<int>(requested, static_cast<int>(block.size()-offset));
        std::memcpy(dst, block.data()+offset, n);
        r.position += n;
        return n;
    }
    static int64_t seek(void* opaque, int64_t offset, int whence) {
        auto& r = *static_cast<Reader*>(opaque);
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE) return r.data.size;
        const auto base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? r.position : whence == SEEK_END ? r.data.size : -1;
        if (base < 0 || offset < -base || offset > r.data.size-base) return AVERROR(EINVAL);
        return r.position = base + offset;
    }
};

struct Resources {
    AVFormatContext* format = avformat_alloc_context();
    AVIOContext* io = nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    SwsContext* scaler = nullptr;
    AVDictionary* options = nullptr;
    ~Resources() {
        av_dict_free(&options);
        sws_freeContext(scaler);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avformat_close_input(&format);
        if (io) av_freep(&io->buffer);
        avio_context_free(&io);
    }
};

std::vector<uint8_t> decodeOnce(const PreviewBytes& input, AVIOInterruptCB interrupt,
                                PreviewInfo* info, PreviewDecoder& decoder) {
    auto stopped = [&] { return interrupt.callback && interrupt.callback(interrupt.opaque); };
    if (stopped() || input.head.empty() || input.size < static_cast<int64_t>(input.head.size()+input.tail.size())) return {};
    Reader reader{input};
    Resources r;
    if (!r.format || !r.packet || !r.frame) return {};
    auto* buffer = static_cast<uint8_t*>(av_malloc(32768));
    if (!buffer) return {};
    r.io = avio_alloc_context(buffer,32768,0,&reader,Reader::read,nullptr,Reader::seek);
    if (!r.io) { av_free(buffer); return {}; }
    r.format->pb = r.io;
    r.format->flags |= AVFMT_FLAG_CUSTOM_IO;
    r.format->interrupt_callback = interrupt;
    r.format->probesize = 256*1024;
    r.format->max_analyze_duration = AV_TIME_BASE;
    r.format->max_streams = 24;
    // A captured playlist must not cause FFmpeg to open nested URLs/files.
    av_dict_set(&r.options,"format_whitelist","mov,matroska,mpegts",0);
    av_dict_set(&r.options,"protocol_whitelist","none",0);
    if (avformat_open_input(&r.format,nullptr,nullptr,&r.options) < 0 || stopped()) return {};
    // Read compressed packets directly; find_stream_info would open additional
    // decoders before we can limit threads and frame dimensions.
    AVCodecContext* ctx = nullptr;
    int video = -1;
    for (int i=0; i<192 && !stopped(); ++i) {
        av_packet_unref(r.packet);
        const bool eof = av_read_frame(r.format,r.packet) < 0;
        if (!eof) {
            auto* stream = r.format->streams[r.packet->stream_index];
            auto* par = stream->codecpar;
            if (par->codec_type != AVMEDIA_TYPE_VIDEO || (stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
            if (video < 0) {
                video = r.packet->stream_index;
                ctx = decoder.open(par, PreviewDecoder::Mode::Browser);
                if (!ctx) return {};
            }
            if (video != r.packet->stream_index) continue;
        }
        if (!ctx) break;
        if (avcodec_send_packet(ctx,eof ? nullptr : r.packet) < 0 && !eof) continue;
        auto* f = r.frame;
        if (avcodec_receive_frame(ctx,f) == 0 && !stopped()) {
            if (f->width <= 0 || f->height <= 0 || f->width > 8192 || f->height > 8192) return {};
            bool hardwareDecoded = false;
            if (!PreviewDecoder::makeReadable(f, hardwareDecoded) || stopped()) return {};
            constexpr int W = BrowserCard::width, H = BrowserCard::height;
            const double scale = std::min<double>(double(W)/f->width,double(H)/f->height);
            const int w = std::max<int>(1,int(f->width*scale)), h = std::max<int>(1,int(f->height*scale));
            r.scaler = sws_getContext(f->width,f->height,static_cast<AVPixelFormat>(f->format),w,h,
                                      AV_PIX_FMT_RGBA,SWS_FAST_BILINEAR,nullptr,nullptr,nullptr);
            if (!r.scaler) return {};
            std::vector<uint8_t> rgba(W*H*4+AV_INPUT_BUFFER_PADDING_SIZE,0);
            for (size_t p=3; p<rgba.size(); p+=4) rgba[p]=255;
            uint8_t* out[] = {rgba.data()+4*((H-h)/2*W+(W-w)/2),nullptr,nullptr,nullptr};
            int stride[] = {4*W,0,0,0};
            if (sws_scale(r.scaler,f->data,f->linesize,0,f->height,out,stride) != h) return {};
            rgba.resize(W*H*4);
            if (info) {
                info->hardwareDecoded = hardwareDecoded;
                info->width = f->width;
                info->height = f->height;
                if (r.format->duration > 0) info->duration = double(r.format->duration)/AV_TIME_BASE;
            }
            return rgba;
        }
        if (eof) break;
    }
    return {};
}
} // namespace

std::vector<uint8_t> decodeBrowserPreview(const PreviewBytes& input, AVIOInterruptCB interrupt, PreviewInfo* info) {
    PreviewDecoder decoder;
    auto rgba = decodeOnce(input, interrupt, info, decoder);
    // 重放同一份受限内存输入，不额外下载，沿用原截止时间。
    if (rgba.empty() && decoder.retrySoftware())
        return decodeOnce(input, interrupt, info, decoder);
    return rgba;
}
} // namespace FluxPlayer
