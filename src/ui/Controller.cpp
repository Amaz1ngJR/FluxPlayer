#include <glad/glad.h>
#include "DanmakuOverlay.h"
#include "MediaEngines.h"
#include "FluxPlayer/ui/Controller.h"
#include "FluxPlayer/utils/VideoFramePreviewer.h"
#include "FluxPlayer/core/Player.h"
#include "FluxPlayer/core/MediaInfo.h"
#include "../decoder/Mp4RangeCache.h"
#include "../utils/WebPreviewSource.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/ui/UiContext.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/ui/SkinRenderer.h"
#include "FluxPlayer/ui/FluxUI/ImGuiBackend.h"
#include "FluxPlayer/ui/Toast.h"
#include "FluxPlayer/ui/SettingsSchema.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/ui/PlaybackHost.h"
#include "FluxPlayer/subtitle/ExternalSubtitle.h"
#include "FluxPlayer/subtitle/SubtitleManager.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/Downloader.h"
#include "FluxPlayer/utils/HardwareInfo.h"

#include <tinyfiledialogs.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <GLFW/glfw3.h>

#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <vector>
#include <filesystem>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace FluxPlayer {

namespace {

/// 在系统文件管理器中打开目录。路径由调用方保证可信（来自 Config）；
/// 为防 shell 注入，路径中含双引号时直接拒绝。
void openInFileManager(const std::string& path) {
    if (path.find('"') != std::string::npos) {
        LOG_WARN("openInFileManager: refused path containing double quote: " + path);
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
#if defined(__APPLE__)
    std::string cmd = "open \"" + path + "\"";
#elif defined(_WIN32)
    std::string cmd = "explorer \"" + path + "\"";
#else
    std::string cmd = "xdg-open \"" + path + "\"";
#endif
    LOG_INFO("Opening folder: " + cmd);
    std::system(cmd.c_str());
}

ImVec4 skinAlpha(const SkinColor& color, float alphaMultiplier = 1.0f) {
    ImVec4 out = ToImVec4(color);
    out.w *= alphaMultiplier;
    return out;
}

} // anonymous namespace

Controller::Controller(Player& player, Window& window)
    : player_(player)
    , window_(window)
    , initialized_(false)
    , visible_(Config::getInstance().get().uiVisible)
    , showMediaInfo_(Config::getInstance().get().showMediaInfo)
    , showStats_(Config::getInstance().get().showStats)
    , filename_("")
    , videoWidth_(0)
    , videoHeight_(0)
    , videoFps_(0.0)
    , videoGopSize_(0)
    , webUploader_("")
    , webPlatform_("")
    , webViewCount_(-1)
    , webUploadDate_("")
    , seekPrecision_(0.1)
    , lastMouseMoveTime_(0.0)
    , forceVisible_(false)
    , settingsHovered_(false)
    , showSettingsMenu_(false)
    , settingsMenuPosX_(0.0f)
    , settingsMenuPosY_(0.0f)
    , speedMenuPosX_(0.0f)
    , speedMenuPosY_(0.0f)
    , subtitleEnabled_(Config::getInstance().get().subtitleEnabled)
{
}

Controller::~Controller() {
    if (initialized_) {
        destroy();
    }
}

bool Controller::init() {
    if (initialized_) {
        LOG_WARN("Controller already initialized");
        return true;
    }

    LOG_INFO("Initializing ImGui...");

    // 设置 ImGui 上下文
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    (void)io;

    // imgui.ini 保存到平台缓存目录，避免在安装目录下生成文件
    static std::string imguiIniPath = Config::getAppDataDir() + "/imgui.ini";
    io.IniFilename = imguiIniPath.c_str();

    // 配置 ImGui
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;  // 启用键盘导航

    // 设置 ImGui 样式：先用内置 dark 兜底，再叠加皮肤快照
    ImGui::StyleColorsDark();

    // 自定义样式（基础项保留，方便没有皮肤时也能跑）
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 5.0f;
    style.FrameRounding = 4.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.WindowTitleAlign = ImVec2(0.5f, 0.5f);

    // 应用皮肤：把 SkinSnapshot 翻译为 ImGuiStyle 颜色与圆角
    if (auto snap = SkinManager::instance().current()) {
        ApplyImGuiStyle(*snap);
        appliedSkinGeneration_ = snap->generation;
    }

    // 初始化 ImGui 后端
    GLFWwindow* glfwWindow = window_.getGLFWWindow();
    if (!ImGui_ImplGlfw_InitForOpenGL(glfwWindow, true)) {
        LOG_ERROR("Failed to initialize ImGui GLFW backend");
        return false;
    }

    const auto fonts = UiContext::loadFontRoles();

    // 设置 OpenGL 3.3 GLSL 版本
    const char* glsl_version = "#version 330";
    if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
        LOG_ERROR("Failed to initialize ImGui OpenGL3 backend");
        ImGui_ImplGlfw_Shutdown();
        return false;
    }

    luaBackend_ = std::make_unique<FluxUI::ImGuiBackend>(fonts.body, fonts.title, fonts.mono, fonts.subtitle);
    SkinManager::instance().setLuaActionHandler(
        [this](const std::string& action, const std::unordered_map<std::string, std::string>& payload) {
            handleLuaAction(action, payload);
        });
    SkinManager::instance().setLuaDataProvider(
        [this](const std::string& name) { return provideLuaData(name); });
    HardwareInfo::startBenchmarkAsync();
    initialized_ = true;
    LOG_INFO("ImGui initialized successfully");
    return true;
}

void Controller::destroy() {
    engineMonitor_.reset();
    danmaku_.reset();
    cancelGopProbe();
    seekPreview_.reset();
    seekPreviewId_ = 0;
    seekPreviewSource_.clear();
    releasedSeekTarget_ = -1.0;
    if (seekTexture_) glDeleteTextures(1, &seekTexture_);
    seekTexture_ = 0;
    seekTextureWidth_ = seekTextureHeight_ = 0;
    seekPreviewRatio_ = 0.0;
    if (!initialized_) {
        return;
    }

    LOG_INFO("Destroying ImGui...");
    if (!settingsOnly_) SkinManager::instance().dismissPlaybackMenu();
    if (!filename_.empty()) window_.setSubtitleDropCallback({});

    // 共享 UiContext 模式：后端 / 上下文归 UiContext 管，仅清状态
    if (!adoptedContext_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }

    SkinManager::instance().setLuaActionHandler({});
    SkinManager::instance().setLuaDataProvider({});
    luaBackend_.reset();
    initialized_ = false;
    adoptedContext_ = false;
}

bool Controller::init(UiContext& ui) {
    if (initialized_) {
        LOG_WARN("Controller already initialized");
        return true;
    }
    if (!ui.initialized()) {
        LOG_ERROR("Controller::init(UiContext&): ctx not initialized");
        return false;
    }

    // 上下文 / 后端 / 字体由 UiContext 提供。
    if (auto snap = SkinManager::instance().current()) {
        ApplyImGuiStyle(*snap);
        appliedSkinGeneration_ = snap->generation;
    }
    luaBackend_ = std::make_unique<FluxUI::ImGuiBackend>(ui.defaultFont(), ui.titleFont(), ui.monoFont(), ui.subtitleFont());
    SkinManager::instance().setLuaActionHandler(
        [this](const std::string& action,
               const std::unordered_map<std::string, std::string>& payload) {
            handleLuaAction(action, payload);
        });
    SkinManager::instance().setLuaDataProvider(
        [this](const std::string& name) { return provideLuaData(name); });

    HardwareInfo::startBenchmarkAsync();
    initialized_ = true;
    adoptedContext_ = true;
    LOG_INFO("Controller adopted shared UiContext");
    return true;
}

void Controller::processInput() {
    if (!initialized_) {
        return;
    }

    // ImGui 新帧
    UiContext::beginFrame();

    // 利用 ImGui 已有的鼠标状态检测活动（零额外开销）
    if (!forceVisible_) {
        const ImGuiIO& io = ImGui::GetIO();
        // 检查鼠标是否在窗口可视区域内（glfwGetCursorPos 在鼠标离开窗口后
        // 仍返回坐标，可能超出窗口范围但为正数，所以必须检查上界）
        bool mouseInWindow = (io.MousePos.x >= 0.0f && io.MousePos.y >= 0.0f &&
                              io.MousePos.x < io.DisplaySize.x && io.MousePos.y < io.DisplaySize.y);
        // 长按松手后也留出完整的控件显示时间，便于观察定位结果。
        if (hoverSeekProgress_ >= 0.0 || pendingLuaSeekProgress_ >= 0.0 || io.MouseDown[0] ||
            io.MouseDelta.x * io.MouseDelta.x + io.MouseDelta.y * io.MouseDelta.y >= 4.0f) {
            lastMouseMoveTime_ = glfwGetTime();
        }
        double now = glfwGetTime();
        // 自动隐藏延迟：优先取皮肤 motion.autoHideDelaySeconds；皮肤未就绪则使用编译期常量
        double autoHide = AUTO_HIDE_DELAY;
        if (auto snap = SkinManager::instance().current()) {
            autoHide = snap->motion.autoHideDelaySeconds;
        }
        bool shouldShow = mouseInWindow && (now - lastMouseMoveTime_ < autoHide);
        // Selecting a menu item can take longer than the auto-hide delay.
        if (ImGui::IsAnyItemActive() || io.MouseDown[0] || showSettingsMenu_ || showTracks_ ||
            (mouseInWindow && !shouldShow && SkinManager::instance().playbackMenuOpen())) {
            shouldShow = true;
        }
        visible_ = shouldShow;
    }
}

void Controller::render() {
    if (!initialized_) {
        return;
    }

    // 皮肤热加载：每帧检测代号漂移，发现新快照则重新应用样式
    {
        auto snap = SkinManager::instance().current();
        if (snap && snap->generation != appliedSkinGeneration_) {
            ApplyImGuiStyle(*snap);
            appliedSkinGeneration_ = snap->generation;
        }
    }

    // ESC 关闭设置面板：main 的对话框版本在窗口末尾处理，Lua 版由宿主统一兜住，
    // 皮肤不必自己监听键盘（键盘事件也不在 Lua 的能力范围内）。
    if (settingsOnly_ && showSettingsMenu_ && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        showSettingsMenu_ = false;
        settingsModalWasOpen_ = false;
    }

    // 释放帧保留定位标记，由控件提交实际释放位置后再清除。
    if (!visible_ || showSettingsMenu_ || (!ImGui::IsMouseDown(0) && !ImGui::IsMouseReleased(0)))
        pendingLuaSeekProgress_ = -1.0;

    // 设置面板显示时，下面的 player surface 要「可见但不可点」，否则点击会穿透到
    // 视频控件上。但 settings 自身必须保持可交互——所以按 surface 单独禁用，
    // 不能用全局开关（那会把设置面板一起冻住，表现为点哪儿都没反应）。
    const bool helpOpen = !settingsOnly_ && PlaybackHost::renderShortcutHelp(player_);
    if (luaBackend_) {
        const bool playerInput = !showSettingsMenu_ && !showTracks_ && !helpOpen;
        if (!visible_ || !playerInput || ImGui::IsMouseDown(0)) hoverSeekProgress_ = -1.0;
        luaBackend_->setSurfaceInputEnabled("player", playerInput);
        luaBackend_->setSurfaceInputEnabled("statistics", playerInput);
        luaBackend_->setSurfaceInputEnabled("subtitle", playerInput);
        luaBackend_->setInputEnabled(!helpOpen);
        // 只在状态翻转那一帧打日志：设置面板打开后如果 player 仍可点，就会穿透到
        // 视频控件；反过来如果 settings 被冻住，这个开关就是罪魁。
        if (playerInput != lastPlayerInputState_) {
            lastPlayerInputState_ = playerInput;
            LOG_INFO(std::string("Controller: settings=") + (showSettingsMenu_ ? "open" : "closed") +
                     ", player surface input=" + (playerInput ? "enabled" : "disabled"));
        }
    }

    if (!settingsOnly_) metrics_.sample(player_);
    if (showStats_ && !settingsOnly_ && (visible_ || !forceVisible_)) {
        if (!engineMonitor_) engineMonitor_ = std::make_unique<MediaEngineMonitor>();
    } else {
        engineMonitor_.reset();
    }

    if (awaitingTrack_ && !player_.switchingTracks()) {
        awaitingTrack_ = false;
        if (requestedSubtitle_ >= 0 && requestedSubtitle_ == player_.selectedTracks().subtitleIndex) {
            useExternal_ = false;
            subtitleEnabled_ = true;
        }
        setMediaInfo(filename_);
    }
    if (!pendingSubtitleFile_.empty()) {
        loadSubtitle(pendingSubtitleFile_, false);
        pendingSubtitleFile_.clear();
    }

    if (danmaku_) {
        const bool showNotice = !showSettingsMenu_ && !showTracks_ && !helpOpen &&
                                !SkinManager::instance().playbackMenuOpen();
        danmaku_->render(player_.getCurrentTime(), showNotice);
    }

    // Subtitle geometry is skin-owned and remains visible when the dock auto-hides.
    if (luaBackend_) {
        SkinManager::instance().renderLuaSurface("subtitle", *luaBackend_,
            {0, 0, ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y}, ImGui::GetIO().DeltaTime);
    }

    // 主线程消费完成事件，标签只在对应请求成功后更新；失败保留旧标签。
    const auto& qualityStatus = player_.getQualitySwitchStatus();
    const bool qualityCompleted = !qualityStatus.pending && qualityStatus.success &&
        qualityStatus.requestId != completedQualityRequest_;
    if (!qualityStatus.pending && qualityStatus.requestId != completedQualityRequest_) {
        if (qualityStatus.success) {
            setMediaInfo(player_.getCurrentSourceUrl());
        } else if (!qualityStatus.error.empty()) {
            if (auto* toasts = player_.getToastManager()) {
                ToastMessage message;
                message.type = ToastType::Error;
                message.title = "Quality switch failed";
                message.content = qualityStatus.error;
                toasts->show(message);
            }
        }
        completedQualityRequest_ = qualityStatus.requestId;
    }

    // 同步原始来源和网页提取信息。画质仍只使用 page URL；下载则覆盖所有网络源。
    std::string newSource = player_.isCurrentSourceNetwork() ? player_.getCurrentSourceUrl() : std::string{};
    currentSourceUrl_ = std::move(newSource);
    std::string newUrl = player_.getLastPageUrl();
    if (newUrl != currentPageUrl_ || qualityCompleted) {
        currentPageUrl_ = newUrl;
        if (!newUrl.empty()) {
            const auto& info = player_.getLastExtractedInfo();
            qualities_.clear();
            for (const auto& q : info.qualities) {
                QualityItem item;
                item.formatId = q.formatId;
                item.label    = q.label;
                qualities_.push_back(item);
            }
            // 完成后按实际选中的 ID 找标签，不把最高画质误报为当前画质。
            currentQualityLabel_ = qualities_.empty() ? "" : qualities_[0].label;
            for (const auto& q : qualities_) {
                if (q.formatId == info.selectedFormatId) currentQualityLabel_ = q.label;
            }
            webUploader_   = info.uploader;
            webPlatform_   = info.platform;
            webViewCount_  = info.viewCount;
            webUploadDate_ = info.uploadDate;
        } else {
            qualities_.clear();
            currentQualityLabel_.clear();
            webUploader_.clear();
            webPlatform_.clear();
            webViewCount_ = -1;
            webUploadDate_.clear();
        }
    }

    if (showMediaInfo_ && !settingsOnly_ && (visible_ || !forceVisible_)) updateGopProbe();
    if (!visible_) {
        if (seekPreviewId_) {
            seekPreview_->cancel();
            seekPreviewId_ = 0;
            seekPreviewTime_ = -1.0;
            seekPreviewRatio_ = 0.0;
        }
        // Keep an explicitly opened monitor readable when the mouse goes idle.
        // Respect the user's manual hide command and skins without a monitor.
        if ((showStats_ || showMediaInfo_) && !forceVisible_ && !settingsOnly_ && luaBackend_ &&
            SkinManager::instance().hasLuaSurface("statistics")) {
            const auto& io = ImGui::GetIO();
            SkinManager::instance().renderLuaSurface("statistics", *luaBackend_,
                {0, 0, io.DisplaySize.x, io.DisplaySize.y}, io.DeltaTime);
        }
        if (auto* manager = player_.getToastManager(); manager && manager->hasDecodeFallbackNotice())
            renderToasts();
        // 即使不可见也需要调用 ImGui::Render，否则上一帧的 DrawData 会残留警告
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        return;
    }

    // UI 的唯一来源是皮肤。这里按层级顺序提交各个 surface，不再有任何 C++ 兜底
    // 绘制：皮肤没实现某个 surface，对应界面就不出现（表现为该功能暂缺），而不是
    // 回退到一套与皮肤无关的界面。
    //
    // settingsOnly_ 下跳过 player surface：那条路径用的是空壳 Controller（无媒体），
    // player 数据全是默认值，画出来就是一副停在 0 的播放器底栏。
    if (!settingsOnly_) {
        renderLuaPlayer();
    }
    if (showSettingsMenu_) renderSettings();
    if (showTracks_ && !helpOpen) renderTracks();
    renderToasts();

    // 所有 surface 的渲染（及其内部的动作回调）都已返回，luaMutex_ 已释放，
    // 此时才能安全地切换/重载皮肤。
    applyPendingSkinOps();

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

void Controller::syncSetting(const std::string& key) {
    // 少数设置同时是播放器运行时状态，配置落盘之外还要同步到当前会话
    if (key == "loopPlayback") {
        player_.setLoopPlayback(Config::getInstance().get().loopPlayback);
    } else if (key == "subtitleEnabled") {
        setSubtitleEnabled(Config::getInstance().get().subtitleEnabled);
    } else if (key == "volume") {
        player_.setVolume(Config::getInstance().get().volume);
    } else if (key == "showMediaInfo" || key == "showStats") {
        // 面板显隐同时驱动运行时开关，否则设置里打开了当前会话也看不到
        showMediaInfo_ = Config::getInstance().get().showMediaInfo;
        showStats_ = Config::getInstance().get().showStats;
    } else if (key == "picturePreset" || key == "aspectMode" ||
               key == "pictureScaler" || key == "pictureDither" ||
               key == "lockAspectOnResize" || key == "hdrToneMap" ||
               key == "targetPeakNits" || key == "colorTemperature" ||
               key == "pictureGamma" || key == "pictureSaturation" ||
               key == "pictureReset") {
        // 画质项落到 Config 后还要同步给渲染器：渲染线程逐帧只读渲染器缓存，
        // 不会自己回查配置，漏掉这一步会表现为「设置改了但画面没变」。
        player_.applyPictureSettings();
    }
}

void Controller::applyPendingSkinOps() {
    if (!pendingPageReset_.empty()) {
        const auto page = std::move(pendingPageReset_);
        pendingPageReset_.clear();
        const bool ok = resetSettingsPage(page);
        if (page == "playback") {
            syncSetting("volume");
            syncSetting("loopPlayback");
        } else if (page == "picture") syncSetting("picturePreset");
        else if (page == "panels") syncSetting("showStats");
        else if (page == "subtitle") syncSetting("subtitleEnabled");
        settingsFeedback_ = ok && settingsSaveSucceeded() ? "reset" : "error";
    }
    // 皮肤切换
    if (!pendingSkinId_.empty()) {
        const std::string id = pendingSkinId_;
        pendingSkinId_.clear();
        const SettingEntry* entry = findSetting("skinId");
        if (entry && entry->write && entry->write(id)) {
            settingsFeedback_ = settingsSaveSucceeded() ? "saved" : "error";
            LOG_INFO("Settings: skin switched to " + id);
        } else {
            settingsFeedback_ = "error";
            LOG_WARN("Settings: skin switch failed, kept current: " + id);
        }
    }
    // 热加载开关：setHotReloadEnabled 会启停轮询线程，线程也要 luaMutex_，同样延后
    if (pendingHotReloadValid_) {
        pendingHotReloadValid_ = false;
        const SettingEntry* entry = findSetting("skinHotReload");
        if (entry && entry->write) {
            settingsFeedback_ = entry->write(pendingHotReload_ ? "true" : "false") && settingsSaveSucceeded() ? "saved" : "error";
        }
    }
    // 重载 / 恢复默认
    switch (pendingSkinOp_) {
        case PendingSkinOp::Reload:
            LOG_INFO("Settings: reloading active skin");
            SkinManager::instance().reloadActive();
            break;
        case PendingSkinOp::RestoreDefault:
            if (SkinManager::instance().selectSkin("cyberpunk-neon")) {
                Config::getInstance().set(&Config::Settings::skinId, "cyberpunk-neon");
                settingsFeedback_ = Config::getInstance().save() ? "saved" : "error";
                LOG_INFO("Settings: restored default skin");
            } else {
                settingsFeedback_ = "error";
            }
            break;
        case PendingSkinOp::None:
        default:
            break;
    }
    pendingSkinOp_ = PendingSkinOp::None;
}

namespace {
double seekPreviewTarget(const Player& player, const WebPreviewSource* web, double seconds) {
    const auto* info = player.getMediaInfo();
    if (web && web->hls) return web->previewTime(seconds);
    return info ? info->previewTime(seconds) : seconds;
}
}

void Controller::updateSeekPreview() {
    const bool network = player_.isCurrentSourceNetwork() || !player_.getLastPageUrl().empty();
    const auto web = network ? player_.webPreviewSource() : nullptr;
    static const std::string empty;
    const auto& path = web ? web->key : network ? empty : player_.getCurrentSourceUrl();
    if (pendingLuaSeekProgress_ < 0 && releasedSeekTarget_ >= 0 && path == seekPreviewSource_ &&
        !showSettingsMenu_ && player_.awaitingSeekFrame(releasedSeekTarget_)) return;
    releasedSeekTarget_ = -1.0;
    const double progress = seekDisplayProgress_;
    if (progress < 0 || path != seekPreviewSource_) {
        if (seekPreview_ && seekPreviewId_) seekPreview_->cancel();
        seekPreviewId_ = 0;
        seekPreviewTime_ = -1.0;
        seekPreviewRatio_ = 0.0;
        seekPreviewSource_ = path;
        seekPreviewCursor_ = -1.0;
        seekPreviewRequestedAt_ = -1.0;
    }
    if (progress < 0 || path.empty() || player_.getDuration() <= 0) return;
    const double seconds = progress * player_.getDuration();
    const double target = seekPreviewTarget(player_, web.get(), seconds);
    const double now = glfwGetTime();
    const bool changed = std::abs(target - seekPreviewTime_) >= 0.1;
    if (seekPreviewCursor_ < 0) seekPreviewEnteredAt_ = now;
    if (std::abs(target - seekPreviewCursor_) >= 0.1) {
        seekPreviewCursor_ = target;
        seekPreviewMovedAt_ = now;
    }
    // 经过进度条时不立刻发起远程请求。拖动时限速，停稳后抢占旧位置的慢 I/O。
    const bool settled = now - seekPreviewMovedAt_ >= 0.12;
    if (network && changed && settled && seekPreviewId_) {
        seekPreview_->cancel();
        seekPreviewId_ = 0;
    }
    // 拖动中可以保留最近的图。停稳后不把旧图标在新时间上，即使新请求已发出。
    if (network && settled && std::abs(target - seekTextureTime_) >= 0.1) seekPreviewRatio_ = 0.0;
    if (!seekPreview_) seekPreview_ = std::make_unique<VideoFramePreviewer>(true);
    PreviewFrame f;
    if (seekPreview_->poll(f) && f.generation == seekPreviewId_) {
        seekPreviewId_ = 0;
        if ((!network || !changed || !settled) && f.path == path && f.ok && f.width > 0 && f.height > 0 && !f.rgba.empty()) {
            GLint previous = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
            if (!seekTexture_) glGenTextures(1, &seekTexture_);
            glBindTexture(GL_TEXTURE_2D, seekTexture_);
            if (f.width != seekTextureWidth_ || f.height != seekTextureHeight_) {
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.rgba.data());
                seekTextureWidth_ = f.width;
                seekTextureHeight_ = f.height;
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.width, f.height, GL_RGBA, GL_UNSIGNED_BYTE, f.rgba.data());
            }
            glBindTexture(GL_TEXTURE_2D, previous);
            seekTextureTime_ = f.timestampSec;
            seekPreviewRatio_ = double(f.width) / f.height;
            seekPreviewFallback_ = f.hardwareFallback;
        } else {
            seekPreviewRatio_ = 0.0;
        }
    }
    // 旧组请求已结束但仍在节流窗口：折返时允许重新命中 LRU，不重试静止的失败请求。
    if (changed && !seekPreviewId_) seekPreviewTime_ = -1.0;
    const bool due = network ? (settled || (now - seekPreviewEnteredAt_ >= 0.15 && now - seekPreviewRequestedAt_ >= 0.35))
                             : now - seekPreviewRequestedAt_ >= 0.05;
    if (!seekPreviewId_ && due && changed) {
        seekPreviewTime_ = target;
        seekPreviewRequestedAt_ = now;
        seekPreviewId_ = web ? seekPreview_->requestWeb(web, target) : seekPreview_->request(path, target);
    }
}

void Controller::renderLuaPlayer() {
    if (!luaBackend_) return;
    seekDisplayProgress_ = pendingLuaSeekProgress_ >= 0 ? pendingLuaSeekProgress_ : hoverSeekProgress_;
    hoverSeekProgress_ = -1.0; // 仅当滑块仍被悬停时，后端才会再次发送。
    updateSeekPreview();
    luaBackend_->bindTexture("texture:seekPreview", reinterpret_cast<void*>(static_cast<intptr_t>(seekTexture_)));
    const ImGuiIO& io = ImGui::GetIO();
    const FluxUI::Rect bounds{0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y};
    SkinManager::instance().renderLuaSurface("player", *luaBackend_, bounds, io.DeltaTime);
}

// 设置面板是皮肤接管的第二个浮层（第一个是 Toast）。C++ 只保留开关状态与
// 配置落地的数据供给：皮肤负责遮罩、分页、控件摆放，C++ 负责类型校验与落盘。
void Controller::renderSettings() {
    auto& skins = SkinManager::instance();
    if (luaBackend_ && skins.hasLuaSurface("settings")) {
        if (!settingsModalWasOpen_) settingsFeedback_.clear();
        const auto& io = ImGui::GetIO();
        const FluxUI::Rect bounds{0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y};
        skins.renderLuaSurface("settings", *luaBackend_, bounds, io.DeltaTime);
        settingsModalWasOpen_ = showSettingsMenu_;
    }
}

// Toast 是唯一同时出现在 Lua 与兼容回退两条路径上的浮层，因此单独成函数：
// 皮肤实现了 toast surface 就由皮肤绘制（右上角落位、滑入曲线都由 Lua 决定），
// 否则退回 C++ 的 ImGui 版本。两者共用 ToastManager 里的动画状态，不会双份渲染。
void Controller::renderToasts() {
    auto& skins = SkinManager::instance();
    if (luaBackend_ && skins.hasLuaSurface("toast")) {
        const auto& io = ImGui::GetIO();
        const FluxUI::Rect bounds{0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y};
        skins.renderLuaSurface("toast", *luaBackend_, bounds, io.DeltaTime);
    }
}

namespace {
/// 把 Option 型设置的候选项编码成一行文本："value\tlabel\tvalue\tlabel…"
/// 用制表符而非换行：数据通道的 payload 是扁平字符串表，制表符在 Lua 侧 split 最简单。
std::string optionsText(const SettingEntry& entry, bool chinese) {
    if (entry.type != SettingType::Option || !entry.options) return {};
    std::string out;
    for (size_t i = 0; i < entry.optionCount; ++i) {
        if (i) out += '\t';
        out += entry.options[i].value;
        out += '\t';
        out += translateUi(entry.options[i].label ? entry.options[i].label : entry.options[i].value,
                           chinese && std::string_view(entry.key) != "uiLanguage");
    }
    return out;
}
} // namespace

std::vector<std::unordered_map<std::string, std::string>>
Controller::provideLuaData(const std::string& name) const {
    if (name == "subtitle") {
        std::string text;
        if (subtitleEnabled_) text = useExternal_ && externalSubtitle_
            ? externalSubtitle_->textAt(player_.getCurrentTime() - subtitleDelay_)
            : player_.getSubtitleText(subtitleDelay_);
        return {{{"text", text}, {"bottomOffset", std::to_string(subtitleBottomOffset_)},
                 {"fontScale", std::to_string(Config::getInstance().read(&Config::Settings::subtitleFontScale))},
                 {"controlsVisible", visible_ ? "true" : "false"}}};
    }
    if (name == "qualities") {
        std::vector<std::unordered_map<std::string, std::string>> rows;
        for (size_t i = 0; i < qualities_.size(); ++i)
            rows.push_back({{"index", std::to_string(i + 1)}, {"label", qualities_[i].label}});
        return rows;
    }
    if (name == "mediaInfo") {
        std::vector<std::unordered_map<std::string, std::string>> rows(1, mediaFields_);
        auto& fields = rows.front();
        fields["filename"] = filename_;
        fields["platform"] = webPlatform_;
        fields["uploader"] = webUploader_;
        fields["views"] = std::to_string(webViewCount_);
        fields["uploadDate"] = webUploadDate_;
        fields["gop"] = std::to_string(videoGopSize_);
        return rows;
    }
    if (name == "networkHistory") {
        std::vector<std::unordered_map<std::string, std::string>> rows;
        rows.reserve(metrics_.history.size());
        for (const auto& rates : metrics_.history)
            rows.push_back({{"up", std::to_string(rates.up)}, {"down", std::to_string(rates.down)}});
        return rows;
    }
    if (name == "statistics") {
        const auto stats = player_.getStats();
        const auto engines = engineMonitor_ ? engineMonitor_->latest() : EngineActivity{};
        return {{{"fps", std::to_string(stats.fps)}, {"bitrate", std::to_string(stats.bitrate)},
            {"decodeActivity", std::to_string(engines.decode)}, {"encodeActivity", std::to_string(engines.encode)},
            {"cpu", std::to_string(metrics_.cpu)}, {"memory", std::to_string(metrics_.residentBytes)},
            {"mediaRate", std::to_string(metrics_.mediaRate)}, {"estimated", metrics_.estimated ? "true" : "false"},
            {"dropped", std::to_string(stats.droppedFrames)}, {"videoQueue", std::to_string(stats.videoQueueSize)},
            {"audioQueue", std::to_string(stats.audioQueueSize)}, {"hardware", stats.hardwareFrameActive ? "true" : "false"},
            {"framePresented", stats.videoFramePresented ? "true" : "false"},
            {"decodeFallback", stats.hardwareDecodeFallback ? "true" : "false"},
            {"backend", stats.hardwareBackend}, {"device", stats.hardwareDevice},
            {"zeroCopy", stats.zeroCopyActive ? "true" : "false"}, {"path", stats.zeroCopyMode},
            {"state", stateText(player_.getState())}}};
    }
    if (name == "toasts") {
        std::vector<std::unordered_map<std::string, std::string>> rows;
        if (auto* manager = player_.getToastManager()) {
            for (const auto& t : manager->snapshot()) {
                rows.push_back({{"type", t.type}, {"icon", t.icon}, {"title", t.title},
                                {"content", t.content}, {"detail", t.detail},
                                {"alpha", std::to_string(t.alpha)},
                                {"slide", std::to_string(t.slideOffset)}});
            }
        }
        return rows;
    }
    if (name == "settingsStatus") {
        const auto stats = settingsOnly_ ? PlayerStats{} : player_.getStats();
        return {{{"feedback", settingsFeedback_}, {"opening", settingsModalWasOpen_ ? "false" : "true"},
                 {"framePresented", stats.videoFramePresented ? "true" : "false"},
                 {"decodeFallback", stats.hardwareDecodeFallback ? "true" : "false"},
                 {"device", stats.hardwareFrameActive ? stats.hardwareDevice : ""},
                 {"backend", stats.hardwareFrameActive ? stats.hardwareBackend : ""},
                 {"playingVideo", !settingsOnly_ && videoWidth_ > 0 ? "true" : "false"}}};
    }
    if (name == "settings") {
        const auto values = Config::getInstance().get();
        // 设置项当前值：皮肤据此渲染控件初始状态，不需要自己知道默认值
        size_t count = 0;
        const SettingEntry* schema = settingsSchema(count);
        const bool chinese = isChineseUi();
        std::vector<std::unordered_map<std::string, std::string>> rows;
        rows.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& entry = schema[i];
            char range[64] = {0};
            std::snprintf(range, sizeof(range), "%g", entry.minValue);
            char rangeMax[64] = {0};
            std::snprintf(rangeMax, sizeof(rangeMax), "%g", entry.maxValue);
            rows.push_back({{"key", entry.key},
                            {"label", std::string(translateUi(entry.label, chinese))},
                            {"type", entry.type == SettingType::Boolean ? "bool" :
                                     entry.type == SettingType::Integer ? "int" :
                                     entry.type == SettingType::Number  ? "number" :
                                     entry.type == SettingType::Option  ? "option" :
                                     entry.type == SettingType::Action  ? "action" : "text"},
                            {"group", entry.group},
                            {"section", entry.section ? entry.section : ""},
                            {"value", entry.read ? entry.read(values) : std::string{}},
                            {"min", range},
                            {"max", rangeMax},
                            {"restart", entry.requiresRestart ? "true" : "false"},
                            {"hint", std::string(translateUi(entry.hint ? entry.hint : "", chinese))},
                            {"options", optionsText(entry, chinese)},
                            {"ratio", std::to_string(entry.fieldRatio > 0.0 ? entry.fieldRatio : 0.75)},
                            // 路径类型：皮肤据此决定是否画 Browse 按钮（none/file/dir），
                            // 不再自己硬编码 key 列表。
                            {"pathKind", entry.pathKind == PathKind::File ? "file" :
                                         entry.pathKind == PathKind::Directory ? "dir" : "none"}});
        }
        return rows;
    }
    if (name == "skins") {
        // 第 1 行是「当前状态」，第 2 行起是候选列表（与 merge 的 status+rows 同一约定）。
        // 状态里带 main 版状态栏需要的三态文案素材：lastError / hotReload / 当前皮肤信息。
        std::vector<std::unordered_map<std::string, std::string>> rows;
        auto& mgr = SkinManager::instance();
        const auto cur = mgr.current();
        const std::string skinError = mgr.lastError();
        const char* sourceLabel = !cur ? "BUILT-IN" :
            cur->source == SkinSource::User ? "USER" :
            cur->source == SkinSource::Dev  ? "DEV"  : "BUILT-IN";
        rows.push_back({{"index", "0"},
                        {"current", "true"},
                        {"id", cur ? cur->id : ""},
                        {"displayName", cur ? cur->displayName : "(no skin loaded)"},
                        {"version", cur ? cur->version : ""},
                        {"source", sourceLabel},
                        {"generation", cur ? std::to_string(cur->generation) : "0"},
                        {"hotReload", mgr.isHotReloadEnabled() ? "true" : "false"},
                        {"error", skinError},
                        {"valid", "true"},
                        {"label", ""},
                        {"selected", "false"}});
        const auto candidates = mgr.listAvailable();
        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& candidate = candidates[i];
            const char* source = candidate.source == SkinSource::User ? "USER" :
                                 candidate.source == SkinSource::Dev  ? "DEV"  : "BUILT-IN";
            std::string label = candidate.displayName.empty() ? candidate.id : candidate.displayName;
            label += std::string(" (") + source + ")";
            if (!candidate.valid) label += " [INVALID]";
            rows.push_back({{"index", std::to_string(i + 1)},
                            {"current", "false"},
                            {"id", candidate.id},
                            {"displayName", candidate.displayName},
                            {"version", candidate.version},
                            {"source", source},
                            {"generation", "0"},
                            {"hotReload", "false"},
                            {"error", candidate.error},
                            {"label", label},
                            {"valid", candidate.valid ? "true" : "false"},
                            {"selected", candidate.id == Config::getInstance().read(&Config::Settings::skinId) ? "true" : "false"}});
        }
        return rows;
    }
    if (name == "cachedRanges") {
        const double duration = player_.getDuration();
        if (!std::isfinite(duration) || duration <= 0.0) return {};
        const auto cache = player_.cachedInput();
        if (!cache || cache->complete()) return {}; // 全片已由 bufferedRatio 覆盖。
        std::vector<std::unordered_map<std::string, std::string>> rows;
        for (const auto& [start, end] : cache->timeRanges()) {
            if (!std::isfinite(start) || !std::isfinite(end)) continue;
            const double left = std::max(0.0, start);
            const double right = std::min(duration, end);
            if (right <= left) continue;
            rows.push_back({{"startRatio", std::to_string(left / duration)},
                            {"endRatio", std::to_string(right / duration)}});
        }
        return rows;
    }
    if (name != "player") return {};
    const double duration = player_.getDuration();
    // 拖动只改变预览坐标，播放头和前向缓存始终使用同一播放时钟。
    const double current = player_.getCurrentTime();
    const double buffered = duration > 0.0
        ? std::clamp(player_.getBufferedDuration(current) / duration, 0.0, 1.0) : 0.0;
    std::lock_guard<std::mutex> lock(downloadMutex_);
    return {{{"state", player_.isPaused() ? "paused" : (player_.isPlaying() ? "playing" : "stopped")},
             {"current", std::to_string(current)},
             {"seeking", player_.showSeekIndicator() ? "true" : "false"},
             {"seekPreviewProgress", std::to_string(releasedSeekTarget_ >= 0 && duration > 0
                 ? releasedSeekTarget_ / duration : seekDisplayProgress_)},
             {"seekPreviewFallback", seekPreviewRatio_ > 0 && seekPreviewFallback_ ? "true" : "false"},
             {"seekPreviewRatio", std::to_string(seekPreviewRatio_)},
             {"duration", std::to_string(duration)},
             {"progress", std::to_string(duration > 0.0 ? current / duration : 0.0)},
             {"bufferedRatio", std::to_string(buffered)},
             {"volume", std::to_string(player_.getVolume())},
             {"fullscreen", window_.isFullscreen() ? "true" : "false"},
             {"muted", player_.isMuted() ? "true" : "false"},
             {"speed", std::to_string(player_.getPlaybackSpeed())},
             {"maxSpeed", std::to_string(HardwareInfo::maxSupportedPlaybackSpeed(videoWidth_, videoHeight_))},
             {"recordingVideo", player_.isVideoRecording() ? "true" : "false"},
             {"recordingAudio", player_.isAudioRecording() ? "true" : "false"},
             // 录制时长与体积：皮肤据此显示计时器，C++ 不再自己排版这行文字
             {"recordingVideoTime", std::to_string(player_.getVideoRecordingTime())},
             {"recordingVideoSize", std::to_string(player_.getVideoRecordingSize())},
             {"recordingAudioTime", std::to_string(player_.getAudioRecordingTime())},
             {"recordingAudioSize", std::to_string(player_.getAudioRecordingSize())},
             {"network", currentSourceUrl_.empty() ? "false" : "true"},
             {"downloading", isDownloading_.load() ? "true" : "false"},
             {"downloadProgress", std::to_string(downloadProgress_.load())},
             {"downloadRate", downloadSpeed_ + "  " + downloadFileSize_},
             {"downloadDetail", downloadMode_ == 2 ? downloadSavedTime_ : "ETA " + downloadEta_},
             {"downloadMode", downloadMode_ == 2 ? "LIVE" : "VOD"},
             {"downloadDecoder", downloadDecoder_}, {"downloadEncoder", downloadEncoder_},
             {"downloadZeroCopy", downloadZeroCopy_},
             {"downloadPaused", downloader_ && downloader_->isPaused() ? "true" : "false"},
             {"danmaku", danmaku_ ? translateUi(danmaku_->label()) : ""},
             {"danmakuEnabled", danmaku_ && danmaku_->enabled() ? "true" : "false"},
             {"quality", player_.getQualitySwitchStatus().pending ? "SWITCHING..." : currentQualityLabel_},
             {"qualitySwitching", player_.getQualitySwitchStatus().pending ? "true" : "false"},
             {"brightness", std::to_string(player_.getBrightness())},
             {"showMediaInfo", showMediaInfo_ ? "true" : "false"},
             {"showStats", showStats_ ? "true" : "false"},
             {"filename", filename_}}};
}

void Controller::handleLuaAction(
    const std::string& action,
    const std::unordered_map<std::string, std::string>& payload) {
    auto number = [&](const char* key, double fallback) {
        const auto it = payload.find(key);
        if (it == payload.end()) return fallback;
        try {
            const double value = std::stod(it->second);
            return std::isfinite(value) ? value : fallback;
        } catch (...) { return fallback; }
    };
    if (action == "togglePlayback") {
        if (player_.isPlaying()) player_.pause();
        else if (player_.isPaused()) player_.resume();
    } else if (action == "stop") {
        pendingLuaSeekProgress_ = -1.0;
        player_.stop();
    } else if (action == "seek") {
        pendingLuaSeekProgress_ = -1.0;
        player_.seek(std::clamp(number("value", player_.getCurrentTime()),
                                0.0, player_.getDuration()));
    } else if (action == "setVolume") {
        player_.setVolume(static_cast<float>(std::clamp(number("value", player_.getVolume()), 0.0, 1.0)));
    } else if (action == "toggleFullscreen") {
        window_.setFullscreen(!window_.isFullscreen());
    } else if (action == "toggleMute") {
        player_.setMute(!player_.isMuted());
    } else if (action == "download") {
        startDownload();
    } else if (action == "toggleDownloadPause") {
        if (downloader_) {
            if (downloader_->isPaused()) downloader_->resume();
            else downloader_->pause();
        }
    } else if (action == "cancelDownload") {
        if (downloader_) downloader_->cancel();
    } else if (action == "toggleVideoRecording") {
        if (player_.isVideoRecording()) player_.stopVideoRecording();
        else player_.startVideoRecording();
    } else if (action == "toggleAudioRecording") {
        if (player_.isAudioRecording()) player_.stopAudioRecording();
        else player_.startAudioRecording();
    } else if (action == "toggleMediaInfo") {
        showMediaInfo_ = !showMediaInfo_;
    } else if (action == "toggleDanmaku") {
        toggleDanmaku();
    } else if (action == "toggleTracks") {
        toggleTracks();
    } else if (action == "toggleStats") {
        showStats_ = !showStats_;
    } else if (action == "setQuality") {
        const int index = static_cast<int>(number("index", 0)) - 1;
        if (index >= 0 && index < static_cast<int>(qualities_.size()) && !currentPageUrl_.empty()) {
            const auto quality = qualities_[index];
            pendingLuaSeekProgress_ = -1;
            player_.switchQuality(quality.formatId, player_.getCurrentTime());
        }
    } else if (action == "setSpeed") {
        const double maxSpeed = HardwareInfo::maxSupportedPlaybackSpeed(videoWidth_, videoHeight_);
        player_.setPlaybackSpeed(std::clamp(number("value", player_.getPlaybackSpeed()), 0.5, maxSpeed));
    } else if (action == "cycleSpeed") {
        static constexpr double speeds[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 4.0, 8.0, 16.0};
        const double current = player_.getPlaybackSpeed();
        const double maxSpeed = HardwareInfo::maxSupportedPlaybackSpeed(videoWidth_, videoHeight_);
        auto it = std::find_if(std::begin(speeds), std::end(speeds),
                               [current, maxSpeed](double speed) {
                                   return speed > current + 0.01 && speed <= maxSpeed;
                               });
        player_.setPlaybackSpeed(it == std::end(speeds) ? speeds[0] : *it);
    } else if (action == "openSettings") {
        showSettingsMenu_ = true;
    } else if (action == "closeSettings") {
        // 皮肤自己绘制设置面板时，关闭由皮肤发起；窗口显隐仍由 C++ 持有，
        // 因为 processInput 的悬停/自动隐藏逻辑依赖它。
        showSettingsMenu_ = false;
        settingsModalWasOpen_ = false;
    } else if (action == "resetSettingsPage" && showSettingsMenu_) {
        const auto group = payload.find("group");
        if (group != payload.end()) pendingPageReset_ = group->second;
    } else if (action == "configChanged") {
        // 设置项的唯一入口：皮肤只发 {key, value}，类型校验与落地都在 C++ 侧。
        // 这样新增设置项只需在 SettingsSchema 里登记一行，绘制代码不动。
        const auto key = payload.find("key");
        const auto value = payload.find("value");
        if (key == payload.end() || value == payload.end()) return;
        const SettingEntry* entry = findSetting(key->second);
        if (!entry) {
            LOG_WARN("Settings: unknown config key ignored: " + key->second);
            return;
        }
        // 皮肤切换 / 热加载开关会走 configureLua() 或启停轮询线程，两者都要 luaMutex_；
        // 在渲染回调里直接落地会自死锁。登记待选 id，等本帧渲染返回后再切换。
        if (key->second == "skinId") {
            pendingSkinId_ = value->second;
            return;
        }
        if (key->second == "skinHotReload") {
            pendingHotReload_ = (value->second == "true" || value->second == "1");
            pendingHotReloadValid_ = true;
            return;
        }
        if (!entry->write || !entry->write(value->second)) {
            // 非法值或落地失败（如皮肤切换失败）：保留原值，皮肤下帧重读即回弹
            settingsFeedback_ = "error";
            LOG_WARN("Settings: rejected value for " + key->second + ": " + value->second);
            return;
        }
        settingsFeedback_ = settingsSaveSucceeded() ? "saved" : "error";
        syncSetting(key->second);
    } else if (action == "browsePath") {
        // 路径选择框归 C++：tinyfd 是宿主能力。弹哪种选择器由 Schema 的 pathKind 决定，
        // 皮肤只发 {key}，不需要知道自己这一项是文件还是目录。
        // 选完直接把新路径写入对应设置项，皮肤下帧从 settings 数据里读到新值。
        const auto key = payload.find("key");
        if (key == payload.end()) return;
        const SettingEntry* entry = findSetting(key->second);
        if (!entry) { LOG_WARN("Settings: browse for unknown key " + key->second); return; }
        if (entry->pathKind == PathKind::None) {
            LOG_WARN("Settings: browse on non-path key " + key->second);
            return;
        }
        // 以当前值为起点，方便在已有目录/文件附近继续找
        const std::string current = entry->read ? entry->read(Config::getInstance().get()) : std::string{};
        const char* picked = nullptr;
        if (entry->pathKind == PathKind::Directory) {
            const auto title = translateUi(entry->pickerTitle ? entry->pickerTitle : "Select Directory");
            picked = tinyfd_selectFolderDialog(title.c_str(), current.empty() ? nullptr : current.c_str());
        } else {
            const auto title = translateUi(entry->pickerTitle ? entry->pickerTitle : "Select File");
            // tinyfd 的过滤器是「一个模式一个字符串」的数组；Schema 里用空格分隔便于写在一行
            const char* patterns[8] = {nullptr};
            int patternCount = 0;
            if (entry->fileFilter && *entry->fileFilter) {
                static thread_local std::vector<std::string> owned;   // 保住 c_str() 的生命周期
                owned.clear();
                std::string token;
                std::istringstream stream(entry->fileFilter);
                while (std::getline(stream, token, ' ') && patternCount < 7) {
                    if (token.empty()) continue;
                    owned.push_back(token);
                    patterns[patternCount++] = owned.back().c_str();
                }
            }
            const auto description = translateUi("Matching files");
            picked = tinyfd_openFileDialog(title.c_str(), current.empty() ? nullptr : current.c_str(),
                                           patternCount, patterns,
                                           patternCount ? description.c_str() : nullptr, 0);
        }
        if (!picked) return;   // 用户取消
        if (entry->write && entry->write(picked)) {
            settingsFeedback_ = settingsSaveSucceeded() ? "saved" : "error";
            LOG_INFO(std::string("Settings: ") + key->second + " set by path picker");
        }
    } else if (action == "browseFolder") {
        // 旧皮肤仍在发 browseFolder（仅用于目录项），保留以兼容；新皮肤应发 browsePath。
        const auto key = payload.find("key");
        if (key == payload.end()) return;
        const SettingEntry* entry = findSetting(key->second);
        if (!entry) { LOG_WARN("Settings: browse for unknown key " + key->second); return; }
        const char* dir = tinyfd_selectFolderDialog(translateUi("Select Directory").c_str(), nullptr);
        if (!dir) return;
        if (entry->write && entry->write(dir)) {
            LOG_INFO(std::string("Settings: ") + key->second + " set by folder picker");
        }
    } else if (action == "skinReload") {
        // 皮肤动作在 renderLuaSurface() 的锁内回调，这里直接执行会自死锁（见头文件注释）。
        pendingSkinOp_ = PendingSkinOp::Reload;
    } else if (action == "skinRestoreDefault") {
        pendingSkinOp_ = PendingSkinOp::RestoreDefault;
    } else if (action == "openSkinsFolder") {
        openInFileManager(Config::getAppDataDir() + "/skins");
    } else if (action == "hoverSeek") {
        if (player_.getDuration() > 0.0)
            hoverSeekProgress_ = std::clamp(number("value", 0.0), 0.0, 1.0);
    } else if (action == "previewSeek") {
        if (player_.getDuration() > 0.0)
            pendingLuaSeekProgress_ = std::clamp(number("value", 0.0), 0.0, 1.0);
    } else if (action == "widgetChanged") {
        const auto id = payload.find("id");
        const auto value = payload.find("value");
        if (id == payload.end() || value == payload.end()) return;
        if (id->second == "playerSeek") {
            pendingLuaSeekProgress_ = -1.0;
            releasedSeekTarget_ = -1.0;
            const double duration = player_.getDuration();
            if (duration > 0.0 && glfwGetWindowAttrib(window_.getGLFWWindow(), GLFW_FOCUSED)) {
                const double target = std::clamp(number("value", 0.0), 0.0, 1.0) * duration;
                const auto web = player_.webPreviewSource();
                const double preview = seekPreviewTarget(player_, web.get(), target);
                if (player_.seek(target) && !seekPreviewId_ && seekPreviewRatio_ > 0 && std::abs(preview - seekTextureTime_) < 0.1)
                    releasedSeekTarget_ = target;
            }
        } else if (id->second == "playerBrightness") {
            player_.setBrightness(static_cast<float>(std::clamp(number("value", 1.0), 0.25, 2.0)));
        } else if (id->second == "playerVolume") {
            const float volume = static_cast<float>(std::clamp(number("value", player_.getVolume()), 0.0, 1.0));
            if (volume != player_.getVolume()) player_.setVolume(volume);
        }
    } else {
        LOG_WARN("Lua player rejected unknown action: " + action);
    }
}

void Controller::cancelGopProbe() {
    if (cancelGop_) cancelGop_->store(true);
    cancelGop_.reset();
    gopProbe_ = {}; // packaged_task 的 future 销毁时不等待 worker。
}

void Controller::updateGopProbe() {
    if (videoGopSize_ > 0 || videoFps_ <= 0 || !player_.canProbeLocalVideo()) return;
    try {
        if (!gopProbeRequested_) {
            // 即使旧输入卡在系统 I/O，快速换片也不会累积后台线程。
            static std::atomic_bool probeRunning{false};
            if (probeRunning.exchange(true)) return;
            try {
                auto cancelled = std::make_shared<std::atomic_bool>(false);
                std::packaged_task<int()> task([path = filename_, cancelled] {
                    struct ReleaseSlot {
                        ~ReleaseSlot() { probeRunning.store(false); }
                    } releaseSlot;
                    return MediaInfo::probeLocalGop(path, *cancelled);
                });
                auto result = task.get_future();
                std::thread(std::move(task)).detach();
                cancelGop_ = std::move(cancelled);
                gopProbe_ = std::move(result);
                gopProbeRequested_ = true;
            } catch (...) {
                probeRunning.store(false);
                gopProbeRequested_ = true;
                throw;
            }
        }
        if (gopProbe_.valid() && gopProbe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            videoGopSize_ = gopProbe_.get();
    } catch (const std::exception& err) {
        LOG_WARN(std::string("Media info: GOP probe unavailable: ") + err.what());
    }
}

void Controller::toggleDanmaku() {
    if (danmaku_) danmaku_->toggle();
}

void Controller::toggleTracks() {
    if (showSettingsMenu_ || settingsOnly_) return;
    showTracks_ = !showTracks_;
    if (showTracks_) visible_ = true;
}

bool Controller::dismissOverlay() {
    if (showTracks_) showTracks_ = false;
    else if (showSettingsMenu_) showSettingsMenu_ = settingsModalWasOpen_ = false;
    else if (showBrightnessSlider_) showBrightnessSlider_ = false;
    else if (SkinManager::instance().dismissPlaybackMenu()) return true;
    else if (showMediaInfo_) showMediaInfo_ = false;
    else if (showStats_) showStats_ = false;
    else return false;
    return true;
}

void Controller::loadSubtitle(const std::string& path, bool automatic) {
    auto candidate = std::make_unique<ExternalSubtitle>();
    if (!candidate->load(path)) {
        subtitleError_ = isChineseUi() ? "无法读取字幕，请使用本地 SRT、ASS、SSA 或 VTT 文件。"
                                      : "Cannot read subtitle. Choose a local SRT, ASS, SSA or VTT file.";
        if (!automatic) showTracks_ = visible_ = true;
        return;
    }
    subtitleError_.clear();
    externalName_ = std::filesystem::u8path(path).filename().u8string();
    externalSubtitle_ = std::move(candidate);
    if (!automatic || (!player_.hasSubtitleStream() && loadTrackPreferences(filename_).subtitleIndex != kTrackOff)) {
        useExternal_ = true;
        if (!automatic) subtitleEnabled_ = true;
    }
}

void Controller::renderTracks() {
    const bool zh = isChineseUi();
    const auto size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({size.x * 0.5f, size.y * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(490.f, size.x), std::min(440.f, size.y)}, ImGuiCond_Appearing);
    if (!ImGui::Begin(zh ? "音轨与字幕###Tracks" : "Tracks & subtitles###Tracks", &showTracks_,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    const auto selected = player_.selectedTracks();
    ImGui::BeginDisabled(player_.switchingTracks());
    for (const auto type : {TrackType::Audio, TrackType::Subtitle}) {
        const bool audio = type == TrackType::Audio;
        ImGui::TextUnformatted(audio ? (zh ? "音轨" : "Audio") : (zh ? "字幕" : "Subtitles"));
        ImGui::Separator();
        if (!audio) {
            if (ImGui::RadioButton(zh ? "关闭字幕" : "Off", !subtitleEnabled_ || (!useExternal_ && selected.subtitleIndex < 0))) {
                subtitleEnabled_ = false;
                useExternal_ = false;
                if (player_.localMedia()) saveTrackPreferences(filename_, selected.audioIndex, kTrackOff);
            }
            if (externalSubtitle_ && ImGui::RadioButton(externalName_.c_str(), subtitleEnabled_ && useExternal_)) {
                useExternal_ = subtitleEnabled_ = true;
            }
        }
        for (const auto& track : player_.tracks()) {
            if (track.type != type) continue;
            std::string label = "#" + std::to_string(track.index) + "  " + track.language + "  " + track.title + "  " + track.codec;
            if (track.channels) label += "  " + std::to_string(track.channels) + " ch";
            if (track.isDefault) label += zh ? "  默认" : "  Default";
            if (track.forced) label += zh ? "  强制" : "  Forced";
            if (!track.supported) label += zh ? "  不支持" : "  Unsupported";
            const bool current = track.index == (audio ? selected.audioIndex : selected.subtitleIndex);
            ImGui::PushID(track.index);
            ImGui::BeginDisabled(!track.supported);
            if (ImGui::RadioButton(label.c_str(), current && (audio || (subtitleEnabled_ && !useExternal_)))) {
                if (!current) {
                    auto next = selected;
                    if (audio) {
                        next.audioIndex = track.index;
                        if (!subtitleEnabled_) next.subtitleIndex = kTrackOff;
                    }
                    else next.subtitleIndex = track.index;
                    requestedSubtitle_ = audio ? -1 : track.index;
                    awaitingTrack_ = player_.requestTrackSwitch(next);
                } else if (!audio) {
                    useExternal_ = false;
                    subtitleEnabled_ = true;
                    if (player_.localMedia()) saveTrackPreferences(filename_, selected.audioIndex, selected.subtitleIndex);
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::Spacing();
    }
    if (ImGui::Button(zh ? "加载外挂字幕…" : "Load subtitles...")) {
        const char* patterns[] = {"*.srt", "*.ass", "*.ssa", "*.vtt"};
        if (const char* path = tinyfd_openFileDialog("Subtitles", "", 4, patterns, "Subtitles", 0))
            pendingSubtitleFile_ = path;
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("%s", zh ? "也可拖入字幕。延迟为正时字幕稍后显示。" : "Drop subtitle files here. Positive delay displays later.");
    ImGui::SliderFloat(zh ? "字幕延迟" : "Delay", &subtitleDelay_, -10.f, 10.f, "%+.2f s");
    ImGui::SliderInt(zh ? "底部边距" : "Bottom offset", &subtitleBottomOffset_, 0, 160, "%d px");
    if (ImGui::Button(zh ? "重置延迟与边距" : "Reset timing and offset")) {
        subtitleDelay_ = 0;
        subtitleBottomOffset_ = 0;
    }
    if (player_.switchingTracks()) ImGui::TextUnformatted(zh ? "正在切换…" : "Switching...");
    else if (!player_.trackError().empty()) ImGui::TextWrapped("%s", player_.trackError().c_str());
    if (!subtitleError_.empty()) ImGui::TextWrapped("%s", subtitleError_.c_str());
    ImGui::End();
}

void Controller::setMediaInfo(const std::string& filename) {
    if (filename_ != filename) {
        filename_ = filename;
        metrics_ = {};
        danmaku_.reset();
        Danmaku::Source source;
        if (player_.canProbeLocalVideo()) {
            source = Danmaku::identify(filename, true);
        } else if (player_.isCurrentSourceNetwork() && !player_.getLastPageUrl().empty()) {
            // The browser may have navigated to a different video or part before handoff.
            const auto& stream = player_.getLastExtractedInfo();
            if (!stream.isLive)
                source = Danmaku::identify(stream.originalUrl.empty() ? filename : stream.originalUrl, false);
        }
        if (source) danmaku_ = std::make_unique<DanmakuOverlay>(std::move(source));
        window_.setSubtitleDropCallback([this](const std::string& path) { pendingSubtitleFile_ = path; });
        useExternal_ = false;
        externalSubtitle_.reset();
        if (player_.localMedia()) {
            const auto sidecar = ExternalSubtitle::findSidecar(filename);
            if (!sidecar.empty()) loadSubtitle(sidecar, true);
        }
        const auto& tracks = player_.tracks();
        if (std::any_of(tracks.begin(), tracks.end(), [](const TrackInfo& t) {
                return t.type == TrackType::Subtitle && !t.supported;
            })) {
            if (auto* toasts = player_.getToastManager())
                toasts->show({ToastType::Warning, isChineseUi() ? "部分字幕不支持" : "Unsupported subtitles",
                              isChineseUi() ? "按 T 选择文字轨或加载外挂字幕" : "Press T for text tracks or external subtitles"});
        }
    }
    cancelGopProbe();
    gopProbeRequested_ = false;
    const MediaInfo* media = player_.getMediaInfo();
    const auto video = media ? media->getVideoStreamInfo() : StreamInfo{};
    const int audioIndex = player_.selectedAudioOrdinal();
    const auto audio = media ? media->getAudioStreamInfo(audioIndex) : StreamInfo{};
    pendingLuaSeekProgress_ = -1.0;
    videoWidth_ = video.width;
    videoHeight_ = video.height;
    videoFps_ = video.fps;
    videoGopSize_ = video.gopSize;
    // Cache the playback snapshot once per source/quality/track change. The skin
    // never needs a live AVFormatContext, nor a signed URL as its display title.
    std::string title = filename;
    if (player_.isCurrentSourceNetwork()) {
        title = player_.getLastExtractedInfo().title;
        if (title.empty() && media) title = media->getMetadata("title");
        if (title.empty() || title.find("://") != std::string::npos) {
            title = filename.substr(0, filename.find_first_of("?#"));
            const auto slash = title.find_last_of('/');
            const auto scheme = title.find("://");
            title = slash == std::string::npos || (scheme != std::string::npos && slash <= scheme + 2)
                ? "" : title.substr(slash + 1);
        }
    } else {
        title = filename.substr(filename.find_last_of("/\\") + 1);
    }
    std::replace_if(title.begin(), title.end(), [](unsigned char c) { return c < 32; }, ' ');
    mediaFields_ = {
        {"title", title}, {"format", media ? media->getFormatName() : ""},
        {"brand", media ? media->getMetadata("major_brand") : ""},
        {"artist", media ? media->getMetadata("artist") : ""},
        {"album", media ? media->getMetadata("album") : ""},
        {"fileSize", std::to_string(media && !player_.isCurrentSourceNetwork() ? media->getFileSize() : 0)},
        {"bitrate", std::to_string(media ? media->getBitrate() : 0)},
        {"subtitles", std::to_string(media ? media->getSubtitleStreamCount() : 0)},
        {"width", std::to_string(video.width)}, {"height", std::to_string(video.height)},
        {"aspect", video.displayAspect}, {"fps", std::to_string(video.fps)},
        {"videoCodec", video.codecName}, {"videoProfile", video.profile}, {"level", video.level},
        {"videoRate", std::to_string(video.bitrate)}, {"frames", std::to_string(video.numFrames)},
        {"estimatedFrames", video.framesEstimated ? "true" : "false"},
        {"pixels", video.pixelFormat}, {"depth", std::to_string(video.pixelDepth)},
        {"primaries", video.colorPrimaries}, {"matrix", video.colorSpace}, {"transfer", video.colorTransfer}, {"range", video.colorRange},
        {"audioCount", std::to_string(media ? media->getAudioStreamCount() : 0)},
        {"audioNumber", std::to_string(audioIndex + 1)}, {"language", audio.language},
        {"audioCodec", audio.codecName}, {"audioProfile", audio.profile},
        {"sampleRate", std::to_string(audio.sampleRate)}, {"channels", std::to_string(audio.channels)},
        {"channelLayout", audio.channelLayout}, {"sampleFormat", audio.sampleFormat},
        {"audioRate", std::to_string(audio.bitrate)}
    };
    LOG_INFO("Controller: Media info set - " + filename);
}

void Controller::setWebVideoInfo(const std::string& uploader, const std::string& platform,
                                  int64_t viewCount, const std::string& uploadDate) {
    webUploader_ = uploader;
    webPlatform_ = platform;
    webViewCount_ = viewCount;
    webUploadDate_ = uploadDate;
    LOG_INFO("Controller: Web video info set - platform=" + platform + " uploader=" + uploader);
}

void Controller::setQualities(const std::vector<QualityItem>& qualities, const std::string& currentLabel) {
    qualities_ = qualities;
    currentQualityLabel_ = currentLabel;
    LOG_INFO("Controller: Qualities set - current=" + currentLabel + " count=" + std::to_string(qualities.size()));
}

// ===== 底部统一浮层 =====

std::string Controller::stateText(PlayerState state) {
    switch (state) {
        case PlayerState::IDLE:    return "IDLE";
        case PlayerState::OPENING: return "OPENING";
        case PlayerState::PLAYING: return "PLAYING";
        case PlayerState::PAUSED:  return "PAUSED";
        case PlayerState::STOPPED: return "STOPPED";
        case PlayerState::ERRORED: return "ERROR";
        default:                   return "UNKNOWN";
    }
}

std::string Controller::formatTime(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total = static_cast<int>(seconds);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    std::ostringstream oss;
    if (h > 0) {
        oss << std::setfill('0') << std::setw(2) << h << ":"
            << std::setfill('0') << std::setw(2) << m << ":"
            << std::setfill('0') << std::setw(2) << s;
    } else {
        oss << std::setfill('0') << std::setw(2) << m << ":"
            << std::setfill('0') << std::setw(2) << s;
    }
    return oss.str();
}

// ============================================================
// 字幕相关实现
// ============================================================

void Controller::setSubtitleEnabled(bool enabled) {
    subtitleEnabled_ = enabled;
    Config::getInstance().set(&Config::Settings::subtitleEnabled, enabled);
    Config::getInstance().save();
}

void Controller::startDownload() {
    if (currentSourceUrl_.empty() || isDownloading_.load()) return;
    const char* dir = tinyfd_selectFolderDialog(translateUi("Select Download Directory").c_str(), nullptr);
    if (!dir) return;

    isDownloading_ = true;
    downloadProgress_ = 0.0f;
    {
        std::lock_guard<std::mutex> lk(downloadMutex_);
        downloadMode_ = 0;
        downloadState_ = 0;
        downloadSpeed_.clear();
        downloadEta_.clear();
        downloadFileSize_.clear();
        downloadSavedTime_.clear();
        downloadDecoder_ = "BYPASS";
        downloadEncoder_ = "BYPASS";
        downloadZeroCopy_ = "N/A";
    }
    downloader_ = std::make_unique<Downloader>();
    downloader_->start(player_.getDownloadSession(), dir,
        [this](const DownloadProgress& progress) {
            downloadProgress_.store(progress.progress, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(downloadMutex_);
            downloadMode_ = static_cast<int>(progress.mode);
            downloadState_ = static_cast<int>(progress.state);
            downloadSpeed_ = progress.speed;
            downloadEta_ = progress.eta;
            downloadFileSize_ = progress.fileSize;
            downloadSavedTime_ = progress.savedTime;
            downloadDecoder_ = progress.decoder;
            downloadEncoder_ = progress.encoder;
            downloadZeroCopy_ = progress.zeroCopy;
        },
        [this](bool ok, const std::string& path, const std::string& err) {
            isDownloading_ = false;
            LOG_INFO("Download " + std::string(ok ? "OK" : "FAIL") + " " + path + " " + err);
        });
}

} // namespace FluxPlayer
