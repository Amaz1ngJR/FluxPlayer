// P5：同一素材、同一播放路径，对比不录制、同步录像和受控慢写。见 RecordProbe.md。
#include "FluxPlayer/core/Player.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/HardwareInfo.h"
#include "RecordMetrics.h"

extern "C" {
#include <libavformat/avformat.h>
}

#include <charconv>
#include <cstdio>
#include <string_view>

namespace {
namespace Metrics = FluxPlayer::RecordMetrics;

bool parsePositive(std::string_view text, int maxValue, int& value) {
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value > 0 && value <= maxValue;
}

// 仅有容器头或仅有一条轨道不算有效对照；完整解码另用 ffmpeg 验证。
bool hasBothTracks(const std::string& path) {
    AVFormatContext* input = nullptr;
    if (avformat_open_input(&input, path.c_str(), nullptr, nullptr) < 0) return false;
    AVPacket* packet = av_packet_alloc();
    bool video = false, audio = false;
    while (packet && !(video && audio) && av_read_frame(input, packet) >= 0) {
        const auto type = input->streams[packet->stream_index]->codecpar->codec_type;
        video |= packet->size > 0 && type == AVMEDIA_TYPE_VIDEO;
        audio |= packet->size > 0 && type == AVMEDIA_TYPE_AUDIO;
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    avformat_close_input(&input);
    return video && audio;
}
} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 3 ? argv[3] : "normal";
    int seconds = 0;
    Metrics::shortBudget = mode == "slow";
    Metrics::failWrite = mode == "fail";
    Metrics::stopTest = mode == "stop";
    const bool slow = Metrics::shortBudget || mode == "full-slow";
    if (slow) Metrics::delayMs = 25;
    Metrics::live = mode == "live-pause";
    Metrics::pauseTest = Metrics::live || mode == "vod-pause";
    if (argc < 3 || argc > 5 || !parsePositive(argv[2], 3600, seconds) ||
        (!Metrics::pauseTest && !Metrics::stopTest && !Metrics::failWrite && !slow && mode != "normal" && mode != "none") ||
        (argc == 5 && (!slow || !parsePositive(argv[4], 500, Metrics::delayMs)))) {
        std::fprintf(stderr, "usage: %s <media> <seconds> [none|normal|live-pause|vod-pause|stop|fail|slow|full-slow [delay-ms]]\n", argv[0]);
        return 64;
    }
    bool notified = false, stopped = false;
    const auto& root = Metrics::root();
    if (FluxPlayer::Config::getAppDataDir() != root) {
        std::fprintf(stderr, "PROBE result=fail reason=config-not-isolated\n");
        return 1;
    }
    if (mode != "none") Metrics::output = root + "/capture.mp4";
    std::printf("PROBE mode=%s seconds=%d delay_ms=%d root=%s\n", mode.c_str(), seconds,
                Metrics::delayMs, root.c_str());
    std::fflush(stdout);
    {
        FluxPlayer::Window window(640, 360, "RecordProbe");
        if (!window.init()) {
            std::printf("PROBE result=fail reason=window-init\n");
            return 3;
        }
        FluxPlayer::Player player;
        player.setErrorCallback([&](const std::string&) { notified = true; });
        if (!player.open(argv[1], &window)) {
            std::printf("PROBE result=fail reason=open\n");
            return 2;
        }
        window.setKeyCallback({}); // Do not accept accidental keyboard seeks in timed runs.
        FluxPlayer::HardwareInfo::startBenchmarkAsync();
        player.play();
        Metrics::start = Metrics::Clock::now();
        Metrics::deadline = Metrics::start + std::chrono::seconds(seconds);
        Metrics::nextSample = Metrics::start + std::chrono::milliseconds(500);
        if (Metrics::pauseTest) {
            player.setRenderCallback([&player, stage = 0, reads = 0u, writes = 0u]() mutable {
                const auto t = Metrics::Clock::now() - Metrics::start;
                if (stage == 0 && t >= std::chrono::seconds(1)) {
                    player.pause();
                    ++stage;
                } else if (stage == 1 && player.isPaused() && t >= std::chrono::milliseconds(1500)) {
                    Metrics::paused = true;
                    reads = Metrics::readCount.load();
                    writes = Metrics::writeCount.load();
                    ++stage;
                } else if (stage == 2 && player.isPaused() && t >= std::chrono::seconds(3)) {
                    Metrics::pausedReads = Metrics::readCount.load() - reads;
                    Metrics::pausedWrites = Metrics::writeCount.load() - writes;
                    player.resume();
                    ++stage;
                } else if (stage == 3 && player.isPlaying() && t >= std::chrono::seconds(5)) {
                    Metrics::resumed = Metrics::readCount.load() > reads + Metrics::pausedReads;
                }
            });
        }
        if (Metrics::stopTest) {
            player.setRenderCallback([&player, &stopped, sent = false]() mutable {
                if (!sent && Metrics::writeCount.load() >= 50) {
                    player.stopVideoRecording();
                    sent = true;
                }
                if (sent && !player.isVideoRecording() && Metrics::readCount.load() > Metrics::writeCount.load() + 30)
                    stopped = true;
            });
        }
        player.run();
        player.close();
    } // 等待 demux 退出并封口后再检查文件及汇总样本。

    const auto writes = Metrics::writes.summarize();
    const auto reads = Metrics::intervals.summarize();
    std::printf("PROBE write %s\n", WriteLatency::format(writes).c_str());
    std::printf("PROBE read_gap %s\n", WriteLatency::format(reads).c_str());
    std::printf("PROBE samples=%zu video_min=%d audio_min=%d video_empty=%zu audio_empty=%zu "
                "underruns=%d drops=%d read_span_ms=%.1f\n",
                Metrics::samples, Metrics::videoMin, Metrics::audioMin, Metrics::videoEmpty,
                Metrics::audioEmpty, Metrics::underruns, Metrics::drops,
                std::chrono::duration<double, std::milli>(Metrics::last - Metrics::first).count());
    const bool recordingOk = mode == "none" ? writes.count == 0 && !Metrics::closed
        : Metrics::closed && writes.count > 0 && hasBothTracks(Metrics::output);
    std::printf("PROBE overloaded=%d\n", Metrics::overloaded.load());
    std::printf("PROBE paused=%d reads=%u writes=%u resumed=%d edge_key=%d\n", Metrics::paused,
                Metrics::pausedReads, Metrics::pausedWrites, Metrics::resumed, Metrics::edgeKey.load());
    const bool pauseOk = !Metrics::pauseTest || (Metrics::paused && Metrics::resumed &&
        (Metrics::live ? Metrics::pausedWrites > 0 && Metrics::edgeKey.load()
                       : !Metrics::pausedReads && !Metrics::pausedWrites));
    std::printf("PROBE notified=%d stopped=%d\n", notified, stopped);
    const bool ok = pauseOk && recordingOk && (Metrics::overloaded.load() == slow) &&
                    notified == (slow || Metrics::failWrite) && stopped == Metrics::stopTest &&
                    Metrics::failed.load() == Metrics::failWrite && reads.count && Metrics::samples &&
                    Metrics::underruns >= 0 && Metrics::drops >= 0;
    std::printf("PROBE result=%s recording_ok=%d error=%d\n", ok ? "ok" : "fail",
                recordingOk, Metrics::failed.load());
    return ok ? 0 : 1;
}
