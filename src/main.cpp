/**
 * @file main.cpp
 * @brief FluxPlayer 主程序入口
 *
 * 程序启动流程：
 * - 命令行模式（提供文件路径参数）：直接走 playMediaCli()，老路径不变。
 * - GUI 模式（无参数）：创建一个共享 UiContext（GLFW 窗口 + ImGui 上下文 + 字体 atlas），
 *   然后在 HomeScreen → OpeningScreen → playMediaShared() 之间循环切换；这三层都使用
 *   同一个窗口与 ImGui 上下文，避免「关一个窗口再开一个新窗口」的可视空窗。
 */

#include "FluxPlayer/core/Player.h"
#include "FluxPlayer/ui/PlaybackHost.h"
#include "FluxPlayer/core/MediaInfo.h"
#include "FluxPlayer/ui/Controller.h"
#include "FluxPlayer/ui/HomeScreen.h"
#include "FluxPlayer/ui/MergeScreen.h"
#include "FluxPlayer/ui/SuperResolutionScreen.h"
#include <csignal>
#include "FluxPlayer/utils/VideoSuperResolutionExporter.h"
#include "FluxPlayer/ui/OpeningScreen.h"
#include "FluxPlayer/ui/UiContext.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/PathUtils.h"
#include "FluxPlayer/utils/MediaSource.h"
#include "FluxPlayer/utils/HistoryStore.h"
#include "FluxPlayer/utils/ResumePolicy.h"
#include <chrono>
#include <tinyfiledialogs.h>
#if defined(__APPLE__) || defined(_WIN32)
#include "FluxPlayer/utils/StreamExtractor.h"
#include <atomic>
#include <thread>
#endif
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <string>
#include <memory>
#include <filesystem>
#include <future>
#include <ctime>
#include <cstdio>
#include <iostream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#else
#include <signal.h>
#endif

extern "C" {
#include <libavformat/avformat.h>
}

using namespace FluxPlayer;

namespace {

#ifdef _WIN32
// WebView2 login and hidden refresh use the main thread's message pump.
// Own COM initialization for that thread's full application lifetime.
struct MainThreadCom {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~MainThreadCom() { if (SUCCEEDED(result)) CoUninitialize(); }
    MainThreadCom() = default;
    MainThreadCom(const MainThreadCom&) = delete;
    MainThreadCom& operator=(const MainThreadCom&) = delete;
};

/**
 * @brief 在 Windows GUI 子系统下复用父进程控制台输出日志
 *
 * FluxPlayer 使用 WIN32/-mwindows 构建，因此双击运行时不会自动创建黑色控制台窗口。
 * 但这也意味着 C/C++ 运行库不会自动把 stdout/stderr 连接到启动它的 PowerShell。
 * 这里仅尝试附着父进程已经存在的控制台，不调用 AllocConsole()：
 *
 * - 从 PowerShell、cmd 或 Windows Terminal 启动：AttachConsole() 成功，日志继续显示
 *   在原终端中；
 * - 由测试工具启动且进程已经连接控制台：ERROR_ACCESS_DENIED 表示无需再次附着，
 *   仍继续修复标准流；
 * - 从资源管理器双击启动：父进程没有控制台，函数直接返回，不会额外弹出黑框。
 *
 * AttachConsole() 只修改 Win32 控制台归属，std::cout/std::cerr 仍可能指向 GUI 程序
 * 启动时创建的无效标准流，因此必须通过 CONOUT$ 重新打开 stdout 和 stderr。文件日志
 * 使用 Logger 自己的 ofstream，与这里的控制台重定向相互独立。
 */
void attachParentConsoleForLogging() {
    const auto redirected = [](DWORD id) {
        const DWORD type = GetFileType(GetStdHandle(id));
        return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
    };
    const bool stdoutRedirected = redirected(STD_OUTPUT_HANDLE);
    const bool stderrRedirected = redirected(STD_ERROR_HANDLE);
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        const DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED) {
            // ERROR_INVALID_HANDLE 通常表示由 Explorer 双击启动，父进程没有控制台。
            return;
        }
    }

    FILE* stream = nullptr;
#if defined(_MSC_VER) || defined(__MINGW32__)
    // MSVC 和 MinGW 都提供 freopen_s；保存返回流仅用于满足安全 CRT 接口。
    if (!stdoutRedirected) freopen_s(&stream, "CONOUT$", "w", stdout);
    if (!stderrRedirected) freopen_s(&stream, "CONOUT$", "w", stderr);
#else
    if (!stdoutRedirected) stream = std::freopen("CONOUT$", "w", stdout);
    if (!stderrRedirected) stream = std::freopen("CONOUT$", "w", stderr);
#endif
    (void)stream;

    // freopen 后清除 C++ 流先前可能记录的 badbit/failbit，否则 Logger 后续即使写入
    // std::cout，也会因为流仍处于失败状态而静默丢弃。
    std::ios::sync_with_stdio(true);
    std::cout.clear();
    std::cerr.clear();
    std::clog.clear();

    // 项目源码和日志均使用 UTF-8。只在确实拥有控制台时设置代码页，避免双击启动时
    // 对不存在的控制台执行无意义操作。
    SetConsoleOutputCP(CP_UTF8);
}
#endif

/// 把状态名翻译成可读字符串（仅用于日志）
const char* stateName(PlayerState s) {
    switch (s) {
        case PlayerState::IDLE:       return "IDLE";
        case PlayerState::EXTRACTING: return "EXTRACTING";
        case PlayerState::OPENING:    return "OPENING";
        case PlayerState::PLAYING:    return "PLAYING";
        case PlayerState::PAUSED:     return "PAUSED";
        case PlayerState::STOPPED:    return "STOPPED";
        case PlayerState::ERRORED:    return "ERROR";
    }
    return "UNKNOWN";
}

} // anonymous namespace

// FluxPlayer::isNetworkUrl() 已移至 PathUtils.h，使用 isNetworkUrl()

static int64_t stampLocalFile(HistoryEntry& entry) {
    const auto path = std::filesystem::u8path(entry.path);
    if (!std::filesystem::is_regular_file(path)) return 0;
    const auto modified = std::filesystem::last_write_time(path);
    const auto stamp = std::chrono::duration_cast<std::chrono::nanoseconds>(modified.time_since_epoch());
    entry.fileStamp = std::to_string(std::filesystem::file_size(path)) + ":" + std::to_string(stamp.count());
    const auto unixTime = std::chrono::system_clock::now().time_since_epoch() +
                          (modified - std::filesystem::file_time_type::clock::now());
    return std::chrono::duration_cast<std::chrono::seconds>(unixTime).count();
}

static double chooseResumePosition(HistoryEntry& entry) {
    if (!ResumePolicy::validDuration(entry.duration)) return 0;
    int64_t modifiedAt = 0;
    if (entry.sourceType == HistorySourceType::LocalFile) modifiedAt = stampLocalFile(entry);
    else if (entry.sourceType == HistorySourceType::NetworkUrl || entry.title != entry.path) entry.fileStamp = "vod";
    if (entry.fileStamp.empty()) return 0;
    const auto settings = Config::getInstance().get();
    if (settings.resumeMode == "restart") return 0;
    for (const auto& previous : HistoryStore::loadAll()) {
        if (previous.path != entry.path) continue;
        const auto seconds = ResumePolicy::target(previous, entry, modifiedAt);
        if (seconds == 0 || settings.resumeMode == "continue") return seconds;
        const auto time = ResumePolicy::formatTime(seconds);
        const bool chinese = settings.uiLanguage == "zh-CN";
        const auto message = chinese ? "从 " + time + " 继续？\n选择“否”从头播放。"
                                     : "Resume from " + time + "?\nChoose No to start from the beginning.";
        return tinyfd_messageBox(chinese ? "断点续播" : "Resume playback", message.c_str(),
                                 "yesno", "question", 1) == 1 ? seconds : 0;
    }
    return 0;
}

/**
 * @brief open 已就绪，在启动音频输出前询问续播，播放成功后才写入历史。
 * - 网页视频（needsExtraction 为真）：title/uploader/platform 取自 Player 提取结果，
 *   path 存原始网页 URL（重播时重新走 浏览器捕获，临时流地址会过期）。
 * - 网络直链 / RTSP / RTMP：title 用 URL 本身，sourceType=NetworkUrl。
 * - 本地文件：title 取文件名，sourceType=LocalFile。
 *
 * @param mediaPath 用户原始输入路径 / URL（未经 浏览器捕获 改写）
 * @param player    已打开的 Player（用于取提取信息与时长）
 */
static bool startPlayback(const std::string& mediaPath, Player& player) {
    HistoryEntry entry;
    entry.path = mediaPath;
    entry.duration = player.getDuration();

    if (MediaSource::needsCapture(mediaPath)) {
        // 网页视频：复用 Player 已缓存的提取结果填充展示信息
        const ExtractedStream& info = player.getLastExtractedInfo();
        entry.sourceType = HistorySourceType::WebVideo;
        entry.title = info.title.empty() ? mediaPath : info.title;
        entry.uploader = info.uploader;
        entry.platform = info.platform;
    } else if (FluxPlayer::isNetworkUrl(mediaPath)) {
        entry.sourceType = HistorySourceType::NetworkUrl;
        entry.title = mediaPath;
    } else {
        entry.sourceType = HistorySourceType::LocalFile;
        // 本地文件：取文件名作为标题（filesystem 解析失败时回退到完整路径）
        try {
            entry.title = std::filesystem::u8path(mediaPath).filename().u8string();
        } catch (...) {
            LOG_WARN("Cannot read local file metadata; starting from the beginning");
        }
        if (entry.title.empty()) entry.title = mediaPath;
    }

    if (player.canSeekMedia()) {
        try {
            entry.lastPosition = chooseResumePosition(entry);
        } catch (const std::exception&) {
            LOG_WARN("Cannot verify resume metadata; starting from the beginning");
        }
    }
    if (!player.play()) return false;
    player.setLoopPlayback(Config::getInstance().get().loopPlayback);
    // 只投递一次，且在 Controller 接收首个手动操作之前；之后绝不补发恢复请求。
    if (entry.lastPosition > 0 && !player.seek(entry.lastPosition)) entry.lastPosition = 0;
    entry.lastPlayedAt = static_cast<int64_t>(std::time(nullptr));
    std::string err;
    if (!HistoryStore::record(entry, &err)) {
        LOG_WARN("Failed to record watch history: " + err);
    }
    return true;
}

static void runWithHistory(Player& player, Controller& controller, const std::string& mediaPath) {
    using Clock = std::chrono::steady_clock;
    std::future<void> pending;
    auto next = Clock::now() + std::chrono::seconds(30);
    bool paused = false;
    player.setRenderCallback([&]() {
        controller.processInput();
        controller.render();
        const bool nowPaused = player.isPaused();
        const auto now = Clock::now();
        if (nowPaused && !paused) next = now;
        paused = nowPaused;
        if (now < next || !player.canSeekMedia() || player.seeking()) return;
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        next = now + std::chrono::seconds(30);
        const double position = player.getCurrentTime();
        if (std::isfinite(position) && position > 0) {
            try {
                pending = std::async(std::launch::async, [mediaPath, position] {
                    HistoryStore::updatePosition(mediaPath, position);
                });
            } catch (const std::system_error&) {
                LOG_WARN("Could not schedule history checkpoint");
            }
        }
    });
    PlaybackHost::run(player, mediaPath);
    player.setRenderCallback({});
    if (pending.valid()) pending.wait(); // 旧快照不能覆盖最终位置或自然结束的清零。
    const double position = player.getCurrentTime();
    const double duration = player.getDuration();
    const bool finished = player.reachedEnd() || (ResumePolicy::validDuration(duration) && position > duration * 0.95);
    HistoryStore::updatePosition(mediaPath, !finished && std::isfinite(position) && position > 0 ? position : 0);
}

/**
 * @brief 共享窗口模式下，对已通过 OpeningScreen 打开的 Player 启动 Controller 主循环
 *
 * 与历史 playMedia() 的差异：
 * - Player 已经通过 OpeningScreen 调用 open(path, externalWindow) 打开过；
 * - Controller 用 init(UiContext&) 适配共享上下文；
 * - 窗口关闭由共享窗口的 should-close 决定，而不是 Player 自己创建的窗口。
 *
 * @return 错误信息（空表示正常结束）
 */
static std::string playMediaShared(UiContext& ui, Player& player, const std::string& mediaPath) {
    LOG_INFO("Starting shared playback for: " + mediaPath);

    std::string errorMsg;
    player.setStateChangeCallback([](PlayerState s) {
        LOG_INFO(std::string("Player state -> ") + stateName(s));
    });
    player.setErrorCallback([&errorMsg](const std::string& err) {
        LOG_ERROR("Player error: " + err);
        if (errorMsg.empty()) errorMsg = err;
    });
    player.setPlaybackFinishedCallback([]() {
        LOG_INFO("Playback finished");
    });

    if (!startPlayback(mediaPath, player)) return "Failed to start playback";

    Window* window = player.getWindow();
    if (!window) {
        return "Player has no window";
    }

    auto controller = std::make_unique<Controller>(player, *window);
    if (!controller->init(ui)) {
        return "Failed to initialize UI";
    }

    controller->setMediaInfo(mediaPath);

    // 网页视频的 qualities / uploader / platform 等字段由 Controller::render 的
    // 「lazy pull」分支按需从 player.getLastExtractedInfo() 拉取（首帧命中），
    // 共享模式下 Player::open 末尾的 setQualities 钩子（controller_ 当时还是 null）
    // 因此被跳过；不需要在这里手动同步。

    player.setController(controller.get());
    LOG_INFO("========================================");
    LOG_INFO("Playback started. Keyboard: ? shortcuts / T tracks / ESC back");
    LOG_INFO("========================================");

    runWithHistory(player, *controller, mediaPath);

    controller->destroy();   // 共享模式：仅清状态，不拆 ImGui 后端
    player.close();          // 共享模式：cleanup 不销毁外部窗口

    return errorMsg;
}

/**
 * @brief 老 CLI 路径：Player 自建窗口；保留以兼容 ./FluxPlayer <file>
 *
 * 这条路径不经过 UiContext / HomeScreen / OpeningScreen，行为与重构前一致。
 */
static std::string playMediaCli(const std::string& mediaPath) {
    Config::getInstance().checkAndReload();
    LOG_INFO("[CLI] Playing media: " + mediaPath);

    Player player;
    std::string errorMsg;
    player.setStateChangeCallback([](PlayerState s) {
        LOG_INFO(std::string("Player state -> ") + stateName(s));
    });
    player.setErrorCallback([&errorMsg](const std::string& err) {
        LOG_ERROR("Player error: " + err);
        errorMsg = err;
    });
    player.setPlaybackFinishedCallback([]() { LOG_INFO("Playback finished"); });

    if (!player.open(mediaPath)) {
        return "Failed to open: " + mediaPath;
    }

    if (!startPlayback(mediaPath, player)) return "Failed to start playback";

    Window* window = player.getWindow();
    if (!window) return "Failed to create player window";

    auto controller = std::make_unique<Controller>(player, *window);
    if (!controller->init()) return "Failed to initialize UI";

    controller->setMediaInfo(mediaPath);

    player.setController(controller.get());
    runWithHistory(player, *controller, mediaPath);
    controller->destroy();
    player.close();
    return errorMsg;
}

/**
 * @brief 程序主入口
 */
namespace {
volatile std::sig_atomic_t offlineExportInterrupted = 0;
#if defined(__APPLE__) || defined(_WIN32)
// 仅在 GUI 首页启动，退出时取消并回收；不拖慢命令行直接打开或离线任务。
struct ExtractorWarmup {
    std::atomic<bool> stop{false};
    std::thread worker;
    ExtractorWarmup() {
        try {
            worker = std::thread([this] {
                try { StreamExtractor::warmup(stop); }
                catch (const std::exception&) { LOG_WARN("yt-dlp warmup skipped"); }
            });
        } catch (const std::system_error&) { LOG_WARN("yt-dlp warmup unavailable"); }
    }
    ~ExtractorWarmup() {
        stop.store(true);
        if (worker.joinable()) worker.join();
    }
};
#endif
void interruptOfflineExport(int) { offlineExportInterrupted = 1; }
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    MainThreadCom mainThreadCom;
    // MinGW 的窄 argv 使用系统代码页；FFmpeg/文件系统边界统一使用 UTF-8。
    std::vector<std::string> utf8Args;
    std::vector<char*> utf8Argv;
    int wideArgc = 0;
    if (auto wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc)) {
        for (int i = 0; i < wideArgc; ++i) utf8Args.push_back(std::filesystem::path(wideArgv[i]).u8string());
        LocalFree(wideArgv);
        for (auto& arg : utf8Args) utf8Argv.push_back(arg.data());
        utf8Argv.push_back(nullptr);
        argc = wideArgc; argv = utf8Argv.data();
    }
    // 必须早于 Config::load()：配置加载本身会记录日志，晚附着会丢失启动阶段输出。
    attachParentConsoleForLogging();
#else
    // 网络连接关闭时由 FFmpeg / curl 按 EPIPE 处理，避免 SIGPIPE 终止进程。
    signal(SIGPIPE, SIG_IGN);
#endif
    Config::getInstance().load();

    const auto cfg = Config::getInstance().get();
    LogLevel logLevel = LogLevel::LOG_INFO;
    if      (cfg.logLevel == "DEBUG") logLevel = LogLevel::LOG_DEBUG;
    else if (cfg.logLevel == "INFO")  logLevel = LogLevel::LOG_INFO;
    else if (cfg.logLevel == "WARN")  logLevel = LogLevel::LOG_WARN;
    else if (cfg.logLevel == "ERROR") logLevel = LogLevel::LOG_ERROR;
    Logger::getInstance().setLogLevel(logLevel);
#ifdef ENABLE_TCP_LOG
    Logger::getInstance().enableTcpLog(cfg.tcpLogPort);
#endif
    LOG_INFO("=== FluxPlayer V2 Starting ===");
#ifdef _WIN32
    if (FAILED(mainThreadCom.result)) {
        char code[16];
        std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(mainThreadCom.result));
        LOG_ERROR(std::string("Main thread COM STA initialization failed: ") + code);
        return 1;
    }
    LOG_INFO("Main thread COM STA initialized for WebView2");
#endif

    if (!SkinManager::instance().initialize(cfg.skinId, cfg.skinHotReload)) {
        std::string err = SkinManager::instance().lastError();
        if (!err.empty()) LOG_WARN("Skin initialization fell back: " + err);
    }

    avformat_network_init();
    { AVDictionary* d = nullptr; av_dict_set(&d, "x", "x", 0); av_dict_free(&d); }

    if (!glfwInit()) {
        LOG_ERROR("Failed to initialize GLFW");
        return -1;
    }

    int rc = 0;
    do {
        // 无窗口离线导出入口，复用生产导出器，不创建播放上下文。
        if (argc >= 2 && std::string(argv[1]) == "--sr-export") {
            if (argc < 6) {
                LOG_ERROR("Usage: FluxPlayer --sr-export INPUT OUTPUT_DIR WIDTH HEIGHT [auto|4] [cpu|auto] [preserve-sar|square-sar] [copy-audio|aac] [TRUSTED_MODEL.onnx] [--hardware-encode|--software-encode] (WIDTH=HEIGHT=0: native output)");
                rc=1;break;
            }
            try {
                SuperResolutionJob job;
                job.hardwareDecode=cfg.hwaccel;
                int positional=argc;
                const std::string last=argv[argc-1];
                if (argc>6 && (last=="--hardware-encode" || last=="--software-encode")) {
                    job.hardwareEncode=last=="--hardware-encode";
                    --positional;
                }
                if (positional>11) throw std::invalid_argument("Unexpected SR export argument");
                job.input=argv[2];job.outputDirectory=argv[3];job.outputWidth=std::stoi(argv[4]);job.outputHeight=std::stoi(argv[5]);
                job.nativeOutput=job.outputWidth==0 && job.outputHeight==0;
                job.scale=positional>6 && std::string(argv[6])!="auto"?std::stoi(argv[6]):4;job.cpu=positional>7 && std::string(argv[7])=="cpu";
                job.preserveSourceSar=positional>8 && std::string(argv[8])=="preserve-sar";
                if(positional>9) {
                    const std::string mode=argv[9];
                    if(mode!="copy-audio" && mode!="aac")throw std::invalid_argument("Audio mode must be copy-audio or aac");
                    job.transcodeAudio=mode=="aac";
                }
                job.externalModel=positional>10;
                if (!job.externalModel && job.scale!=4)
                    throw std::invalid_argument("Only native x4 is bundled; use WIDTH/HEIGHT for final output size");
                job.model=job.externalModel?argv[10]:Config::getResourcePath("models/realesrgan/realesr-general-x4v3.onnx");
                job.runtime=VideoSuperResolutionExporter::defaultRuntimePath();
                VideoSuperResolutionExporter exporter;
                offlineExportInterrupted=0;
                const auto previousSignal=std::signal(SIGINT,interruptOfflineExport);
                exporter.start(job);
                while(exporter.status().running) {
                    if(offlineExportInterrupted)exporter.cancel();
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                std::signal(SIGINT,previousSignal);
                const auto result=exporter.status();
                LOG_INFO("Offline export: "+result.phase+" / "+result.output+" / "+result.error);
                rc=result.phase=="done"?0:1;
            } catch(const std::exception& e) {LOG_ERROR(e.what());rc=1;}
            break;
        }
        // ── CLI 模式：保留老路径 ──
        if (argc >= 2) {
            std::string mediaPath = argv[1];
            LOG_INFO("CLI mode: " + mediaPath);
            std::string err = playMediaCli(mediaPath);
            if (!err.empty()) LOG_WARN("CLI playback ended with error: " + err);
            break;
        }

        // ── GUI 模式：共享 UiContext ──
        UiContext ui;
        auto [w, h] = Window::clampToPrimaryMonitor(cfg.windowWidth, cfg.windowHeight, true);
        if (!ui.init(w, h, "FluxPlayer")) {
            LOG_ERROR("Failed to initialize shared UiContext");
            rc = -1;
            break;
        }

        std::string lastError;
        std::string pendingPath;
#if defined(__APPLE__) || defined(_WIN32)
        ExtractorWarmup extractorWarmup;
#endif

        while (!ui.shouldClose()) {
            Config::getInstance().checkAndReload();

            // ── 1) HomeScreen ──
            HomeScreen home(ui);
            if (!home.init()) {
                LOG_ERROR("HomeScreen init failed");
                break;
            }
            if (!lastError.empty()) {
                home.setErrorMessage(lastError);
                lastError.clear();
            }
            HomeScreenResult hr = home.run();
            home.destroy();

            if (hr.shouldQuit || ui.shouldClose()) break;

            // ── 设置界面（空壳 Controller，无媒体，关闭后回 HomeScreen） ──
            if (hr.openSettings) {
                Player dummyPlayer;
                Controller settingsCtrl(dummyPlayer, *ui.window());
                if (!settingsCtrl.init(ui)) {
                    LOG_ERROR("Settings controller init failed");
                    break;
                }
                settingsCtrl.openSettingsDialog(true);   // 仅设置：不画播放器底栏

                while (!ui.shouldClose() && settingsCtrl.isSettingsDialogOpen()) {
                    ui.window()->pollEvents();

                    UiContext::beginFrame();

                    settingsCtrl.render();

                    ImGui::Render();
                    int dispW, dispH;
                    glfwGetFramebufferSize(ui.window()->getGLFWWindow(), &dispW, &dispH);
                    glViewport(0, 0, dispW, dispH);
                    auto sk = SkinManager::instance().current();
                    if (sk) glClearColor(sk->colors.bgVoid.r, sk->colors.bgVoid.g,
                                         sk->colors.bgVoid.b, 1.0f);
                    else    glClearColor(0.07f, 0.07f, 0.09f, 1.0f);
                    glClear(GL_COLOR_BUFFER_BIT);
                    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                    ui.window()->swapBuffers();
                }

                settingsCtrl.destroy();
                continue;  // 回 HomeScreen
            }

            // ── 视频合并界面（不进入 Player 流程，结束后回 HomeScreen） ──
            if (hr.openMerge) {
                MergeScreen merge(ui);
                if (!merge.init()) {
                    LOG_ERROR("MergeScreen init failed");
                    break;
                }
                MergeScreenResult mr = merge.run();
                merge.destroy();
                if (mr.shouldQuit || ui.shouldClose()) break;
                continue;  // 回到 HomeScreen
            }

            // 离线超分为独立工具，不创建 Player 或 OpeningScreen。
            if (hr.openSuperResolution) {
                SuperResolutionScreen screen(ui);
                if (!screen.init()) {
                    lastError = "Super resolution UI is unavailable in this skin or failed to initialize";
                    continue;
                }
                const auto result = screen.run();
                screen.destroy();
                if (result.shouldQuit || ui.shouldClose()) break;
                pendingPath = result.mediaPath;
                if (pendingPath.empty()) continue;
            } else {
                pendingPath = hr.mediaPath;
            }

            if (pendingPath.empty()) continue;

            // ── 2) OpeningScreen + Player（共享窗口同步打开） ──
            Player player;
            OpeningScreen opening(ui, player);
            OpeningResult oR = opening.run(pendingPath);
            if (oR.windowClosed) break;
            if (oR.cancelled) continue;
            if (!oR.success) {
                LOG_WARN("OpeningScreen failed: " + oR.errorMessage);
                // Raw resolver errors may contain credentials in a URL. Keep them out of the UI.
                lastError = "Could not open the media. Check the file or link and try again.";
                continue;  // 回 HomeScreen 显示错误
            }

            // ── 3) Controller 主循环（共享 ImGui ctx） ──
            std::string err = playMediaShared(ui, player, pendingPath);
            if (!err.empty()) lastError = err;
            // 播放结束返回主界面时，恢复固定的 HomeScreen 窗口尺寸
            glfwSetWindowSize(ui.window()->getGLFWWindow(), w, h);
        }

        ui.destroy();
    } while (false);

    SkinManager::instance().shutdown();
    glfwTerminate();
    LOG_INFO("=== FluxPlayer Stopped Successfully ===");
    return rc;
}
