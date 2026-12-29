#include "FluxPlayer/ui/PlaybackHost.h"
#ifdef FLUX_RECORD_PROBE
#include "RecordMetrics.h"
#endif
#include <filesystem>
#include <fstream>
#include "FluxPlayer/core/StateManager.h"
#include "FluxPlayer/core/Player.h"
#ifdef FLUX_SEEK_PROBE
#include "../../tests/integration/SeekTrace.h"
#endif
#include "FluxPlayer/core/TimeUtils.h"
#include "FluxPlayer/core/ClockController.h"
#include "FluxPlayer/core/QueueManager.h"
#include "FluxPlayer/core/VideoScheduler.h"
#include "FluxPlayer/utils/Screenshot.h"
#include "FluxPlayer/utils/HistoryThumbnail.h"
#include "FluxPlayer/core/AVSync.h"
#include "FluxPlayer/core/MediaInfo.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/ui/Controller.h"
#include "FluxPlayer/ui/PlaybackShortcuts.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include <imgui.h>
#include "FluxPlayer/renderer/GLRenderer.h"
#include "FluxPlayer/decoder/Demuxer.h"
#include "FluxPlayer/decoder/VideoDecoder.h"
#include "FluxPlayer/decoder/Frame.h"
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/audio/AudioOutput.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Timer.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/AtomicFile.h"
#include "FluxPlayer/utils/HardwareInfo.h"
#include "FluxPlayer/utils/PathUtils.h"
#include "FluxPlayer/ui/Toast.h"
#include "FluxPlayer/ui/ScreenshotEffect.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <thread>
#include <chrono>
#include <cstring>
#include <cmath>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
}

namespace FluxPlayer {

namespace {
std::string shortcutPath() {
    return Config::getAppDataDir() + "/shortcut-step.txt";
}
} // namespace

void PlaybackHost::showSeekWarning() {
    seekWarningUntil_ = glfwGetTime() + 2.0;
}

bool PlaybackHost::renderShortcutHelp(Player& player) {
    auto* host = player.host_.get();
    if (!host) return false;
    const bool warning = glfwGetTime() < host->seekWarningUntil_;
    if (!host->shortcutHelp_ && !warning) return false;
    const bool zh = isChineseUi();
    const auto size = ImGui::GetIO().DisplaySize;
    if (warning) {
        ImGui::SetNextWindowPos({size.x * 0.5f, size.y * 0.15f}, ImGuiCond_Always, {0.5f, 0.0f});
        if (ImGui::Begin("##SeekUnavailable", nullptr, ImGuiWindowFlags_NoDecoration |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImGui::TextUnformatted(zh ? "当前媒体不支持跳转" : "Seeking unavailable for this media");
        }
        ImGui::End();
    }
    if (!host->shortcutHelp_) return false;
    ImGui::SetNextWindowPos({size.x * 0.5f, size.y * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSizeConstraints({0, 0}, size);
    if (ImGui::Begin(zh ? "快捷键###PlaybackHelp" : "Shortcuts###PlaybackHelp", &host->shortcutHelp_,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoCollapse)) {
        if (!host->canSeekByKey()) {
            ImGui::TextUnformatted(host->isLiveSource() ? (zh ? "直播：不支持跳转" : "Live: no seeking")
                                                        : (zh ? "当前媒体不支持跳转" : "Seeking unavailable"));
        } else {
            ImGui::TextUnformatted(zh ? "点播  左 / 右" : "VOD  Left / Right");
            ImGui::SameLine();
            int step = host->shortcutStep_;
            ImGui::RadioButton("5 s", &step, KeyMap::kDefaultStep);
            ImGui::SameLine();
            ImGui::RadioButton("16 s", &step, 16);
            if (step != host->shortcutStep_) {
                host->shortcutStep_ = step;
                host->shortcutSaveFailed_ = !writeFileAtomically(shortcutPath(), std::to_string(step) + "\n");
            }
            if (host->shortcutSaveFailed_)
                ImGui::TextUnformatted(zh ? "保存失败，仅本次生效" : "Save failed; session only");
            ImGui::Text(zh ? "Shift + 左 / 右  %d 秒" : "Shift + Left / Right  %d s", KeyMap::kLargeStep);
        }
        ImGui::Separator();
        ImGui::TextUnformatted(zh ? "Space  播放 / 暂停    F  全屏\n"
                                    "上 / 下  音量    M  静音\n"
                                    "T  轨道与字幕    D  弹幕    P  截图\n"
                                    "I  媒体信息    S  统计\n"
                                    "H  控制栏    ?  快捷键\n"
                                    "Esc  关闭浮层 / 退出全屏 / 结束播放"
                                  : "Space  Play / pause    F  Fullscreen\n"
                                    "Up / Down  Volume    M  Mute\n"
                                    "T  Tracks & subtitles    D  Danmaku    P  Screenshot\n"
                                    "I  Media info    S  Stats\n"
                                    "H  Controls    ?  Shortcuts\n"
                                    "Esc  Close overlay / leave fullscreen / end playback");
    }
    ImGui::End();
    return true;
}

bool PlaybackHost::isLiveSource() const { return player_.isLiveStream_; }
bool PlaybackHost::canSeekByKey() const { return player_.canSeekMedia(); }

PlaybackHost::PlaybackHost(Player& player) : player_(player) {
    toastManager_ = std::make_unique<ToastManager>();
    screenshotEffect_ = std::make_unique<ScreenshotEffect>();
 }
PlaybackHost::~PlaybackHost() = default;
void PlaybackHost::run(Player& player, const std::string& historyPath) { player.host_->drive(historyPath); }
void Player::run() { PlaybackHost::run(*this); }
Window* Player::getWindow() const { return host_->window_; }
ToastManager* Player::getToastManager() const { return host_->toastManager_.get(); }
void Player::setController(Controller* controller) { host_->controller_ = controller; }

bool Player::open(const std::string& filePath, Window* externalWindow) {
    // 先验证状态，拒绝重复 open 时不能覆盖当前窗口借用关系。
    if (!externalWindow || externalWindow == host_->ownedWindow_.get() ||
        (stateManager_->current() != PlayerState::IDLE &&
         stateManager_->current() != PlayerState::STOPPED)) return false;
    // 清理旧会话（包括依赖旧 GL 上下文的资源），再安装新的借用窗口。
    if (host_->window_ || session_.demuxer_) close();
    host_->window_ = externalWindow;
    return open(filePath); // 失败时也由 close/析构回收资源，绝不 delete 借用窗口
}

void Player::setBrightness(float brightness) {
    const float clamped = std::clamp(brightness, 0.25f, 2.0f);
    brightness_.store(clamped, std::memory_order_relaxed);
    // Controller 与 OpenGL 渲染都在主线程；这里不跨线程调用 GL，只更新 renderer 缓存。
    if (host_->renderer_) host_->renderer_->setBrightness(clamped);
}

void Player::applyPictureSettings() {
    const auto settings = Config::getInstance().get();
    PictureSettings picture;
    parsePicturePreset(settings.picturePreset.c_str(), picture.preset);
    parseViewportMode(settings.aspectMode.c_str(), picture.aspectMode);
    parseScalerKind(settings.pictureScaler.c_str(), picture.scaler);
    picture.lockAspectOnResize = settings.lockAspectOnResize;
    picture.hdrToneMap = settings.hdrToneMap;
    picture.targetPeakNits = static_cast<float>(settings.targetPeakNits);
    picture.colorTemperature = static_cast<float>(settings.colorTemperature);
    picture.gamma = static_cast<float>(settings.pictureGamma);
    picture.saturation = static_cast<float>(settings.pictureSaturation);
    picture.dither = static_cast<float>(settings.pictureDither);
    if (host_->renderer_) host_->renderer_->setPictureSettings(picture);

    // 窗口比例锁定与渲染无关，但同样来自这一份配置：视频尺寸未知时先取消约束，
    // 否则会拿 0/0 去约束窗口。
    if (host_->window_) {
        if (picture.lockAspectOnResize && !audioOnly_ && videoWidth_ > 0 && videoHeight_ > 0) {
            host_->window_->setAspectConstraint(videoWidth_, videoHeight_);
        } else {
            host_->window_->clearAspectConstraint();
        }
    }
}

void PlaybackHost::populateStats(PlayerStats& stats) const {
    if (renderer_) {
        // 统计面板展示的是渲染器当前实际画面来源，而不是仅依据配置项推断。
        // 这样硬件互操作已初始化、但当前帧因格式变化走了软件路径时，
        // “Hardware/Zero-copy” 会立即变为未启用，避免给排障造成误导。
        stats.videoFramePresented = videoFramePresented_;
        stats.hardwareDecodeFallback = decodeFallback_;
        stats.hardwareInteropReady = renderer_->isHardwareInteropReady();
        stats.hardwareFrameActive = videoFramePresented_ && renderer_->isHardwareFrameActive();
        stats.zeroCopyActive = stats.hardwareInteropReady && stats.hardwareFrameActive;
        if (stats.hardwareFrameActive) {
            stats.hardwareBackend = renderer_->hardwareBackendName();
            stats.hardwareDevice = renderer_->hardwareDeviceName();
            stats.zeroCopyMode = renderer_->zeroCopyModeName();
        }
    }
}

void PlaybackHost::uploadCover(const uint8_t* pixels, int width, int height) {
    renderer_->renderStaticImage(pixels, width, height);
}

void PlaybackHost::drive(const std::string& historyPath) {
    if (!window_) {
        LOG_ERROR("Window not initialized");
        return;
    }

    LOG_INFO("Entering main loop");

    HistoryThumbnail thumbnail(historyPath, player_.duration_);
    // 外层循环用于支持循环播放
    bool shouldLoop = true;
    while (shouldLoop) {
        FPSCounter fpsCounter;
        Timer timer;
        timer.start();

        double lastFrameTime = 0.0;
        double lastRenderTime = 0.0;  // 上一帧的真实渲染时间（用于 deltaTime 计算）
        double lastPrint = 0.0;       // 上次打印状态的时间（随 timer 重置）
        size_t lastBytesRead = 0;     // 上次统计码率时的累计字节数

        while (!window_->shouldClose() && !player_.shouldQuit_.load()) {
            if (!player_.tick()) break;
#ifdef FLUX_RECORD_PROBE
            if (RecordMetrics::tick(player_.session_.queueManager_->videoPacketQueue(),
                                    player_.session_.queueManager_->audioPacketQueue(),
                                    player_.audioUnderrunCount_.load(), player_.droppedFrames_.load())) {
                player_.quit();
                break;
            }
#endif
            double currentTime = timer.getElapsedSeconds();

            // 更新截图效果动画（在渲染之前更新状态）
            float deltaTime = static_cast<float>(currentTime - lastRenderTime);
            if (screenshotEffect_) {
                screenshotEffect_->update(deltaTime);
            }
            lastRenderTime = currentTime;

            int64_t frameSeekStartNs = -1;
            const auto generation = player_.seekState_.generation();
            // 纯音频模式渲染静态封面，视频模式从队列取帧渲染
            if (player_.audioOnly_) {
                renderer_->clear(0.0f, 0.0f, 0.0f, 1.0f);
                if (renderer_->hasValidTexture()) renderer_->renderCachedFrame();
            } else {
                // 正常渲染视频帧（背景持续播放）
                frameSeekStartNs = renderVideoFrame(lastFrameTime, thumbnail);

                // 截图效果激活时，在视频之上叠加截图动画
                // 注意：由于单纹理限制，叠加的实际是"上一帧"，但视觉差异可忽略
                if (screenshotEffect_ && screenshotEffect_->isActive()) {
                    if (renderer_->hasValidTexture()) {
                        renderer_->renderCachedFrameWithTransform(
                            screenshotEffect_->getScale(),
                            screenshotEffect_->getOffsetX(),
                            screenshotEffect_->getOffsetY(),
                            screenshotEffect_->getAlpha()
                        );
                    }
                }
            }

            // 调用渲染回调（用于渲染 UI，包括 Toast）
            if (player_.renderCallback_) {
                player_.renderCallback_();
            }

            // 更新 Toast 通知状态（渲染已在 Controller 中完成）
            if (toastManager_) {
                toastManager_->update(deltaTime);
            }

            // 交换缓冲区并处理事件
            window_->swapBuffers();
            if (frameSeekStartNs >= 0 && (player_.firstVideoFrameStartNs_ || frameSeekStartNs)) {
                const auto presentedNs = steadyNowNs();
#ifdef FLUX_SEEK_PROBE
                Probe::present(frameSeekStartNs, presentedNs, lastFrameTime);
#endif
                if (player_.firstVideoFrameStartNs_) {
                    LOG_INFO("Playback first video frame: pts=" + std::to_string(lastFrameTime) +
                             ", elapsedMs=" + std::to_string((presentedNs - player_.firstVideoFrameStartNs_) / 1'000'000));
                    player_.firstVideoFrameStartNs_ = 0;
                }
                if (frameSeekStartNs) {
                    // 同一主线程在交换之后确认，不以解码入队或 draw 调用代替呈现。
                    if (player_.seekState_.markPresented(generation)) {
                        const auto timing = player_.seekState_.finishTiming(generation, frameSeekStartNs, presentedNs, lastFrameTime);
                        if (!timing.empty()) LOG_INFO(timing);
                        if (!player_.hasAudioStream_)
                            player_.session_.clockController_->avSync()->seekTo(lastFrameTime);
                        player_.checkSeekProgress();
                    }
                    LOG_INFO("Seek first video frame: target=" + std::to_string(player_.session_.clockController_->getDecodeTargetPTS()) +
                             ", pts=" + std::to_string(lastFrameTime) +
                             ", elapsedMs=" + std::to_string((presentedNs - frameSeekStartNs) / 1'000'000));
                }
            }
            window_->pollEvents();
            if (auto target = seekBatch_.takeDue(glfwGetTime()); target && !player_.shouldQuit_.load()) {
                if (!canSeekByKey() || !player_.seek(*target)) showSeekWarning();
            }

            // 更新 FPS
            fpsCounter.update();
            player_.currentFPS_.store(fpsCounter.getFPS());

            // 截图效果激活时，限制主循环帧率为 60fps 以保证动画流畅
            // 正常播放时由视频帧同步控制帧率，但截图动画需要独立的高帧率
            if (screenshotEffect_ && screenshotEffect_->isActive()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }

            // 每秒打印一次状态
            player_.updatePlaybackStats(currentTime, lastPrint, lastBytesRead);

            player_.finishTick();
        }

        // GLFW 右上角关闭按钮只会设置窗口的 should-close 标志，并不会经过
        // Player::quit()，因此原来的 player_.shouldQuit_ 仍可能是 false。下面的线程回收会先
        // abort 队列再 join demux 线程；如果不在这里同步退出意图，demux 线程会继续
        // 读完整个文件，并在 EOF 停泊循环里永久等待 seek，最终让主线程卡在 join()。
        //
        // 自然 EOF 和 ESC 退出已经会设置 player_.shouldQuit_，重复 store(true) 是幂等的。
        // 在调用播放完成回调前完成同步，还能保证回调之后的所有收尾路径看到一致状态。
        if (window_->shouldClose()) {
            LOG_INFO("Window close requested, stopping playback workers");
            player_.userStopped_.store(true);
            player_.shouldQuit_.store(true);
        }

        if (player_.userStopped_.load()) requestClose();
        LOG_INFO("Exiting main loop");

        // 读超时/永久错误不能触发正常完成或自动循环，回调留在主线程。
        const int inputError = player_.inputReadFailure_.exchange(0);
        if (inputError != 0) {
            player_.setState(PlayerState::ERRORED);
            char errorText[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(inputError, errorText, sizeof(errorText));
            player_.triggerError("Input read failed: " + std::string(errorText));
        } else if (player_.getState() != PlayerState::ERRORED && player_.playbackFinishedCallback_) {
            player_.playbackFinishedCallback_();
        }

        // 检查是否需要循环播放
        if (!player_.handleLoopRestart()) {
            // 非循环：可能是自然 EOF、ESC 或窗口关闭。统一停止音频输出并回收 worker，
            // 使 run() 返回时不再有后台线程访问 Player 的队列和时钟。
            player_.shutdownWorkersAfterRun();
            player_.notifyRecordingErrors();
            shouldLoop = false;
        }
    }
}

/**
 * run() 辅助函数：从队列获取视频帧并渲染
 * 处理预缓冲等待、seek 期间暂停渲染、基于主时钟的帧调度、
 * 硬件/软件解码帧格式判断、暂停状态复用 GPU 纹理等逻辑
 */
int64_t PlaybackHost::renderVideoFrame(double& lastFrameTime, HistoryThumbnail& thumbnail) {
    const auto state = player_.stateManager_->current();
    auto seekStarted = player_.seekFirstFrameStartNs_.load();
    const bool presentSeekFrame = seekStarted != 0 &&
        player_.seekState_.demuxReady() && player_.seekState_.videoAligned() &&
        !player_.session_.clockController_->isDecodingToTarget();
    if (state == PlayerState::PLAYING || (state == PlayerState::PAUSED && presentSeekFrame)) {
        if (player_.prebuffering_.load() && !presentSeekFrame) {
            renderer_->clear(0.0f, 0.0f, 0.0f, 1.0f);
            return -1;
        }
        Frame selected;
        double waitSeconds = 0.0;
        const auto* queue = player_.session_.queueManager_->videoFrameQueue();
        const auto epoch = queue->outputTag(0).epoch;
        const bool hasFrame = player_.selectVideoFrame(selected, seekStarted, presentSeekFrame,
                                                       lastFrameTime, waitSeconds);
        if ((!screenshotEffect_ || !screenshotEffect_->isActive()) && waitSeconds > 0.001) {
            const int waitMs = static_cast<int>(std::min(waitSeconds * 800.0, 20.0));
            if (waitMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
        }
        // A flush during the wait invalidates even a safely retained hardware reference.
        Frame* frame = hasFrame && queue->outputTag(0).epoch == epoch ? &selected : nullptr;
        if (frame) {
            double framePTS = frame->getPTS();
            if (!player_.isLiveStream_ && player_.duration_ > 0.0 && std::isfinite(framePTS)) {
                framePTS = std::max(0.0, std::min(framePTS, player_.duration_));
            }

            // 第一帧到来时，如果分辨率从 demux 阶段的 0x0 变为实际值，resize 窗口
            AVFrame* avFrameCheck = frame->getAVFrame();
            if (avFrameCheck && avFrameCheck->width > 0 && avFrameCheck->height > 0 &&
                (player_.videoWidth_ != avFrameCheck->width || player_.videoHeight_ != avFrameCheck->height)) {
                player_.videoWidth_ = avFrameCheck->width;
                player_.videoHeight_ = avFrameCheck->height;
                auto [cw, ch] = Window::clampToPrimaryMonitor(player_.videoWidth_, player_.videoHeight_);
                if (cw != player_.videoWidth_ || ch != player_.videoHeight_) {
                    double s = std::min(static_cast<double>(cw) / player_.videoWidth_,
                                        static_cast<double>(ch) / player_.videoHeight_);
                    cw = static_cast<int>(player_.videoWidth_ * s);
                    ch = static_cast<int>(player_.videoHeight_ * s);
                }
                glfwSetWindowSize(window_->getGLFWWindow(), cw, ch);
                LOG_INFO("Window resized to match video: " + std::to_string(cw) + "x" + std::to_string(ch));
            }

            // 检查 PTS 有效性，无效时不更新时钟。估算帧 PTS 单调累加，仍可驱动时钟
            bool validPTS = (std::isfinite(framePTS) &&
                            framePTS > -1e15 && framePTS < 1e15);
            // 归一化后的 PTS（包括 discontinuity smoothing / 无 PTS 估算）已经是权威连续
            // 时间轴。渲染真实帧时始终更新 VClock；是否 estimated 仅用于诊断，不应让
            // VClock 长期停住后再突然跳跃。
            if (validPTS) {
                player_.session_.clockController_->avSync()->updateVideoClock(framePTS);
                lastFrameTime = framePTS;
            }

            // 渲染帧
            renderer_->clear(0.0f, 0.0f, 0.0f, 1.0f);
            AVFrame* avFrame = frame->getAVFrame();
            // 完整色彩描述：矩阵、量化范围、传递函数（PQ/HLG）、原色。
            // 传递函数与原色是 HDR 能否正确的关键：缺了它们，PQ 码值会被当 SDR
            // 直接截断，高光整片压成纯白——这是旧版本最明显的画质问题。
            const ColorInfo colorInfo = resolveColorInfo(avFrame, nullptr, avFrame->width);

            // 将完整 AVFrame 交给渲染器。硬件帧的 data[] 是原生 GPU 句柄，
            // 不能按 CPU plane 解引用；GLRenderer 会按像素格式分派到
            // D3D11/WGL 或 VideoToolbox/IOSurface 的零 CPU 拷贝路径。
            if (renderer_->renderFrame(avFrame, colorInfo)) {
                // 只有画面真正提交后才推进最后渲染 PTS，避免互操作异常时
                // 进度条继续前进而画面停在旧帧。
                videoFramePresented_ = true;
                // 以本次成功提交的画面为准，预览解码和用户之后修改的开关不影响主播放。
                const bool fallback = player_.session_.videoDecoder_->hardwareRequested() &&
                                      !renderer_->isHardwareFrameActive();
                if (fallback != decodeFallback_) {
                    decodeFallback_ = fallback;
                    toastManager_->setDecodeFallback(fallback);
                }
                player_.lastRenderedPTS_.store(framePTS);
                thumbnail.offer(avFrame, framePTS);
                if (presentSeekFrame && player_.seekFirstFrameStartNs_.compare_exchange_strong(seekStarted, 0)) {
#ifdef FLUX_SEEK_PROBE
                    if (Probe::current && Probe::current->t0 == seekStarted)
                        Probe::current->draw = steadyNowNs();
#endif
                    return seekStarted;
                }
                return 0;
            }
        } else {
            // 队列为空或正在 seek：复用 GPU 纹理中的帧数据，避免重复上传
            renderer_->clear(0.0f, 0.0f, 0.0f, 1.0f);
            if (renderer_->hasValidTexture()) {
                renderer_->renderCachedFrame();
            }
            // 队列短空时只复用最后纹理，不再把 VClock 强制写成 AClock。旧做法会让
            // VClock 先前跳，真实视频恢复后又被较旧 PTS 覆盖，日志中出现 30→27、41→35
            // 的倒退，并触发后续集中追帧。渲染到真实帧时再更新视频时钟。
        }
    } else {
        // 暂停或其他非播放状态：复用 GPU 纹理中的帧数据
        renderer_->clear(0.0f, 0.0f, 0.0f, 1.0f);
        if (renderer_->hasValidTexture()) {
            renderer_->renderCachedFrame();
        }
    }
    return -1;
}

namespace {

/// 平台按键码 → 与窗口实现无关的快捷键枚举。
KeyMap::Key toKeyMapKey(int glfwKey) {
    switch (glfwKey) {
    case GLFW_KEY_ESCAPE: return KeyMap::Key::Escape;
    case GLFW_KEY_F:      return KeyMap::Key::F;
    case GLFW_KEY_SPACE:  return KeyMap::Key::Space;
    case GLFW_KEY_LEFT:   return KeyMap::Key::Left;
    case GLFW_KEY_RIGHT:  return KeyMap::Key::Right;
    case GLFW_KEY_UP:     return KeyMap::Key::Up;
    case GLFW_KEY_DOWN:   return KeyMap::Key::Down;
    case GLFW_KEY_M:      return KeyMap::Key::M;
    case GLFW_KEY_D:      return KeyMap::Key::D;
    case GLFW_KEY_T:      return KeyMap::Key::T;
    case GLFW_KEY_SLASH:  return KeyMap::Key::Slash;
    case GLFW_KEY_I:      return KeyMap::Key::I;
    case GLFW_KEY_S:      return KeyMap::Key::S;
    case GLFW_KEY_H:      return KeyMap::Key::H;
    case GLFW_KEY_P:      return KeyMap::Key::P;
    default:              return KeyMap::Key::Unknown;
    }
}

}  // namespace

bool PlaybackHost::initialize() {
    LOG_INFO("Initializing window and renderer");

    // 纯音频模式：使用固定窗口尺寸展示封面
    if (player_.audioOnly_) {
        player_.videoWidth_ = 480;
        player_.videoHeight_ = 480;
    }

    // 实时流在 demux 阶段分辨率未知（0x0），用默认值先建窗口，收到第一帧后 resize
    if (player_.videoWidth_ <= 0 || player_.videoHeight_ <= 0) {
        player_.videoWidth_ = 1280;
        player_.videoHeight_ = 720;
    }

    // 将视频原始分辨率限制在屏幕 80% 以内，保持宽高比
    auto [clampedW, clampedH] = Window::clampToPrimaryMonitor(player_.videoWidth_, player_.videoHeight_);
    if (clampedW != player_.videoWidth_ || clampedH != player_.videoHeight_) {
        // 按比例缩放，取较小的缩放因子
        double scale = std::min(static_cast<double>(clampedW) / player_.videoWidth_,
                                static_cast<double>(clampedH) / player_.videoHeight_);
        clampedW = static_cast<int>(player_.videoWidth_ * scale);
        clampedH = static_cast<int>(player_.videoHeight_ * scale);
        LOG_INFO("Window size clamped to screen: " + std::to_string(clampedW) + "x" + std::to_string(clampedH));
    }

    // 创建窗口（外部窗口模式下跳过创建，但需要 resize 适配内容尺寸）
    if (!window_) {
        ownedWindow_ = std::make_unique<Window>(clampedW, clampedH,
                                               "FluxPlayer - " + player_.filePath_);
        window_ = ownedWindow_.get();
        if (!window_->init()) {
            LOG_ERROR("Failed to initialize window");
            return false;
        }
    } else {
        // 共享窗口：调整尺寸以匹配视频/图片原始分辨率（保持宽高比，限制在屏幕80%以内）
        glfwSetWindowSize(window_->getGLFWWindow(), clampedW, clampedH);
    }

    // 设置键盘回调
    // 按键只做「意图」映射（见 PlaybackShortcuts）；执行侧留在播放核心，
    // 因为这些动作都要直接操作播放管线或已持有的 UI 对象。
    int configuredStep = KeyMap::kDefaultStep;
    std::ifstream(shortcutPath()) >> configuredStep;
    shortcutStep_ = KeyMap::seekStep(configuredStep, false);
    shortcutHelp_ = shortcutSaveFailed_ = false;
    seekWarningUntil_ = 0.0;
    seekBatch_ = {};
    window_->setKeyCallback([this](int key, int action, int mods) {
        if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
        if (mods & (GLFW_MOD_ALT | GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) return;
        const bool shift = (mods & GLFW_MOD_SHIFT) != 0;
        const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
        const KeyIntent intent = KeyMap::intentFor(toKeyMapKey(key), shift, action == GLFW_REPEAT, typing);
        switch (intent) {
        case KeyIntent::None:
            break;
        case KeyIntent::Back: {
            const bool dismissed = shortcutHelp_ || (controller_ && controller_->dismissOverlay());
            shortcutHelp_ = false;
            switch (KeyMap::backAction(dismissed, window_->isFullscreen())) {
            case KeyMap::BackAction::Dismissed: break;
            case KeyMap::BackAction::LeaveFullscreen: window_->setFullscreen(false); break;
            case KeyMap::BackAction::Quit: player_.quit(); break;
            }
            break;
        }
        case KeyIntent::ToggleHelp:
            shortcutHelp_ = !shortcutHelp_;
            break;
        case KeyIntent::ToggleDanmaku:
            if (controller_) controller_->toggleDanmaku();
            break;
        case KeyIntent::ToggleTracks:
            shortcutHelp_ = false;
            if (controller_) controller_->toggleTracks();
            break;
        case KeyIntent::VolumeUp:
        case KeyIntent::VolumeDown:
            player_.setVolume(player_.getVolume() + (intent == KeyIntent::VolumeUp ? 0.05f : -0.05f));
            break;
        case KeyIntent::ToggleMute:
            player_.setMute(!player_.isMuted());
            break;
        case KeyIntent::ToggleFullscreen:
            window_->setFullscreen(!window_->isFullscreen());
            break;
        case KeyIntent::TogglePlayPause:
            if (player_.isPlaying()) player_.pause();
            else if (player_.isPaused()) player_.resume();
            break;
        case KeyIntent::SeekBackward:
        case KeyIntent::SeekForward: {
            if (!canSeekByKey()) {
                showSeekWarning();
                break;
            }
            seekBatch_.add(intent, player_.getCurrentTime(), player_.duration_,
                           KeyMap::seekStep(shortcutStep_, shift), glfwGetTime());
            break;
        }
        case KeyIntent::ToggleMediaInfo:
            if (controller_) controller_->toggleMediaInfo();
            break;
        case KeyIntent::ToggleStats:
            if (controller_) controller_->toggleStats();
            break;
        case KeyIntent::ToggleUiVisible:
            if (controller_) controller_->toggleVisible();
            break;
        case KeyIntent::Screenshot:
            takeScreenshot();
            break;
        }
    });

    return initRenderer();
}

void PlaybackHost::takeScreenshot() {
    // 从视频队列的 keep-last 槽获取最后渲染帧的独立引用（不阻塞渲染线程，
    // 也不被并发 flush 影响）。leased 持有引用，saveFrame 期间数据有效。
    Frame leased;
    if (!(player_.session_.queueManager_->videoFrameQueue() && player_.session_.queueManager_->videoFrameQueue()->peekLastRef(leased))) {
        LOG_WARN("Screenshot: no frame available");
        if (toastManager_ && Config::getInstance().read(&Config::Settings::screenshotToast)) {
            ToastMessage msg;
            msg.type = ToastType::Warning;
            msg.title = "Screenshot unavailable";
            msg.content = "No video frame available";
            msg.detail = "Wait for video to start playing";
            msg.duration = 3.0f;
            toastManager_->show(msg);
        }
        return;
    }

    // 闪光动画是可选反馈（Config.screenshotFlash）；关闭时直接跳过，文件与音效/Toast 不受影响。
    const auto cfg = Config::getInstance().get();
    const bool flashEnabled = cfg.screenshotFlash;
    const bool shouldTriggerAnimation =
        flashEnabled && (!screenshotEffect_ || !screenshotEffect_->isActive());
    if (shouldTriggerAnimation && screenshotEffect_) screenshotEffect_->trigger();

    // 按格式分发：yuv/nv12 走原始 YUV 写出（无编码），png/jpg 走编码。
    std::string savedPath;
    if (cfg.screenshotFormat == "yuv" || cfg.screenshotFormat == "nv12") {
        savedPath = Screenshot::saveFrameYUV(&leased, cfg.screenshotDir, cfg.screenshotFormat);
    } else {
        savedPath = Screenshot::saveFrame(&leased, cfg.screenshotDir, cfg.screenshotFormat);
    }

    if (!(toastManager_ && cfg.screenshotToast)) return;

    ToastMessage msg;
    if (savedPath.empty()) {
        msg.type = ToastType::Error;
        msg.title = "Screenshot failed";
        msg.content = savedPath;
        msg.duration = 3.0f;
        toastManager_->show(msg);
        return;
    }

    msg.type = ToastType::Success;
    msg.title = "Screenshot saved";
    // 截断长路径，只保留文件名。
    if (savedPath.length() > 50) {
        const size_t lastSlash = savedPath.find_last_of("/\\");
        msg.content = lastSlash != std::string::npos
            ? ".../" + savedPath.substr(lastSlash + 1)
            : savedPath.substr(0, 47) + "...";
    } else {
        msg.content = savedPath;
    }

    // 追加文件大小与分辨率信息（读取失败时只显示大小缺失）。
    try {
        const auto fileSize = std::filesystem::file_size(savedPath);
        std::string sizeStr;
        if (fileSize < 1024) {
            sizeStr = std::to_string(fileSize) + " B";
        } else if (fileSize < 1024 * 1024) {
            sizeStr = std::to_string(fileSize / 1024) + " KB";
        } else {
            sizeStr = std::to_string(fileSize / (1024 * 1024)) + " MB";
        }
        const AVFrame* avFrame = leased.getAVFrame();
        msg.detail = avFrame
            ? std::to_string(avFrame->width) + "x" + std::to_string(avFrame->height) + " • " + sizeStr
            : sizeStr;
    } catch (...) {
        // 文件大小获取失败，忽略。
    }
    msg.duration = 3.0f;
    toastManager_->show(msg);
}


bool PlaybackHost::initRenderer() {
    glfwMakeContextCurrent(window_->getGLFWWindow());
    videoFramePresented_ = false;
    decodeFallback_ = false;
    toastManager_->setDecodeFallback(false);
    // 创建渲染器；旧硬件引用先在当前 GL 上下文释放。
    renderer_.reset();
    renderer_ = std::make_unique<GLRenderer>();
    if (!renderer_->init(player_.videoWidth_, player_.videoHeight_)) {
        LOG_ERROR("Failed to initialize renderer");
        return false;
    }
    renderer_->setBrightness(player_.brightness_.load(std::memory_order_relaxed));
    // 比例模式与去色带依赖这份缓存；漏掉这一句会让设置面板的改动在
    // 换片重建渲染器后悄悄退回默认值。
    player_.applyPictureSettings();

    if (player_.session_.videoDecoder_ && player_.session_.videoDecoder_->isHWAccelActive()) {
        const AVHWDeviceType deviceType = player_.session_.videoDecoder_->getHWDeviceType();
        if (!renderer_->initHardwareInterop(
                deviceType, player_.session_.videoDecoder_->getHWDeviceContext())) {
            // 原生互操作能力必须在 worker 启动前确定。若驱动不支持 WGL interop
            // 或当前 macOS OpenGL 上下文无法导入 IOSurface，就重建为软件解码器；
            // 绝不能保留硬解码，再在每帧执行 GPU->CPU->GPU 往返。
            if (!player_.session_.videoDecoder_->disableHardwareAcceleration()) {
                LOG_ERROR("Failed to fall back after zero-copy interop initialization failure");
                return false;
            }
            LOG_INFO("Video decoder is using software mode because zero-copy interop is unavailable");
        }
    }

    LOG_INFO("Window and renderer initialized successfully");
    return true;
}

void PlaybackHost::publishQualities() {
    // 同步画质列表到 Controller（网页视频专用）
    if (controller_ && !player_.lastPageUrl_.empty() && !player_.lastExtractedInfo_.qualities.empty()) {
        std::vector<Controller::QualityItem> qualities;
        for (const auto& q : player_.lastExtractedInfo_.qualities) {
            Controller::QualityItem item;
            item.formatId = q.formatId;
            item.label = q.label;
            qualities.push_back(item);
        }
        // 当前画质：如果有 selectedFormatId 则查找对应 label，否则取第一个（最高画质）
        std::string currentLabel;
        if (!player_.lastExtractedInfo_.selectedFormatId.empty()) {
            for (const auto& q : player_.lastExtractedInfo_.qualities) {
                if (q.formatId == player_.lastExtractedInfo_.selectedFormatId) {
                    currentLabel = q.label;
                    break;
                }
            }
        }
        if (currentLabel.empty() && !qualities.empty()) {
            currentLabel = qualities[0].label;
        }
        controller_->setQualities(qualities, currentLabel);

        // 同步网页视频扩展信息到 Controller
        controller_->setWebVideoInfo(
            player_.lastExtractedInfo_.uploader,
            player_.lastExtractedInfo_.platform,
            player_.lastExtractedInfo_.viewCount,
            player_.lastExtractedInfo_.uploadDate
        );
    }
}

void PlaybackHost::requestClose() {
    // 仅在 Player 拥有窗口时才让窗口 shouldClose=true（CLI 模式行为不变）。
    // 共享 UiContext 模式下，窗口归 main 持有，关闭它会让整个程序退出，
    // 而 Player::run 已经通过 player_.shouldQuit_ 自行退出循环。
    if (window_ && ownedWindow_) {
        glfwSetWindowShouldClose(window_->getGLFWWindow(), true);
    }
}

void PlaybackHost::releaseWindow() {
    if (renderer_ && window_ && window_->getGLFWWindow()) {
        glfwMakeContextCurrent(window_->getGLFWWindow());
    }

    // 清理组件；回调捕获 Player，借用窗口继续存活时也必须解除。
    if (window_) window_->setKeyCallback({});
    renderer_.reset();
    // 借用窗口从不进入 owning pointer，无需 release 补救。
    window_ = nullptr;
    ownedWindow_.reset();
}

void PlaybackHost::resetRenderer() {
    glfwMakeContextCurrent(window_->getGLFWWindow());
    renderer_.reset();
}

void PlaybackHost::notifyRecordingOverload(const char* message) {
    if (toastManager_) toastManager_->show({ToastType::Warning, "录制已停止", message});
}

void PlaybackHost::notifyRecordingFailure(bool video) {
    if (video) {
        if (toastManager_) toastManager_->show({ToastType::Error, "录像失败", "无法启动、写入或完成封口，请检查输出文件和日志。"});
    } else {
        if (toastManager_) toastManager_->show({ToastType::Error, "录音失败", "无法启动、写入或完成封口，请检查输出文件和日志。"});
    }
}

void PlaybackHost::notifyAudioUnavailable() {
    if (toastManager_) {
        ToastMessage message;
        message.type = ToastType::Warning;
        message.title = "Audio unavailable";
        message.content = "Continuing video without audio output";
        toastManager_->show(message);
    }
}

void PlaybackHost::notifyRecordingStopped() {
    if (toastManager_) {
        ToastMessage message;
        message.type = ToastType::Info;
        message.title = "Recording stopped";
        message.content = "Quality changed; start a new recording if needed";
        toastManager_->show(message);
    }
}

} // namespace FluxPlayer
