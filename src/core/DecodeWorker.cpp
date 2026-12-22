#include "FluxPlayer/core/DecodeWorker.h"
#ifdef FLUX_SEEK_PROBE
#include "../../tests/integration/SeekTrace.h"
#include "../../tests/integration/SeekPixels.h"
#endif

#include "FluxPlayer/core/TimeUtils.h"
#include "FluxPlayer/core/ClockController.h"
#include "FluxPlayer/core/AVSync.h"
#include "FluxPlayer/core/QueueManager.h"
#include "FluxPlayer/core/PacketQueue.h"
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/core/PTSNormalizer.h"
#include "FluxPlayer/decoder/Frame.h"
#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/SeekPreroll.h"
#include "HardwarePreroll.h"
#include "HotGop.h"
#include "FluxPlayer/decoder/AudioDecoder.h"
#include "FluxPlayer/audio/AudioOutput.h"
#include "FluxPlayer/core/PlayerState.h"
#include "FluxPlayer/utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

namespace FluxPlayer {

// 音频追赶容差 kAudioCatchupToleranceSec 定义在 core/TimeUtils.h，
// 与 Player 的音频回调侧共用同一阈值。

// During HLS preroll the controller owns recovery. Wait only for a
// serial/generation change, never hold a queue or device lock here.
static bool recoverDamagedSeek(PipelinePorts& pipeline, PacketQueue* packets, int serial, const char* stream) {
    const auto id = pipeline.seekState_.generation();
    if (packets->serial() != serial) return true;
    const auto action = pipeline.seekState_.reportHlsCorruption(id);
    if (action == SeekState::Corruption::NotSeeking) return false;
    if (action == SeekState::Corruption::Exhausted) {
        pipeline.inputReadFailure_.store(AVERROR_INVALIDDATA);
        pipeline.shouldQuit_.store(true);
        return true;
    }
    LOG_WARN(std::string("HLS invalid ") + stream + " during seek: seekId=" + std::to_string(id));
    while (!pipeline.shouldQuit_.load() && packets->serial() == serial &&
           pipeline.seekState_.generation() == id)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return true;
}

DecodeWorker::DecodeWorker(PipelinePorts pipeline, DecodePorts ports, DecodeProgress& progress, StreamKind kind)
    : pipeline_(pipeline), ports_(ports), progress_(progress), kind_(kind) {}

DecodeWorker::~DecodeWorker() {
    // 兜底 join（正常路径已由 joinWorkerThreads 处理）
    if (thread_ && thread_->joinable()) {
        thread_->join();
    }
}

void DecodeWorker::start() {
    thread_ = std::make_unique<std::thread>([this] { run(); });
}

void DecodeWorker::join() {
    if (thread_ && thread_->joinable()) {
        thread_->join();
    }
    thread_.reset();
}

void DecodeWorker::run() {
    if (kind_ == StreamKind::Video) {
        runVideo();
    } else {
        runAudio();
    }
}

// 视频解码循环

void DecodeWorker::runVideo() {
    LOG_INFO("Video decode thread started");

    auto& shouldQuit_ = pipeline_.shouldQuit_;
    auto* videoPktQueue_ = pipeline_.queueManager_->videoPacketQueue();
    auto* videoQueue_ = pipeline_.queueManager_->videoFrameQueue();
    auto* videoDecoder_ = ports_.videoDecoder_.get();
    auto& clockController_ = pipeline_.clockController_;

    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        pipeline_.inputReadFailure_.store(AVERROR(ENOMEM));
        shouldQuit_.store(true);
        return;
    }
    Frame rawFrame;
    int lastSerial = -1;  // 上次处理的 packet serial，变化即 seek/flush 边界
    bool behind = false;
    double decodeLead = 0.0;
    int64_t fastTailUntil = 0;
    bool longPreroll = false;
    double prerollTarget = 0.0;
    HardwarePreroll hardwarePreroll;
    AvcSeekWindow avcWindow;
    HotGop hot;
    uint64_t prerollGeneration = 0;
#ifdef FLUX_SEEK_PROBE
    int64_t firstNs = 0, flushNs = 0, sendNs = 0, receiveNs = 0, waitNs = 0;
    int sent = 0, received = 0, earlyDrops = 0;
    int64_t hardwareNs = 0;
    int consumed = 0, backpressure = 0;
    double keyPTS = -1;
    auto reportProfile = [&](int serial, const char* path) {
        const char* name = av_hwdevice_get_type_name(videoDecoder_->getHWDeviceType());
        // 视频线程墙钟时间；hardwareMs 包含预滚提交和同步，不是纯设备耗时。
        std::printf("SEEK_PROFILE serial=%d path=%s backend=%s target=%.6f keyPTS=%.6f "
                    "flushMs=%.3f packetWaitMs=%.3f hardwareMs=%.3f sendMs=%.3f receiveMs=%.3f "
                    "consumed=%d backpressure=%d earlyDrops=%d\n",
                    serial, path, name ? name : "software", prerollTarget, keyPTS, flushNs / 1e6,
                    waitNs / 1e6, hardwareNs / 1e6, sendNs / 1e6, receiveNs / 1e6,
                    consumed, backpressure, earlyDrops);
    };
#endif

    while (!shouldQuit_.load()) {
        const double rate = ports_.playbackRate_.load();
        // 切回 1x 时先消化已提交到设备的高速音频，避免遗留的时差永久存在。
        if (rate > 1.0) fastTailUntil = steadyNowNs() + 1'000'000'000LL;
        const bool fast = !pipeline_.isLiveStream_ && steadyNowNs() < fastTailUntil &&
            !pipeline_.seekState_.pending() && !pipeline_.clockController_->isDecodingToTarget();
        if (fast && behind) {
            const double clock = clockController_->avSync()->getMasterClock();
            // 在途帧本身有解码延迟。按已观测到的落后量预读，不提前呈现未来帧。
            const int skipped = videoPktQueue_->skipToKeyframe(clock, lastSerial, decodeLead);
            if (skipped > 0) {
                // 同一 serial 内前进到随机访问点，不反复清空帧线程的在途输出。
                // 旧输出仍按 PTS 淘汰；真正的 seek 才在下方按 serial 刷新解码器。
                ports_.droppedFrames_.fetch_add(skipped);
            }
        }
        int serial = lastSerial;
#ifdef FLUX_SEEK_PROBE
        const auto waitStart = steadyNowNs();
#endif
        const bool replay = videoPktQueue_->serial() == lastSerial &&
            (hardwarePreroll.replay(packet) || avcWindow.pop(packet));
        int ret = replay ? 1 : videoPktQueue_->get(packet, true, &serial);
#ifdef FLUX_SEEK_PROBE
        if (firstNs) waitNs += steadyNowNs() - waitStart;
#endif
        if (ret == 0) {
            break;  // abort
        }

        // serial 改变时本线程独占刷新解码器；帧边界已由控制路径发布。
        // 新 serial 同时解除 EOF 停泊，旧引用和凭证不能推进新队列。
        const bool newSerial = serial != lastSerial;
        if (newSerial) {
            hot.cancel();
            hardwarePreroll.reset();
            avcWindow.reset();
#ifdef FLUX_SEEK_PROBE
            firstNs = steadyNowNs();
            sendNs = receiveNs = waitNs = sent = received = 0;
            earlyDrops = 0;
            hardwareNs = consumed = backpressure = 0;
            keyPTS = (packet->flags & AV_PKT_FLAG_KEY) && packet->pts != AV_NOPTS_VALUE
                ? packet->pts * av_q2d(videoDecoder_->timeBase()) : -1;
#endif
            videoDecoder_->flush();
#ifdef FLUX_SEEK_PROBE
            flushNs = steadyNowNs() - firstNs;
#endif
            behind = false;
            lastPrerollPTS_ = -1.0;
            decodeLead = 0.0;
            fastTailUntil = 0;
            if (auto start = pipeline_.seekFirstFrameStartNs_.load())
                LOG_DEBUG("Seek first video packet: pts=" + std::to_string(packet->pts) +
                          ", elapsedMs=" + std::to_string((steadyNowNs() - start) / 1'000'000));
            // 帧代际由控制路径发布，解码线程不能用迟到 serial 覆盖新边界。
            progress_.reportStreamResumed(/*video=*/true);  // 退出 EOF 停泊态，恢复消费
            lastSerial = serial;
            prerollTarget = clockController_->getDecodeTargetPTS();
            prerollGeneration = pipeline_.seekState_.generation();
            // 无重排 HEVC 的短跳也走同一个 VT 会话创建路径，避免按距离切换像素输出。
            longPreroll = rate == 1.0 && !pipeline_.isLiveStream_ && clockController_->isDecodingToTarget() &&
                pipeline_.seekState_.demuxReady() && SeekPreroll::eligible(
                    videoDecoder_->codecParameters(), videoDecoder_->timeBase(), packet, prerollTarget,
                    videoDecoder_->getHWDeviceType() == AV_HWDEVICE_TYPE_VIDEOTOOLBOX ? 0.0 : 1.0);
#ifdef FLUX_SEEK_PROBE
            if (Probe::disablePreroll) longPreroll = false;
#endif
            bool allowHot = longPreroll && videoDecoder_->codecParameters()->width <= 1920 &&
                            videoDecoder_->codecParameters()->height <= 1080;
#ifdef FLUX_SEEK_PROBE
            allowHot = allowHot && !Probe::failNativeSeek && !Probe::forcePacketPipeline;
#endif
            if (allowHot && hot.begin(*videoPktQueue_, *packet, serial, prerollTarget, [&](Frame& frame) {
                outputTag_ = videoQueue_->outputTag(serial);
                sourcePTS_ = frame.getPTS();
                if (shouldQuit_.load() || !enqueueVideoFrame(frame, serial)) return false;
                checkPrebufferComplete();
                return true;
            })) {
                av_packet_unref(packet);
                longPreroll = false;
#ifdef FLUX_SEEK_PROBE
                std::printf("DECODE serial=%d hot-gop=1 target=%.6f\n", serial, prerollTarget);
                reportProfile(serial, "hot-gop");
                firstNs = 0;
#endif
                continue;
            }
        } else if (prerollGeneration != pipeline_.seekState_.generation()) {
            hot.cancel();
#ifdef FLUX_SEEK_PROBE
            firstNs = steadyNowNs();
            flushNs = sendNs = receiveNs = waitNs = hardwareNs = 0;
            sent = received = earlyDrops = consumed = backpressure = 0;
            keyPTS = -1;
            prerollTarget = clockController_->getDecodeTargetPTS();
#endif
            // 包队列内快进不改变 serial，但新的目标不能沿用前一次的丢帧窗口。
            longPreroll = false;
            lastPrerollPTS_ = -1.0;
            prerollGeneration = pipeline_.seekState_.generation();
        } else if (longPreroll && (!clockController_->isDecodingToTarget() || rate != 1.0 ||
                   !packet->data || !SeekPreroll::ordered(*packet))) {
            longPreroll = false;
        }

        if (rate != 1.0) hot.cancel();
        // 重放的压缩包在首次进入时已登记，不能把它们重复追加到 GOP。
        if (!replay) hot.packet(*packet, videoDecoder_->timeBase());
        if (!newSerial && clockController_->isDecodingToTarget() && pipeline_.seekState_.demuxReady() &&
            serial == videoPktQueue_->serial())
            hardwarePreroll.advanceTarget(clockController_->getDecodeTargetPTS());
#ifdef FLUX_SEEK_PROBE
        const auto hardwareStart = firstNs ? steadyNowNs() : 0;
#endif
        // AVC 的重排由硬件路径独立处理，不启用仅适用于无重排 HEVC 的缓存及丢帧逻辑。
        bool startAvc = newSerial && rate == 1.0 && !pipeline_.isLiveStream_ &&
            clockController_->isDecodingToTarget() &&
            (videoPktQueue_->dashPreroll(serial) || pipeline_.seekState_.demuxReady()) &&
            videoDecoder_->isHWAccelActive() && SeekPreroll::avcEligible(videoDecoder_->codecParameters(),
                videoDecoder_->timeBase(), *packet, prerollTarget);
#ifdef FLUX_SEEK_PROBE
        if (Probe::disablePreroll || Probe::disableNativeSeek) startAvc = false;
#endif
        // 已验证分片内的 IDR 可直接提交，不等窗口收齐目标之前的全部压缩包。
        if (!(startAvc && videoPktQueue_->dashPreroll(serial)) &&
            avcWindow.hold(packet, startAvc, videoDecoder_->codecParameters(), videoDecoder_->timeBase(),
                           prerollTarget)) continue;
        const auto native = hardwarePreroll.process(*videoDecoder_, packet, (newSerial && longPreroll) || startAvc,
            clockController_->isDecodingToTarget(), clockController_->getDecodeTargetPTS(), rawFrame);
#ifdef FLUX_SEEK_PROBE
        if (firstNs) {
            hardwareNs += steadyNowNs() - hardwareStart;
            consumed += native != HardwarePreroll::Result::Normal;
        }
#endif
        // 快路径失败时从关键帧交还原解码器，Seek 不覆盖用户的硬解开关。
        if (hardwarePreroll.hasReplay()) {
            longPreroll = false;
            if (!replay) hot.cancel();
        }
        if (native != HardwarePreroll::Result::Normal) {
            av_packet_unref(packet);
            if (native == HardwarePreroll::Result::Consumed) {
                notePrerollProgress(hardwarePreroll.completedPTS(), serial, prerollGeneration);
                continue;
            }
            outputTag_ = videoQueue_->outputTag(serial);
            sourcePTS_ = rawFrame.getPTS();
            hot.output(rawFrame);
            if (!shouldQuit_.load() && videoPktQueue_->serial() == serial && enqueueVideoFrame(rawFrame, serial))
                checkPrebufferComplete();
            rawFrame.unreference();
#ifdef FLUX_SEEK_PROBE
            if (firstNs && !clockController_->isDecodingToTarget()) {
                std::printf("DECODE serial=%d native=1 elapsed=%.2f wait=%.2f ms\n", serial,
                    (steadyNowNs() - firstNs) / 1e6, waitNs / 1e6);
                reportProfile(serial, "native");
                firstNs = 0;
            }
#endif
            continue;
        }
        const bool highThroughput = ports_.videoFrameInterval_ > 0.0 &&
            rate > 1.0 && rate / ports_.videoFrameInterval_ > 120.0;
        const bool preroll = !pipeline_.isLiveStream_ && clockController_->isDecodingToTarget() &&
            pipeline_.seekState_.demuxReady() && videoDecoder_->canSkipDuringSeek(
                packet, clockController_->getDecodeTargetPTS(), ports_.videoFrameInterval_);
        videoDecoder_->setSkipNonReference(preroll ||
            (fast && (highThroughput || behind) && !pipeline_.seekState_.pending()));
        // null 包：drain 解码器后停泊（不退出线程）
        bool isEof = (packet->data == nullptr && packet->size == 0);

        bool retryPacket;
        bool decoderEof = false;
        do {
#ifdef FLUX_SEEK_PROBE
        const auto sendStart = steadyNowNs();
#endif
        videoDecoder_->sendPacket(isEof ? nullptr : packet);
#ifdef FLUX_SEEK_PROBE
        if (firstNs) { sendNs += steadyNowNs() - sendStart; ++sent; }
#endif
        const int sendResult = videoDecoder_->lastResult();
        retryPacket = sendResult == AVERROR(EAGAIN);
#ifdef FLUX_SEEK_PROBE
        if (firstNs && retryPacket) ++backpressure;
#endif
        if (sendResult < 0 && !retryPacket && sendResult != AVERROR_EOF) {
            // 普通坏包由解码器记录并跳过，保留硬件连续失败降级策略；drain 失败必须报错。
            if (isEof) {
                pipeline_.inputReadFailure_.store(sendResult);
                shouldQuit_.store(true);
            }
            break;
        }
        bool receivedFrame = false;

        // EAGAIN 时保留原包，取尽输出后重发；flush/stop 使其失效。
        while (!shouldQuit_.load()) {
            outputTag_ = videoQueue_->outputTag(serial);
#ifdef FLUX_SEEK_PROBE
            const auto receiveStart = steadyNowNs();
#endif
            const bool gotFrame = videoDecoder_->receiveFrame(rawFrame);
#ifdef FLUX_SEEK_PROBE
            if (firstNs) { receiveNs += steadyNowNs() - receiveStart; received += gotFrame; }
#endif
            if (!gotFrame) {
                const int result = videoDecoder_->lastResult();
                if (!isEof && result == AVERROR_INVALIDDATA &&
                    recoverDamagedSeek(pipeline_, videoPktQueue_, serial, "video")) {
                    retryPacket = false;
                    break;
                }
                decoderEof = result == AVERROR_EOF;
                if (result != AVERROR(EAGAIN) && !decoderEof) {
                    pipeline_.inputReadFailure_.store(result);
                    shouldQuit_.store(true);
                }
                break;
            }
            receivedFrame = true;
            if (hardwarePreroll.alreadyDelivered(rawFrame.getAVFrame()->best_effort_timestamp)) {
                rawFrame.unreference();
                continue;
            }
            // stop/flush 后不再归一化或入队，避免停止时才出现“首帧/预缓冲完成”。
            if (shouldQuit_.load() || videoPktQueue_->serial() != serial) {
                rawFrame.unreference();
                break;
            }
            // FFmpeg/D3D11VA 和软解均保留完整参考链，只提前归还已经解出的旧 surface。
            // 正常送包成功后不再额外轮询一次空输出；EAGAIN 重发和 EOF 排空必须取尽。
            if (longPreroll && clockController_->isDecodingToTarget() &&
                SeekPreroll::discardOutput(rawFrame.getPTS(), rawFrame.isPTSEstimated(),
                                           prerollTarget, lastPrerollPTS_)) {
                rawFrame.unreference();
#ifdef FLUX_SEEK_PROBE
                ++earlyDrops;
#endif
                if (!retryPacket && !isEof) break;
                continue;
            }
            // 在归一化与显示格式准备前丢弃旧输出；压缩包已完整送入解码器，保留 GOP 参考关系。
            sourcePTS_ = rawFrame.getPTS();
            if (dropLiveFrame(sourcePTS_)) {
                rawFrame.unreference();
                continue;
            }
            if (!normalizeVideoPTS(rawFrame)) {
                continue;  // 无效帧已在 normalize 内丢弃
            }
            if (fast && !pipeline_.seekState_.pending() && !rawFrame.isPTSEstimated()) {
                const double lag = clockController_->avSync()->getMasterClock() - rawFrame.getPTS();
                behind = lag > (behind ? 0.05 : 0.15);
                decodeLead = std::clamp(lag, 0.0, std::min(1.2, 0.25 * rate));
                // keepLast 保留的已显示画面不算候选，不能因此一直丢弃新画面。
                if (behind && videoQueue_->numReadable() > 0) {
                    ports_.droppedFrames_.fetch_add(1);
                    rawFrame.unreference();
                    continue;
                }
            } else {
                behind = false;
            }
            hot.output(rawFrame);
            if (!enqueueVideoFrame(rawFrame, serial)) {
                // 停止或 serial 改变时退出取帧循环；直播丢弃则继续取尽输出，避免下一包因 EAGAIN 未被接收。
                rawFrame.unreference();
                if (shouldQuit_.load() || videoPktQueue_->serial() != serial) break;
                continue;
            }
            checkPrebufferComplete();
#ifdef FLUX_SEEK_PROBE
            if (firstNs && !clockController_->isDecodingToTarget()) {
                std::printf("PREROLL_FFMPEG serial=%d earlyDrops=%d\n", serial, earlyDrops);
                reportProfile(serial, "ffmpeg");
                std::printf("DECODE serial=%d packets=%d frames=%d elapsed=%.2f flush=%.2f send=%.2f receive=%.2f wait=%.2f ms\n",
                    serial, sent, received, (steadyNowNs() - firstNs) / 1e6, flushNs / 1e6,
                    sendNs / 1e6, receiveNs / 1e6, waitNs / 1e6);
                firstNs = 0;
            }
#endif
        }

        if (!shouldQuit_.load() && videoPktQueue_->serial() == serial &&
            ((retryPacket && !receivedFrame && !decoderEof) ||
             (isEof && !retryPacket && !decoderEof))) {
            // send/receive 不能同时 EAGAIN；已接受 drain 后也不能请求新包。
            pipeline_.inputReadFailure_.store(AVERROR(EIO));
            shouldQuit_.store(true);
        }
        } while (retryPacket && !decoderEof && !shouldQuit_.load() && videoPktQueue_->serial() == serial);
        av_packet_unref(packet);

        if (isEof && decoderEof) {
            // 只有 receive 明确返回 EOF 才发布 drained，不以空包本身作依据。
            // 阻塞在空队列上等待 seek 唤醒（新 serial 的包到达）或 abort（shouldQuit_/stop）。
            // 这样 EOF 后 seek 恢复时本线程仍存活，能消费 demux 恢复读取的新包。
            std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
            if (videoPktQueue_->serial() == serial) progress_.reportStreamDrained(true, true);
        }
    }

    av_packet_free(&packet);
    progress_.reportStreamDrained(true, true);
    LOG_INFO("Video decode thread stopped");
}

// 音频解码循环

void DecodeWorker::runAudio() {
    LOG_INFO("Audio decode thread started");

    auto& shouldQuit_ = pipeline_.shouldQuit_;
    auto* audioPktQueue_ = pipeline_.queueManager_->audioPacketQueue();
    auto* audioQueue_ = pipeline_.queueManager_->audioFrameQueue();
    auto& audioDecoder_ = ports_.audioDecoder_;
    auto& clockController_ = pipeline_.clockController_;

    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        pipeline_.inputReadFailure_.store(AVERROR(ENOMEM));
        shouldQuit_.store(true);
        return;
    }
    Frame rawFrame;
    int lastSerial = -1;
    int invalidPackets = 0;
    while (!shouldQuit_.load()) {
        int serial = lastSerial;
        int ret = audioPktQueue_->get(packet, /*block=*/true, &serial);
        if (ret == 0) {
            break;  // abort
        }

        if (serial != lastSerial) {
            audioDecoder_->flush();
            invalidPackets = 0;
            tempo_.reset();
            // 帧队列已由控制路径清空，残留消费偏移按凭证身份失效。
            progress_.reportStreamDrained(false, false);  // 退出 EOF 停泊态，恢复消费
            lastSerial = serial;
        }

        bool isEof = (packet->data == nullptr && packet->size == 0);

        bool retryPacket;
        bool decoderEof = false;
        do {
        audioDecoder_->sendPacket(isEof ? nullptr : packet);
        const int sendResult = audioDecoder_->lastResult();
        retryPacket = sendResult == AVERROR(EAGAIN);
        if (!isEof && sendResult == AVERROR_INVALIDDATA) {
            if (++invalidPackets == 3) recoverDamagedSeek(pipeline_, audioPktQueue_, serial, "audio");
        } else if (!retryPacket) {
            invalidPackets = 0;
        }
        if (sendResult < 0 && !retryPacket && sendResult != AVERROR_EOF) {
            if (isEof) {
                pipeline_.inputReadFailure_.store(sendResult);
                shouldQuit_.store(true);
            }
            break;
        }
        bool receivedFrame = false;

        while (!shouldQuit_.load()) {
            outputTag_ = audioQueue_->outputTag(serial);
            if (!audioDecoder_->receiveFrame(rawFrame)) {
                const int result = audioDecoder_->lastResult();
                if (!isEof && result == AVERROR_INVALIDDATA && recoverDamagedSeek(pipeline_, audioPktQueue_, serial, "audio")) {
                    retryPacket = false;
                    break;
                }
                decoderEof = result == AVERROR_EOF;
                if (result != AVERROR(EAGAIN) && !decoderEof) {
                    pipeline_.inputReadFailure_.store(result);
                    shouldQuit_.store(true);
                }
                break;
            }
            receivedFrame = true;
            if (shouldQuit_.load() || audioPktQueue_->serial() != serial) {
                rawFrame.unreference();
                break;
            }
            AVFrame* avFrame = rawFrame.getAVFrame();
            if (!avFrame || avFrame->nb_samples <= 0) {
                LOG_WARN("Received invalid audio frame, nb_samples: " +
                         std::to_string(avFrame ? avFrame->nb_samples : 0));
                rawFrame.unreference();
                continue;
            }
            // 音频按相同预算跳过旧解码输出，避免无意义的重采样、格式转换和入队。
            sourcePTS_ = rawFrame.getPTS();
            if (dropLiveFrame(sourcePTS_)) {
                rawFrame.unreference();
                continue;
            }
            if (!normalizeAudioPTS(rawFrame)) {
                continue;  // 无效帧已在 normalize 内丢弃
            }
            auto request = pipeline_.seekState_.snapshot([](SeekState::Snapshot&){});
            if (!request.demuxReady) {
                // 免 Flush 路径在同一临界区内 begin + markDemuxReady，不能丢掉在途 PCM。
                std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
                request = pipeline_.seekState_.snapshot([](SeekState::Snapshot&){});
            }
            if (!enqueueAudioFrame(rawFrame, serial, request.generation, request.demuxReady)) {
                rawFrame.unreference();
                if (shouldQuit_.load() || audioPktQueue_->serial() != serial) break;
                continue;
            }
            rawFrame.unreference();
            checkPrebufferComplete();
        }

        if (!shouldQuit_.load() && audioPktQueue_->serial() == serial &&
            ((retryPacket && !receivedFrame && !decoderEof) ||
             (isEof && !retryPacket && !decoderEof))) {
            pipeline_.inputReadFailure_.store(AVERROR(EIO));
            shouldQuit_.store(true);
        }
        } while (retryPacket && !decoderEof && !shouldQuit_.load() && audioPktQueue_->serial() == serial);
        av_packet_unref(packet);

        if (isEof && decoderEof) {
            const auto request = pipeline_.seekState_.snapshot([](SeekState::Snapshot&){});
            tempo_.finish([&](Frame& frame) {
                return submitAudio(frame, serial, request.generation, request.demuxReady);
            });
            // 确认 receive EOF 后停泊，等待 Seek 的新 serial 或 abort。
            std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
            if (audioPktQueue_->serial() == serial) progress_.reportStreamDrained(false, true);
        }
    }

    av_packet_free(&packet);
    progress_.reportStreamDrained(false, true);
    LOG_INFO("Audio decode thread stopped");
}

// 辅助方法（从 Player 迁移）

bool DecodeWorker::dropLiveFrame(double sourcePTS) {
    // 起播预缓冲先建立真实时间轴；否则有效首帧被追赶丢弃，无 PTS 帧又无法估算，
    // 两路 normalizer 与视频预缓冲会一直等不到启动条件。点播不启用追赶。
    if (!pipeline_.isLiveStream_ || pipeline_.prebuffering_.load()) return false;
    // 缺失时间戳不代表追赶结束，也不能用它输出“恢复”汇总日志。
    if (!std::isfinite(sourcePTS) || sourcePTS <= -1e15 || sourcePTS >= 1e15) return false;
    auto& tracker = kind_ == StreamKind::Video
        ? pipeline_.liveVideoLatency_ : pipeline_.liveAudioLatency_;
    if (tracker.shouldDrop(sourcePTS)) {
        ++liveDropped_;
        if (kind_ == StreamKind::Video) ports_.droppedFrames_.fetch_add(1);
        return true;
    }
    if (liveDropped_ > 0) {
        LOG_INFO("Live catch-up: " + std::string(kind_ == StreamKind::Video ? "video" : "audio") +
                 " skipped " + std::to_string(liveDropped_) +
                 " decoded frames, source PTS=" + std::to_string(sourcePTS));
        liveDropped_ = 0;
    }
    return false;
}

void DecodeWorker::checkPrebufferComplete() {
    auto& prebuffering_ = pipeline_.prebuffering_;
    if (!prebuffering_.load()) {
        return;
    }

    // 有视频时仅视频生产者完成预缓冲；纯音频时由音频生产者完成。
    // 避免两线程重复重置时钟，且必须在解除渲染/音频门控前发布新时钟基准。
    if (pipeline_.shouldQuit_.load()) {
        return;
    }
    const bool videoFirst = ports_.hasVideoStream_ && kind_ == StreamKind::Video;
    if (!videoFirst) {
        // 音频生产者：纯音频流直接完成；有视频流时正常不参与，
        // 但视频长期产不出帧（硬件解码持续失败/坏流/超长 GOP）时不能在等，
        // 否则 prebuffering 永远不解除，AClock 恒为 0。累计够阈值后单独完成。
        if (ports_.hasVideoStream_ &&
            ++audioFramesWhileWaitingVideo_ < kAudioPrebufferFallbackFrames) {
            return;
        }
    }
    auto* queue = videoFirst
        ? pipeline_.queueManager_->videoFrameQueue()
        : pipeline_.queueManager_->audioFrameQueue();
    const size_t buffered = queue ? queue->size() : 0;
    const size_t threshold = pipeline_.isLiveStream_ ? 2 : 5;
    if (buffered >= threshold) {
        if (pipeline_.clockController_) pipeline_.clockController_->avSync()->resetExternalClock();
        prebuffering_.store(false, std::memory_order_release);
        if (!videoFirst && ports_.hasVideoStream_) {
            LOG_WARN("Prebuffering completed by audio: video produced no frame while waiting ("
                     + std::to_string(audioFramesWhileWaitingVideo_) + " audio frames)");
        } else {
            LOG_INFO("Prebuffering complete (" + std::to_string(buffered) + " frames buffered)");
        }
    }
}

bool DecodeWorker::normalizeVideoPTS(Frame& rawFrame) {
    if (!pipeline_.isLiveStream_) {
        return true;
    }

    // 组合状态（首帧记录 + 统一基准 + 回绕 + 估算）集中在 PTSNormalizer 内以 mutex 保护，
    // video/audio 两个 decode 线程共用，避免拆线程后多个 atomic 拼接状态竞态。
    PTSNormalizer::Result r = ports_.ptsNormalizer_->normalizeVideo(rawFrame.getPTS(), ports_.videoFrameInterval_);
    if (r.drop) {
        rawFrame.unreference();
        return false;
    }
    rawFrame.setPTS(r.pts);
    rawFrame.setPTSEstimated(r.estimated);
    return true;
}

bool DecodeWorker::normalizeAudioPTS(Frame& rawFrame) {
    if (!pipeline_.isLiveStream_) {
        return true;
    }

    AVFrame* avFrame = rawFrame.getAVFrame();
    // 音频帧间隔由采样率与样本数计算，用于无效/估算帧
    double audioFrameInterval = (ports_.audioSampleRate_ > 0 && avFrame && avFrame->nb_samples > 0)
        ? static_cast<double>(avFrame->nb_samples) / static_cast<double>(ports_.audioSampleRate_)
        : 0.02;  // 默认 20ms

    PTSNormalizer::Result r = ports_.ptsNormalizer_->normalizeAudio(rawFrame.getPTS(), audioFrameInterval);
    if (r.drop) {
        rawFrame.unreference();
        return false;
    }
    rawFrame.setPTS(r.pts);
    rawFrame.setPTSEstimated(r.estimated);
    return true;
}

bool DecodeWorker::submitPreparedFrame(Frame& frame, FrameQueue* queue, PacketQueue* packets, FrameQueue::Tag tag) {
    for (;;) {
        if (pipeline_.shouldQuit_.load() || packets->serial() != tag.serial || dropLiveFrame(sourcePTS_)) {
            frame.unreference();
            return false;
        }
        const auto result = queue->trySubmit(frame, tag);
        if (result == FrameQueue::SubmitResult::Committed) return true;
        if (result != FrameQueue::SubmitResult::Full) {
            frame.unreference();
            return false;
        }
        queue->waitForSpace(tag);
    }
}

void DecodeWorker::notePrerollProgress(double pts, int serial, uint64_t generation) {
    // 推测解码不应替尚未通过音轨校验的候选延长 Seek 超时。
    if (pipeline_.queueManager_->videoPacketQueue()->dashPreroll(serial)) return;
    // 同一代只按实际解码进度续期，且最多增加一个窗口。停滞、回放和重复帧不续期。
    if (!std::isfinite(pts) || pts < 0 || pts < lastPrerollPTS_ + 0.5) return;
    const auto started = pipeline_.seekFirstFrameStartNs_.load();
    if (!started || steadyNowNs() - started >= progress_.seekTimeoutSeconds() * 1e9) return;
    std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
    if (pipeline_.queueManager_->videoPacketQueue()->serial() == serial &&
        pipeline_.seekState_.generation() == generation && pipeline_.clockController_->isDecodingToTarget()) {
        lastPrerollPTS_ = pts;
        pipeline_.clockController_->resetSeekTimer();
    }
}

bool DecodeWorker::enqueueVideoFrame(Frame& rawFrame, int serial) {
    auto* videoPktQueue_ = pipeline_.queueManager_->videoPacketQueue();
    auto* videoQueue_ = pipeline_.queueManager_->videoFrameQueue();
    auto& videoDecoder_ = ports_.videoDecoder_;
    auto& clockController_ = pipeline_.clockController_;

    double framePTS = rawFrame.getPTS();

    if (videoPktQueue_ && videoPktQueue_->dashPreroll(serial)) {
        if (SeekPreroll::beforeTarget(framePTS, clockController_->getDecodeTargetPTS())) {
            rawFrame.unreference();
            return true;
        }
#ifdef FLUX_SEEK_PROBE
        const auto holdStart = steadyNowNs();
#endif
        videoPktQueue_->waitDashCommit(serial);
#ifdef FLUX_SEEK_PROBE
        std::printf("DASH_FRAME serial=%d pts=%.6f holdMs=%.2f\n", serial, framePTS,
                    (steadyNowNs() - holdStart) / 1e6);
#endif
        if (videoPktQueue_->isAbort()) return false;
    }

    // 丢弃 seek/flush 之前的陈旧帧：该帧所属 packet 的 serial 与队列当前 serial 不一致，
    // 说明 restartDashMerger/seek 已 flush（serial++），此帧来自旧位置。若放行，倒退 seek 时
    // 其 PTS（远大于新目标）会被下面的精确跳转逻辑误判为「到达目标/落点偏移」，把 AV 时钟
    // 拉回旧位置、解冻后渲染旧画面 —— 进度条跳回旧位置、迟迟不更新。serial 是区分新旧帧的
    // 唯一可靠依据（PTS 无法区分「旧的靠后帧」与「新的合法靠后帧」）。
    if (videoPktQueue_ && serial != videoPktQueue_->serial()) {
        rawFrame.unreference();
        return true;
    }

    // seek 已发布但 Demuxer 尚未完成重定位时，任何解码输出都属于旧 read/decoder 残留。
    // 即使 serial 防线因极端调度未拦住，也不能让它进入新 frame queue 或完成视频对齐。
    auto request = pipeline_.seekState_.snapshot([](SeekState::Snapshot&){});
    if (!request.demuxReady) {
        // 与控制线程完成发布串行化；连续前向定位不换 serial，也不丢在途输出。
        std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
        if (videoPktQueue_ && serial != videoPktQueue_->serial()) {
            rawFrame.unreference();
            return true;
        }
        request = pipeline_.seekState_.snapshot([](SeekState::Snapshot&){});
    }
    if (!request.demuxReady && !request.videoReady) {
        rawFrame.unreference();
        return true;
    }

    // 精确跳转处理：先决定是否保留，真正提交成功后才发布对齐。
    bool alignVideo = false;
    bool rebaseVideo = false;
    if (clockController_->isDecodingToTarget()) {
        const double targetPTS = clockController_->getDecodeTargetPTS();
        if (SeekPreroll::beforeTarget(framePTS, targetPTS)) {
            notePrerollProgress(framePTS, serial, request.generation);
            rawFrame.unreference();
            return true;
        } else {
            alignVideo = true;
            rebaseVideo = framePTS - targetPTS > 1.0;
        }
    }

    // 强制入队 PTS 单调递增：硬件解码/容器时间戳偶尔可能吐出回退 PTS，
    // 高倍速下会直接把 VClock 拉回旧位置，表现为画面和进度突然倒退后卡住。
    // seek/flush 时 lastEnqueuedVideoPTS_ 会随 serial 变化清零，因此这里可覆盖本地文件和实时流。
    if (std::isfinite(framePTS)) {
        double lastEnq = ports_.lastEnqueuedVideoPTS_.load();
        if (lastEnq > 0.0 && framePTS < lastEnq + 0.001) {
            framePTS = lastEnq + 0.001;
            rawFrame.setPTS(framePTS);
        }
        ports_.lastEnqueuedVideoPTS_.store(framePTS);
    }

    // 转换仅访问私有帧，代际在取解码输出前捕获；提交成功才发布首帧。
#ifdef FLUX_SEEK_PROBE
    const bool pixelsChecked = alignVideo && Probe::checkSeekPixels && Probe::seekPixels(*rawFrame.getAVFrame(), framePTS);
#endif
    preparedFrame_.unreference();
    if (!videoDecoder_->prepareFrame(rawFrame.getAVFrame(), preparedFrame_)) {
        preparedFrame_.unreference();
        return false;
    }
    preparedFrame_.setPTS(framePTS);
    preparedFrame_.setPTSEstimated(rawFrame.isPTSEstimated());
    if (!submitPreparedFrame(preparedFrame_, videoQueue_, videoPktQueue_, outputTag_)) return false;
    {
        // Seek 控制路径持同一锁发布新边界；迟到提交不得完成新 Seek。
        std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
        if (videoPktQueue_->serial() != serial) return false;
        if (alignVideo) {
            if (!progress_.markSeekVideoAligned(request.generation, framePTS)) return false;
            if (rebaseVideo) {
                clockController_->avSync()->seekTo(framePTS);
                pipeline_.currentAudioFramePTS_.store(framePTS);
                pipeline_.samplesPlayedInFrame_.store(0);
            }
#ifdef FLUX_SEEK_PROBE
            if (auto* s = Probe::current; s && !s->t3) {
                s->t3 = steadyNowNs();
                s->queued = framePTS;
                s->pixelsChecked = pixelsChecked;
                s->serial = serial;
                s->epoch = outputTag_.epoch;
            }
#endif
            if (auto start = pipeline_.seekFirstFrameStartNs_.load())
                LOG_DEBUG("Seek video enqueued: pts=" + std::to_string(framePTS) +
                          ", elapsedMs=" + std::to_string((steadyNowNs() - start) / 1'000'000));
            clockController_->finishSeekToTarget();
        }
        if (!ports_.firstFrameSignaled_.load()) ports_.firstFrameSerial_.store(serial);
    }
    rawFrame.unreference();
    return true;
}

bool DecodeWorker::enqueueAudioFrame(Frame& rawFrame, int serial, uint64_t requestId,
                                     bool demuxReady) {
    auto* audioPktQueue_ = pipeline_.queueManager_->audioPacketQueue();
    auto& audioDecoder_ = ports_.audioDecoder_;
    auto& clockController_ = pipeline_.clockController_;

    double audioPTS = rawFrame.getPTS();
    AVFrame* avFrame = rawFrame.getAVFrame();

    // 必须先排除 seek/flush 之前的陈旧帧，再用 PTS 判断是否完成变速追赶。
    // 陈旧帧可能来自完全不同的播放位置；如果它的 PTS 恰好大于追赶目标，
    // 提前参与判断会错误清除 audioCatchupTargetPTS_，让后续真正落后的音频重新入队。
    if (audioPktQueue_ && serial != audioPktQueue_->serial()) {
        rawFrame.unreference();
        return true;
    }

    // 变速切换后的粗粒度追赶。
    // audio frame 队列已在切速时 flush，但 packet 队列里还可能有旧速率下
    // 预读出来的压缩包；这些包解码后 PTS 仍早于当前播放位置。
    // 如果把它们继续转成 S16 并入队，音频回调会被迫一帧帧跳过，日志和延迟都会变差。
    // 因此这里在入队前直接丢弃目标 PTS 之前的完整音频帧，让解码线程快速追到当前位置。
    double catchupTarget = ports_.audioCatchupTargetPTS_.load();
    if (catchupTarget >= 0.0 && std::isfinite(audioPTS)) {
        double frameDuration = (ports_.audioSampleRate_ > 0 && avFrame && avFrame->nb_samples > 0)
            ? static_cast<double>(avFrame->nb_samples) / ports_.audioSampleRate_
            : 0.0;
        // 整帧都落在追赶目标之前：无需做格式转换，直接丢弃，继续解下一帧。
        if (audioPTS + frameDuration < catchupTarget - kAudioCatchupToleranceSec) {
            rawFrame.unreference();
            return true;
        }
        // 当前帧已经到达目标附近，清除追赶任务。后面会按普通路径转换并入队，
        // 音频回调若还需要跳过帧内的几十毫秒，会用 pendingAudioOffset_ 做细粒度处理。
        if (audioPTS >= catchupTarget - kAudioCatchupToleranceSec) {
            ports_.audioCatchupTargetPTS_.store(-1.0);
            // 日志节流：用真实时钟，避免高倍速时刷屏
            static auto lastLogTime = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastLogTime).count() >= 1000) {
                LOG_INFO("Audio catch-up reached target=" + std::to_string(catchupTarget) +
                         "s at PTS=" + std::to_string(audioPTS) + "s");
                lastLogTime = now;
            }
        }
    }

    // 音频 seek 门控必须独立于 decodingToTarget：视频通常先到目标并清除共享标志，
    // 音频仍可能落后数秒。Demuxer 未完成重定位前的所有输出都是旧残留，直接丢弃。
    if (!demuxReady && progress_.isAudioGatedForSeek()) {
        rawFrame.unreference();
        return true;
    }
    const bool alignAudio = demuxReady && progress_.isAudioGatedForSeek() && !pipeline_.seekState_.audioPrerolled();
    const double target = clockController_->getDecodeTargetPTS();
    if (alignAudio && SeekCoordinator::audioTrimSamples(audioPTS, target, avFrame->sample_rate,
                                                       avFrame->nb_samples) == avFrame->nb_samples) {
        rawFrame.unreference();
        return true;
    }

    // 转换和队列槽位分离，flush 时私有输出保持有效，但过期提交会被拒绝。
    preparedFrame_.unreference();
    if (!audioDecoder_->convertToS16(avFrame, preparedFrame_)) {
        preparedFrame_.unreference();
        LOG_WARN("Failed to convert audio frame to S16 format");
        return false;
    }
    if (alignAudio) {
        auto* pcm = preparedFrame_.getAVFrame();
        const int trim = SeekCoordinator::audioTrimSamples(audioPTS, target, pcm->sample_rate, pcm->nb_samples);
        if (trim >= pcm->nb_samples) return true;
        if (trim > 0) {
            const size_t stride = sizeof(int16_t) * preparedFrame_.getChannels();
            pcm->nb_samples -= trim;
            std::memmove(pcm->data[0], pcm->data[0] + trim * stride, pcm->nb_samples * stride);
            audioPTS += static_cast<double>(trim) / pcm->sample_rate;
        }
    }
    preparedFrame_.setPTS(audioPTS);
    preparedFrame_.setPTSEstimated(rawFrame.isPTSEstimated());
    preparedFrame_.setType(FrameType::AUDIO);
    bool rejected = false;
    const bool ok = tempo_.push(preparedFrame_, ports_.playbackRate_.load(), [&](Frame& frame) {
        rejected = !submitAudio(frame, serial, requestId, alignAudio);
        return !rejected;
    });
    // 区分 seek / 停止导致的过期提交与滤镜失败，避免无声地耗尽音频队列。
    if (!ok && !rejected && audioPktQueue_->serial() == serial && !pipeline_.shouldQuit_.load()) {
        LOG_ERROR("Audio tempo processing failed");
        pipeline_.inputReadFailure_.store(AVERROR(EIO));
        pipeline_.shouldQuit_.store(true);
    }
    return ok;
}

bool DecodeWorker::submitAudio(Frame& pcm, int serial, uint64_t requestId, bool align) {
    const double audioPTS = pcm.getPTS();
    auto* audioPktQueue_ = pipeline_.queueManager_->audioPacketQueue();
    if (!submitPreparedFrame(pcm, pipeline_.queueManager_->audioFrameQueue(), audioPktQueue_, outputTag_)) return false;
    if (align) {
        std::lock_guard<std::mutex> lock(pipeline_.audioCallbackMutex_);
        if (audioPktQueue_->serial() != serial || pipeline_.seekState_.generation() != requestId) return false;
        if (!progress_.isAudioGatedForSeek()) return true;
        const bool qualityInstall = pipeline_.seekState_.audioAligned();
        if (qualityInstall || pipeline_.seekState_.markAudioPrerolled(requestId)) {
            // 仅发布首个有效 PCM，主线程在交换目标画面之后才允许设备消费。
            pipeline_.currentAudioFramePTS_.store(audioPTS);
            pipeline_.samplesPlayedInFrame_.store(0);
            ports_.allowAudioClockRebase_.store(true, std::memory_order_release);
            if (qualityInstall) {
                // 画质安装使用独立的设备门控，不等待不存在的 Seek 呈现事件。
                pipeline_.clockController_->avSync()->updateAudioClock(audioPTS);
                progress_.releaseAudioSeekGateLocked();
            }
#ifdef FLUX_SEEK_PROBE
            else if (Probe::current) Probe::current->preroll = steadyNowNs();
#endif
        }
    }
    return true;
}

} // namespace FluxPlayer
