#pragma once

#ifndef FLUX_RECORD_PROBE
#error RecordMetrics is only available in FluxPlayerRecordProbe
#endif

#include "FluxPlayer/core/RecordingService.h"
#include "FluxPlayer/core/PacketQueue.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <thread>

namespace FluxPlayer::RecordMetrics {
using Clock = std::chrono::steady_clock;

// Config 可能先于 main 初始化。只接受本次进程新建的目录，不复用已存在的路径。
inline const std::string& root() {
    static const std::string dir = [] {
        const auto path = std::filesystem::temp_directory_path() /
            ("flux-record-" + std::to_string(Clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(path)) throw std::runtime_error("probe directory exists");
        return path.u8string();
    }();
    return dir;
}

// 单次播放；读写由 demux 采样，队列和播放计数由主循环采样，join 后汇总。
inline std::string output;
inline int delayMs = 0;
inline bool shortBudget = false, failWrite = false, stopTest = false;
inline bool live = false, pauseTest = false;
inline std::atomic<unsigned> readCount{0}, writeCount{0};
inline unsigned pausedReads = 0, pausedWrites = 0;
inline bool paused = false, resumed = false;
inline std::atomic<bool> edgeKey{false};
inline std::atomic<bool> failed{false};
inline std::atomic<bool> overloaded{false};
inline bool closed = false;
inline WriteLatencyStats writes{true}, intervals{true};
inline Clock::time_point first, last;
inline Clock::time_point start, deadline, nextSample;
inline int videoMin = -1, audioMin = -1;
inline size_t samples = 0, videoEmpty = 0, audioEmpty = 0;
inline int underruns = -1, drops = -1;

inline void delayWrite() {
    if (delayMs) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
}

inline void onRead(RecordingService* service, AVFormatContext* input) {
    if (pauseTest || stopTest) {
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        ++readCount;
    }
    const auto now = Clock::now();
    if (first == Clock::time_point{}) {
        first = now;
        // 首包已到手且尚未分发，不依赖 UI 定时器，EOF 停泊后不会再起录。
        if (!output.empty() && service && input) {
            service->requestStartVideo(output);
            service->processPendingRequests(input, true);
        }
    } else {
        intervals.record(std::chrono::duration<double, std::milli>(now - last).count());
    }
    last = now;
}

// 不按读包采样：慢写阻塞或 EOF 停泊时也要观察队列。返回 true 请求在主线程退出。
inline bool tick(PacketQueue* videoQueue, PacketQueue* audioQueue, int under, int dropped) {
    const auto now = Clock::now();
    underruns = under;
    drops = dropped;
    if (now >= deadline) return true;
    if (now < nextSample || !videoQueue || !audioQueue) return false;
    nextSample = now + std::chrono::milliseconds(10);
    const int video = videoQueue->size();
    const int audio = audioQueue->size();
    videoMin = samples ? std::min(videoMin, video) : video;
    audioMin = samples ? std::min(audioMin, audio) : audio;
    ++samples;
    videoEmpty += video == 0;
    audioEmpty += audio == 0;
    return false;
}
} // namespace FluxPlayer::RecordMetrics
