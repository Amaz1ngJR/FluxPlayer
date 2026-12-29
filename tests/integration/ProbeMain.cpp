// 真实播放器集成探针（P0/P1 回归基线工具）。
//
// 复用 FluxPlayer 全部生产源文件，仅替换 main.cpp 的入口符号，用于在同一条代码路径上
// 观察：打开→播放→定位→退出过程中命令执行、目标 PTS 与状态迁移是否符合预期。
// 它不替代单测；单测负责规则，探针负责“规则接进真实线程后仍然成立”。
//
// 用法：FluxPlayerProbe <video> [seek-target ...] [--paused] [--burst] [--eof] [--hold=<seconds>]
// 输出：每行以 PROBE 开头，便于脚本比对。
#include <glad/glad.h>
#include "FluxPlayer/core/Player.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/StreamExtractor.h"
#include "FluxPlayer/core/MediaInfo.h"
#include "FluxPlayer/utils/VideoFramePreviewer.h"
#include "FluxPlayer/utils/VideoMerger.h"
#include "../../src/decoder/Mp4RangeCache.h"
#include "FluxPlayer/core/PlayerState.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/ui/Toast.h"
#include "FluxPlayer/ui/FluxUI/ImGuiBackend.h"
#include <imgui.h>
#include "SeekTrace.h"
#include <GLFW/glfw3.h>
#include <cmath>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>
#include "WebPreviewProbe.h"

/// src/main.cpp 的入口在探针构建中被重命名为该符号，避免与这里的 main 冲突。
int fluxplayer_app_main(int argc, char** argv);

namespace {

using Clock = std::chrono::steady_clock;

long long msSince(Clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

const char* stateName(FluxPlayer::PlayerState s) {
    using FluxPlayer::PlayerState;
    switch (s) {
    case PlayerState::IDLE: return "IDLE";
    case PlayerState::EXTRACTING: return "EXTRACTING";
    case PlayerState::OPENING: return "OPENING";
    case PlayerState::PLAYING: return "PLAYING";
    case PlayerState::PAUSED: return "PAUSED";
    case PlayerState::STOPPED: return "STOPPED";
    case PlayerState::ERRORED: return "ERRORED";
    }
    return "?";
}

}  // namespace

// 用不存在的 URL 排除翻回独立输入。完整快照先释放原输入，部分缓存只留一个 I/O 所有者。
static int previewCacheProbe(const std::string& media, bool partial = false) {
    AVIOContext* source = nullptr;
    if (avio_open(&source, media.c_str(), AVIO_FLAG_READ) < 0) return 2;
    struct Close { AVIOContext*& source; ~Close() { avio_closep(&source); } } close{source};
    std::shared_ptr<const FluxPlayer::Mp4CacheData> data;
    std::unique_ptr<FluxPlayer::Mp4RangeCache> owner;
    if (partial) {
        owner = std::make_unique<FluxPlayer::Mp4RangeCache>(source);
        auto* io = owner->open();
        uint8_t first;
        if (!io || avio_read(io, &first, 1) != 1 || owner->complete()) return 3;
        owner->startWorker();
        data = owner->sharedData();
    } else {
        FluxPlayer::Mp4RangeCache cache(source);
        auto* io = cache.open();
        uint8_t buf[32768];
        if (avio_size(io) <= 32 * 1024 * 1024)
            while (avio_read(io, buf, sizeof(buf)) > 0) {}
        data = cache.snapshot();
    }
    if (!partial) avio_closep(&source);
    if (!data) return 3;
    FluxPlayer::Mp4RangeCache reader(data);
    auto* fmt = avformat_alloc_context();
    if (!fmt) return 4;
    fmt->pb = reader.open();
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    FluxPlayer::MediaInfo info;
    const char* name = "memory-only:preview.mp4";
    const bool ok = fmt->pb && avformat_open_input(&fmt, name, nullptr, nullptr) >= 0 &&
        avformat_find_stream_info(fmt, nullptr) >= 0 && info.extractFromContext(fmt);
    avformat_close_input(&fmt);
    if (!ok || info.getDuration() <= 0) return 5;
    FluxPlayer::VideoFramePreviewer preview(true);
    const auto before = owner ? owner->fetched.load() : 0;
    double last = -1;
    int requests = 0;
    for (int i = 0; i < 100; ++i) {
        const double time = info.previewTime(info.getDuration() * i / 100);
        if (std::abs(time - last) < 0.1) continue;
        last = time;
        const auto id = preview.request(name, time, data);
        FluxPlayer::PreviewFrame frame;
        const auto end = Clock::now() + std::chrono::seconds(5);
        while (!preview.poll(frame) && Clock::now() < end)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!frame.ok || frame.generation != id || frame.rgba.empty()) return 6;
        std::printf("PREVIEW key=%.6f size=%dx%d\n", time, frame.width, frame.height);
        ++requests;
    }
    if (owner) {
        const auto filled = owner->fetched.load() - before;
        std::printf("PROBE preview-fill newBytes=%lld\n", static_cast<long long>(filled));
        if (filled <= 0 || avio_tell(owner->open()) != 1) return 8;
    }
    std::printf("PROBE preview-cache samples=100 requests=%d\n", requests);
    return requests > 0 ? 0 : 7;
}

// Exercise real slider hit testing without opening a window or seeking a player.
static int seekInputProbe() {
    using namespace FluxPlayer::FluxUI;
    auto* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {640, 360};
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    ImGuiBackend backend;
    DrawCommand slider;
    slider.type = DrawType::Slider;
    slider.id = "playerSeek";
    slider.bounds = {20, 300, 600, 20};
    slider.invisible = true;
    slider.maximum = 1;
    auto tick = [&](float x, bool down) {
        io.AddMousePosEvent(x, 310);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        backend.beginSurface("player", {0, 0, 640, 360});
        backend.submit(slider);
        backend.endSurface();
        ImGui::Render();
        return backend.takeEvents();
    };
    tick(10, false);
    const auto hover = tick(170, false);
    const auto drag = tick(320, true);
    const auto release = tick(470, false);
    const auto leave = tick(10, false);
    backend.setSurfaceInputEnabled("player", false);
    const auto blocked = tick(320, false);
    ImGui::DestroyContext(context);
    const bool ok = hover.size() == 1 && hover.front().action == "hoverSeek" && hover.front().number == .25 &&
        drag.size() == 1 && drag.front().action == "previewSeek" && drag.front().number == .5 &&
        release.size() == 1 && release.front().action.empty() && release.front().number == .75 &&
        leave.empty() && blocked.empty();
    std::printf("PROBE seek-input result=%s\n", ok ? "ok" : "fail");
    return ok ? 0 : 1;
}

// Reverse sweeps and a return to zero exercise decoder flush and delayed B frames.
static int localPreviewProbe(const std::string& media, bool switchModes = false) {
    const double duration = FluxPlayer::VideoFramePreviewer::probeDuration(media);
    if (!(duration > 0)) return 2;
    FluxPlayer::VideoFramePreviewer preview(true);
    int hardware = 0;
    const auto start = Clock::now();
    for (int i = 1; i <= 20; ++i) {
        // Each adjacent pair requests the same timestamp. Reverse the order every other pair
        // to exercise both cache hits and a new timestamp after toggling the switch.
        const bool enabled = !switchModes || (i % 4 == 1 || i % 4 == 0);
        FluxPlayer::Config::getInstance().set(&FluxPlayer::Config::Settings::hwaccel, enabled);
        const int sample = switchModes ? (i - 1) / 2 : i;
        const auto id = preview.request(media, duration * ((sample * 7) % 20) / 20);
        FluxPlayer::PreviewFrame frame;
        const auto until = Clock::now() + std::chrono::seconds(5);
        while (!preview.poll(frame) && Clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!frame.ok || frame.generation != id || frame.rgba.empty()) return 3;
        if (frame.hardwareFallback != (enabled && !frame.hardwareDecoded) ||
            (!enabled && frame.hardwareDecoded)) return 4;
        hardware += frame.hardwareDecoded;
        uint32_t hash = 2166136261u;
        for (auto byte : frame.rgba) hash = (hash ^ byte) * 16777619u;
        std::printf("PREVIEW sample=%d hash=%08x\n", i, hash);
    }
    std::printf("PROBE local previews=20 hardware=%d elapsedMs=%.2f\n", hardware,
                std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    return 0;
}

static int loopProbe(FluxPlayer::Player& player, bool requireVideo) {
    int ends = 0, firstFrames = 0;
    player.setLoopPlayback(true);
    player.setFirstFrameCallback([&] { ++firstFrames; });
    player.setPlaybackFinishedCallback([&] {
        if (++ends == 2) player.setLoopPlayback(false);
    });
    if (!player.play()) return 2;
    player.run();
    player.close();
    std::printf("PROBE loop ends=%d first_frames=%d\n", ends, firstFrames);
    return ends == 2 && (!requireVideo || firstFrames == 2) ? 0 : 1;
}

// 24 fps 测试片，从非关键帧开始截取 18 帧。单独校验视频轨，避免音轨掩盖尾帧时长缺失。
static int trimProbe(const std::string& media, const std::string& output) {
    using namespace FluxPlayer;
    VideoMerger merger;
    if (merger.start(std::vector<MergeClip>{}, output)) return 1;
    if (!merger.start(std::vector<MergeClip>{{media, 1.125, 1.875}}, output)) return 2;
    const auto deadline = Clock::now() + std::chrono::seconds(30);
    while (merger.isRunning()) {
        if (Clock::now() >= deadline) { merger.cancel(); return 3; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto result = merger.status();
    if (result.state != VideoMerger::State::Done || !result.transcoded || result.clips.size() != 1) {
        std::fprintf(stderr, "PROBE trim failed: %s\n", result.error.c_str());
        return 4;
    }
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, result.outputPath.c_str(), nullptr, nullptr) < 0) return 5;
    const int idx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const auto* video = idx >= 0 ? fmt->streams[idx] : nullptr;
    const double seconds = video ? video->duration * av_q2d(video->time_base) : 0;
    const auto frames = video ? video->nb_frames : 0;
    avformat_close_input(&fmt);
    std::printf("PROBE trim frames=%lld seconds=%.3f\n", static_cast<long long>(frames), seconds);
    return frames == 18 && std::abs(seconds - 0.75) < 0.001 ? 0 : 6;
}

int main(int argc, char** argv) {
    using FluxPlayer::Player;
    using FluxPlayer::PlayerState;
    using FluxPlayer::Window;

    if (argc < 2) {
        std::printf("usage: %s <media-path> [seek-target ...] [--hold=<seconds>]\n", argv[0]);
        return 64;
    }

    const std::string media = argv[1];
    if (argc == 4 && std::string(argv[2]) == "--trim-test") return trimProbe(media, argv[3]);
    if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--web-preview")
        return FluxPlayer::PreviewRegressionAccess::run(media, argc == 4 ? argv[3] : "");
    if (argc == 2 && media == "--seek-input") return seekInputProbe();
#if defined(__APPLE__) || defined(_WIN32)
    if (argc == 2 && media == "--yt-dlp-warmup") {
        FluxPlayer::Config::getInstance(); // 与 GUI 一样初始化缓存目录。
        const auto start = Clock::now();
        std::atomic<bool> cancelled{false};
        const bool ready = FluxPlayer::StreamExtractor::warmup(cancelled);
        std::printf("PROBE yt-dlp ready=%d elapsed_ms=%lld\n", ready, msSince(start));
        return ready ? 0 : 1;
    }
#endif
    if (argc == 3 && std::string(argv[2]) == "--preview-switch") return localPreviewProbe(media, true);
    if (argc == 3 && std::string(argv[2]) == "--preview-local") return localPreviewProbe(media);
    if (argc == 3 && std::string(argv[2]) == "--preview-cache") return previewCacheProbe(media);
    if (argc == 3 && std::string(argv[2]) == "--preview-fill") return previewCacheProbe(media, true);
    if (argc == 3 && std::string(argv[2]) == "--headless") {
        Player player;
        const bool ok = player.probeWithoutWindow(media);
        std::printf("PROBE headless result=%s\n", ok ? "ok" : "fail");
        return ok ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[2]) == "--loop") {
        Player player;
        if (!player.open(media)) return 2;
        return loopProbe(player, false);
    }
    // 使用专用测试文件（至少两条音轨、两条文字字幕），验证真实 Worker 重启和偏好恢复。
    if (argc == 3 && std::string(argv[2]) == "--tracks") {
        if (!glfwInit()) return 3;
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        Window window(640, 360, "Track probe");
        Player player;
        if (!window.init() || !player.open(media, &window)) return 2;
        player.setMute(true);
        player.setLoopPlayback(false);
        auto target = player.selectedTracks();
        for (const auto& t : player.tracks()) {
            if (!t.supported) continue;
            if (t.type == FluxPlayer::TrackType::Audio && t.index != player.selectedTracks().audioIndex)
                target.audioIndex = t.index;
            if (t.type == FluxPlayer::TrackType::Subtitle && t.index != player.selectedTracks().subtitleIndex)
                target.subtitleIndex = t.index;
        }
        if (target.audioIndex == player.selectedTracks().audioIndex ||
            target.subtitleIndex == player.selectedTracks().subtitleIndex || !player.play()) return 4;
        int step = 0;
        double position = 0;
        const auto start = Clock::now();
        player.setRenderCallback([&] {
            if (msSince(start) > 12000) { player.quit(); return; }
            if (step == 0 && player.getCurrentTime() > 0.5) {
                player.pause();
                step = 1;
            } else if (step == 1 && player.isPaused()) {
                position = player.getCurrentTime();
                if (!player.requestTrackSwitch(target)) { player.quit(); return; }
                step = 2;
            } else if (step == 2 && !player.switchingTracks()) {
                if (!player.isPaused() || std::abs(player.getCurrentTime() - position) > 0.2 ||
                    player.selectedTracks().audioIndex != target.audioIndex ||
                    player.selectedTracks().subtitleIndex != target.subtitleIndex) { player.quit(); return; }
                player.resume();
                step = 3;
            } else if (step == 3 && player.getCurrentTime() > position + 0.4) {
                player.seek(3.0);
                step = 4;
            } else if (step == 4 && player.getCurrentTime() > 3.3 && !player.getSubtitleText().empty()) {
                step = 5;
                player.quit();
            }
        });
        player.run();
        std::printf("PROBE tracks step=%d error=%s\n", step, player.trackError().c_str());
        player.close();
        if (step != 5 || !player.open(media, &window)) return 5;
        const auto restored = player.selectedTracks();
        player.close();
        return restored.audioIndex == target.audioIndex && restored.subtitleIndex == target.subtitleIndex ? 0 : 6;
    }
    const bool cycles = argc == 3 && std::string(argv[2]) == "--cycles";
    std::vector<double> targets;
    int holdMs = 800;
    bool settle = false;
    bool expectRollback = false;
    bool paused = false, burst = false, waitEof = false;
    bool audioOnly = false;
    bool webHls = false, appConfig = false;
    std::string expectedDecode;
    std::string pageUrl;
    std::string dashAudio;
    double sourceDuration = 0.0;
    bool muted = false, verifySync = false, loop = false;
    double speed = 1.0;
    for (int i = 2; !cycles && i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--expect-hls-rollback") expectRollback = true;
        else if (arg == "--paused") paused = true;
        else if (arg == "--muted") muted = true;
        else if (arg == "--loop") loop = true;
        else if (arg == "--sync") verifySync = true;
        else if (arg == "--settle") settle = true;
        else if (arg == "--no-native-seek") FluxPlayer::Probe::disableNativeSeek = true;
        else if (arg == "--packet-pipeline") FluxPlayer::Probe::forcePacketPipeline = true;
        else if (arg == "--no-preroll") FluxPlayer::Probe::disablePreroll = true;
        else if (arg == "--software-video") FluxPlayer::Probe::forceSoftwareVideo = true;
        else if (arg == "--fail-native-seek") FluxPlayer::Probe::failNativeSeek = true;
        else if (arg == "--seek-pixels") FluxPlayer::Probe::checkSeekPixels = true;
        else if (arg == "--2x") speed = 2.0;
        else if (arg == "--4x") speed = 4.0;
        else if (arg == "--audio-only") audioOnly = true;
        else if (arg == "--web-hls") webHls = true;
        else if (arg == "--app-config") appConfig = true;
        else if (arg.rfind("--expect-decode=", 0) == 0) expectedDecode = arg.substr(16);
        else if (arg == "--refresh-hls-once") FluxPlayer::Probe::refreshHlsOnce = true;
        else if (arg.rfind("--page-url=", 0) == 0) pageUrl = arg.substr(11);
        else if (arg.rfind("--dash-audio=", 0) == 0) dashAudio = arg.substr(13);
        else if (arg.rfind("--source-duration=", 0) == 0) sourceDuration = std::atof(arg.c_str() + 18);
        else if (arg == "--fail-flush") FluxPlayer::Probe::failFlush = true;
        else if (arg == "--stall-input") FluxPlayer::Probe::stallInput = true;
        else if (arg == "--burst") burst = true;
        else if (arg == "--eof") waitEof = true;
        else if (arg.rfind("--hold=", 0) == 0) {
            holdMs = std::atoi(arg.c_str() + 7) * 1000;
        } else {
            char* end = nullptr;
            const double target = std::strtod(arg.c_str(), &end);
            if (end == arg.c_str() || *end || !std::isfinite(target) || target < 0) return 64;
            targets.push_back(target);
        }
    }

    if ((audioOnly && (paused || burst)) ||
        ((FluxPlayer::Probe::failFlush || FluxPlayer::Probe::stallInput) && targets.size() != 1) ||
        (FluxPlayer::Probe::failFlush && FluxPlayer::Probe::stallInput)) return 64;
    if (appConfig && !FluxPlayer::Config::getInstance().load()) return 3;
    if (!expectedDecode.empty()) {
        if (expectedDecode != "hardware" && expectedDecode != "software" && expectedDecode != "fallback") return 64;
        auto& config = FluxPlayer::Config::getInstance();
        config.set(&FluxPlayer::Config::Settings::hwaccel, expectedDecode != "software");
        config.set(&FluxPlayer::Config::Settings::screenshotToast, false);
    }
    if (muted && glfwInit()) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    Window window(960, 540, "FluxPlayerProbe");
    if (!window.init()) {
        std::printf("PROBE result=fail reason=window-init\n");
        return 3;
    }

    Player player;
    if (cycles) {
        for (unsigned i = 1; i <= 50; ++i) {
            if (!player.open(media, &window)) return 2;
            window.setKeyCallback({});
            player.play();
            if (!player.seek(5.0)) return 4;
            std::thread driver([&] {
                const auto deadline = Clock::now() + std::chrono::seconds(5);
                while (FluxPlayer::Probe::presentedCount.load() < i && Clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                player.quit();
            });
            player.run();
            driver.join();
            player.close();
            if (window.shouldClose() || FluxPlayer::Probe::presentedCount.load() != i) return 5;
            std::printf("PROBE cycle=%u\n", i);
            std::fflush(stdout);
        }
        return 0;
    }
    if (!dashAudio.empty() && !(sourceDuration > 0.0)) {
        std::printf("PROBE result=fail reason=dash-source-duration-required\n");
        return 64;
    }
    if (webHls || !dashAudio.empty()) {
        FluxPlayer::ExtractedStream info;
        info.originalUrl = media;
        info.videoUrl = media;
        info.audioUrl = dashAudio;
        info.isDash = !dashAudio.empty();
        info.duration = sourceDuration;
        info.resolver = webHls ? FluxPlayer::StreamResolverKind::Browser : FluxPlayer::StreamResolverKind::Direct;
        if (webHls && !pageUrl.empty()) {
            if (pageUrl.find_first_of("\r\n") != std::string::npos) return 64;
            info.originalUrl = pageUrl;
            info.headers = "Referer: " + pageUrl + "\r\n";
            info.resolver = FluxPlayer::StreamResolverKind::YtDlp;
        }
        info.title = "Network seek fixture";
        player.setPreExtractedInfo(media, info);
    }
    const auto t0 = Clock::now();
    if (!player.open(media, &window)) {
        std::printf("PROBE result=fail reason=open elapsed_ms=%lld\n", msSince(t0));
        return 2;
    }
    std::printf("PROBE opened elapsed_ms=%lld state=%s duration=%.3f\n",
                msSince(t0), stateName(player.getState()), player.getDuration());
    if (player.getState() != PlayerState::STOPPED) {
        std::printf("PROBE result=fail reason=unexpected-open-state state=%s\n",
                    stateName(player.getState()));
        return 4;
    }

    bool sawDecodeNotice = false;
    if (!expectedDecode.empty()) {
        const auto before = player.getStats();
        if (before.videoFramePresented || before.hardwareFrameActive || before.hardwareDecodeFallback ||
            player.getToastManager()->hasDecodeFallbackNotice()) return 9;
        player.setRenderCallback([&] {
            if (player.getToastManager()->hasDecodeFallbackNotice()) sawDecodeNotice = true;
        });
        // The setting after open applies to subsequent playback only.
        FluxPlayer::Config::getInstance().set(&FluxPlayer::Config::Settings::hwaccel, expectedDecode == "software");
    }

    // This scripted probe does not test keyboard shortcuts. Do not let input
    // directed at the newly focused test window race the scripted commands.
    window.setKeyCallback({});
    if (muted) {
        glfwHideWindow(window.getGLFWWindow());
        player.setMute(true);
    }
    if (loop) return loopProbe(player, !dashAudio.empty());
    player.play();
    if (speed != 1.0) player.setPlaybackSpeed(speed);
    const auto tPlay = Clock::now();
    std::printf("PROBE play state=%s\n", stateName(player.getState()));

    namespace trace = FluxPlayer::Probe;
    std::atomic<bool> stopped{false};
    const char* failure = nullptr;
    std::thread driver([&] {
        auto wait = [&](auto ready, int seconds, const char* reason) {
            const auto deadline = Clock::now() + std::chrono::seconds(seconds);
            while (!ready()) {
                if (stopped || player.getState() == PlayerState::ERRORED || Clock::now() >= deadline) {
                    failure = reason;
                    if (!stopped) player.quit();
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return true;
        };
        if (!wait([&] { return audioOnly ? trace::firstAudio.load() : trace::firstFrame.load(); },
                  8, "first-output")) return;
        if (paused) {
            player.pause();
            if (!wait([&] { return player.getState() == PlayerState::PAUSED; }, 3, "pause")) return;
        }
        for (size_t i = 0; i < targets.size(); ++i) {
            const double beforeSeek = player.getCurrentTime();
            if (!player.seek(targets[i])) { failure = "seek-rejected"; player.quit(); return; }
            if (expectRollback) {
                if (!wait([] { return trace::hlsRollback.load(); }, 6, "rollback-timeout")) return;
                const auto delta = player.getCurrentTime() - beforeSeek;
                if (!paused || targets.size() != 1 || trace::presentedCount.load() || delta > 0.25 || delta < -0.25) {
                    failure = "rollback-position"; player.quit(); return;
                }
                continue;
            }
            if (trace::failFlush || trace::stallInput) {
                wait([&] { return player.getState() == PlayerState::ERRORED; }, 12, "missing-error");
                return;
            }
            if (audioOnly) {
                if (!wait([&] { return trace::audioCount.load() > i; }, 10, "audio-submit")) return;
                continue;
            }
            if (burst && i + 1 < targets.size()) continue;
            if (!wait([&] { return trace::presentedCount.load() >= (burst ? 1 : i + 1) &&
                                   trace::lastTarget.load() == targets[i]; },
                      appConfig ? 45 : 10, "seek-present")) return;
            if (verifySync && !paused &&
                !wait([&] { return trace::audioCount.load() >= (burst ? 1 : i + 1); }, 5, "audio-after-present")) return;
            if (settle && !burst && i + 1 < targets.size())
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(holdMs));
        if (paused) {
            if (trace::audioCount.load()) { failure = "audio-while-paused"; player.quit(); return; }
            if (player.getState() != PlayerState::PAUSED) { failure = "lost-pause"; player.quit(); return; }
            const auto resumeFrom = player.getCurrentTime();
            player.resume();
            if (!wait([&] { return player.getState() == PlayerState::PLAYING; }, 3, "resume")) return;
            if (expectRollback && !wait([&] { return player.getCurrentTime() > resumeFrom + 0.15; },
                                        4, "rollback-resume")) return;
            if (verifySync && !wait([&] { return trace::audioCount.load() > 0; }, 5, "audio-resume")) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
        if (waitEof) wait([] { return trace::eof.load(); }, 30, "eof");
        else if (!stopped) player.quit();
    });

    player.run();
    stopped = true;
    driver.join();

    trace::dump();
    if (trace::forcePacketPipeline && !trace::failNativeSeek && !trace::packetPipelineUsed.load()) {
        std::printf("PROBE result=fail reason=packet-pipeline-not-used\n");
        return 8;
    }
    if (trace::failNativeSeek && !trace::prerollFaultInjected.load()) {
        std::printf("PROBE result=fail reason=preroll-fault-not-injected\n");
        return 8;
    }
    const auto stats = player.getStats();
    std::printf("PROBE hardware=%d zero_copy=%d\n", stats.hardwareFrameActive, stats.zeroCopyActive);
    if (!expectedDecode.empty()) {
        const bool hw = expectedDecode == "hardware", fallback = expectedDecode == "fallback";
        const bool notice = sawDecodeNotice;
        std::printf("PROBE backend=%s device=%s fallback=%d notice=%d\n",
                    stats.hardwareBackend.c_str(), stats.hardwareDevice.c_str(), stats.hardwareDecodeFallback, notice);
        if (!stats.videoFramePresented || stats.hardwareFrameActive != hw || stats.zeroCopyActive != hw ||
            stats.hardwareDecodeFallback != fallback || notice != fallback ||
            (!hw && (stats.hardwareBackend != "Software" || stats.hardwareDevice != "CPU" ||
                     stats.zeroCopyMode != "Disabled"))) return 9;
    }
    if (trace::checkSeekPixels && !trace::presentedCount.load()) return 8;
    for (unsigned i = 0; i < trace::used && i < 512; ++i) {
        const auto& sample = trace::samples[i];
        if (trace::checkSeekPixels && sample.t4 && !sample.pixelsChecked) {
            std::printf("PROBE result=fail reason=missing-pixels id=%u\n", i + 1);
            return 8;
        }
        if (verifySync && !audioOnly && i + 1 == trace::used && (!sample.ta || !sample.t4)) return 7;
        if (!audioOnly && sample.ta && sample.t4 && sample.ta < sample.t4) {
            std::printf("PROBE result=fail reason=early-audio id=%u\n", i + 1);
            return 7;
        }
        if (sample.t4 && (!sample.draw || sample.draw < sample.t3 || sample.draw > sample.t4))
            return 6;
    }
    if (trace::stallInput) {
        const auto& s = trace::samples[0];
        const bool ok = !failure && trace::stalled && !trace::eof && trace::used == 1 &&
                        s.t2 && !s.t3 && !s.t4 && !s.ta && player.getState() == PlayerState::ERRORED;
        std::printf("PROBE result=%s exit=%s state=%s\n", ok ? "ok" : "fail",
                    failure ? failure : "stall", stateName(player.getState()));
        return ok ? 0 : 1;
    }
    if (trace::failFlush) {
        const bool ok = !failure && trace::flushRejected && trace::used == 0 &&
                        player.getState() == PlayerState::ERRORED;
        std::printf("PROBE result=%s exit=flush-rejected generation_and_serial_unchanged=%d\n",
                    ok ? "ok" : "fail", int(trace::flushRejected));
        return ok ? 0 : 1;
    }
    if (!failure && !expectRollback && !targets.empty()) {
        if (!trace::used || trace::used > 512 || (!burst && trace::used != targets.size()))
            failure = "request-count";
        else if (const auto& last = trace::samples[trace::used - 1];
                 last.target != targets.back() || !(audioOnly ? last.ta : last.t4)) failure = "last-not-presented";
    }
    std::printf("PROBE exit=%s submitted=%zu executed=%u presented=%u\n",
                failure ? failure : trace::eof ? "eof" : "quit", targets.size(), trace::used,
                trace::presentedCount.load());
    const auto finalState = player.getState();
    std::printf("PROBE result=%s total_ms=%lld play_ms=%lld final_state=%s current=%.3f\n",
                failure || finalState == PlayerState::ERRORED ? "fail" : "ok",
                msSince(t0),
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - tPlay).count(),
                stateName(finalState), player.getCurrentTime());
    return failure || finalState == PlayerState::ERRORED ? 1 : 0;
}
