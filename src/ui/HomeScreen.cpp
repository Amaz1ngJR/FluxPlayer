#include "FluxPlayer/ui/HomeScreen.h"

#include "FluxPlayer/ui/FluxUI/ImGuiBackend.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/ui/UiContext.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/HardwareInfo.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/ResumePolicy.h"

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <tinyfiledialogs.h>
#ifdef __APPLE__
#include <VideoToolbox/VTVideoEncoderList.h>
#include <VideoToolbox/VTDecompressionSession.h>
#endif
extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <utility>

namespace FluxPlayer {
namespace {
HomeScreen* g_homeScreenInstance = nullptr;

std::string codecs(bool avc, bool hevc) {
    if (avc && hevc) return "H.264 / H.265";
    return avc ? "H.264" : hevc ? "H.265" : "";
}

// 首页描述的是可用能力，不能用当前是否有编码任务来判断。
// macOS 的 FFmpeg 可能只有软件回退，需同时检查系统硬件编码器列表。
std::string availableEncoders() {
#ifdef __APPLE__
    CFArrayRef list = nullptr;
    if (VTCopyVideoEncoderList(nullptr, &list) != noErr || !list) return {};
    bool avc = false, hevc = false;
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i) {
        const auto entry = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        if (CFDictionaryGetValue(entry, kVTVideoEncoderList_IsHardwareAccelerated) != kCFBooleanTrue)
            continue;
        const auto type = static_cast<CFNumberRef>(CFDictionaryGetValue(entry, kVTVideoEncoderList_CodecType));
        int code = 0;
        if (!type || !CFNumberGetValue(type, kCFNumberIntType, &code)) continue;
        if (code == kCMVideoCodecType_H264 && avcodec_find_encoder_by_name("h264_videotoolbox")) avc = true;
        if (code == kCMVideoCodecType_HEVC && avcodec_find_encoder_by_name("hevc_videotoolbox")) hevc = true;
    }
    CFRelease(list);
    return codecs(avc, hevc);
#elif defined(_WIN32)
    const auto vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    if (!vendor) return {};
    const std::string gpu(vendor);
    const char* api = gpu.find("NVIDIA") != std::string::npos ? "_nvenc" :
                      gpu.find("Intel") != std::string::npos ? "_qsv" :
                      gpu.find("AMD") != std::string::npos || gpu.find("ATI") != std::string::npos ? "_amf" : nullptr;
    if (!api) return {};
    return codecs(avcodec_find_encoder_by_name((std::string("h264") + api).c_str()),
                  avcodec_find_encoder_by_name((std::string("hevc") + api).c_str()));
#else
    return {};
#endif
}

std::string availableDecoders() {
#ifdef __APPLE__
    return codecs(VTIsHardwareDecodeSupported(kCMVideoCodecType_H264),
                  VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC));
#else
    std::string result;
    for (const auto& item : HardwareInfo::detectAvailableDecoders()) {
        if (!item.isHardware) continue;
        if (!result.empty()) result += " / ";
        result += item.codecName;
    }
    return result;
#endif
}
}

HomeScreen::HomeScreen(UiContext& ui) : ui_(ui) {}

HomeScreen::~HomeScreen() {
    destroy();
}

bool HomeScreen::init() {
    if (!ui_.initialized() || !ui_.window()) {
        LOG_ERROR("HomeScreen::init: UiContext not initialized");
        return false;
    }

    g_homeScreenInstance = this;
    glfwSetDropCallback(ui_.window()->getGLFWWindow(),
        [](GLFWwindow*, int count, const char** paths) {
            if (count > 0 && g_homeScreenInstance) {
                g_homeScreenInstance->droppedFile_ = paths[0];
                g_homeScreenInstance->dropReceived_ = true;
            }
        });

    luaBackend_ = std::make_unique<FluxUI::ImGuiBackend>(ui_.defaultFont(), ui_.titleFont(), ui_.monoFont());
    auto& skins = SkinManager::instance();
    skins.setLuaActionHandler(
        [this](const std::string& action,
               const std::unordered_map<std::string, std::string>& payload) {
            handleLuaAction(action, payload);
        });
    skins.setLuaDataProvider([this](const std::string& name) { return provideLuaData(name); });

    HardwareInfo::startBenchmarkAsync();
    history_ = HistoryStore::loadAll();
    thumbnails_.clear();
    for (const auto& entry : history_) thumbnails_[entry.id] = HistoryStore::thumbnailFor(entry.path);
    LOG_INFO("HomeScreen initialized with Lua-owned UI");
    return true;
}

void HomeScreen::destroy() {
    if (g_homeScreenInstance == this && ui_.window()) {
        glfwSetDropCallback(ui_.window()->getGLFWWindow(), nullptr);
    }
    SkinManager::instance().setLuaActionHandler({});
    SkinManager::instance().setLuaDataProvider({});
    luaBackend_.reset();
    g_homeScreenInstance = nullptr;
}

void HomeScreen::setErrorMessage(const std::string& message) {
    errorMessage_ = message;
}

HomeScreenResult HomeScreen::run() {
    HomeScreenResult result{};
    Window* window = ui_.window();
    if (!window) {
        result.shouldQuit = true;
        return result;
    }

    while (!window->shouldClose()) {
        window->pollEvents();
        if (dropReceived_) {
            dropReceived_ = false;
            if (errorMessage_.empty()) {
                selectedFile_ = droppedFile_;
                fileSelected_ = true;
            }
        }

        UiContext::beginFrame();
        const auto errorPopup = translateUi("Media error") + "###homeMediaError";
        if (!errorMessage_.empty() && !ImGui::IsPopupOpen(errorPopup.c_str())) {
            ImGui::OpenPopup(errorPopup.c_str());
        }
        renderUI();
        if (!errorMessage_.empty()) {
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                                    {0.5f, 0.5f});
            if (ImGui::BeginPopupModal(errorPopup.c_str(), nullptr,
                                       ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
                const auto message = translateUi(errorMessage_);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 28.0f);
                ImGui::TextUnformatted(message.c_str());
                ImGui::PopTextWrapPos();
                const auto dismiss = translateUi("OK");
                if (ImGui::Button(dismiss.c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    errorMessage_.clear();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }

        if (fileSelected_ || mergeRequested_ || superResolutionRequested_ || settingsRequested_) {
            result.mediaPath = fileSelected_ ? selectedFile_ : std::string{};
            result.openMerge = std::exchange(mergeRequested_, false);
            result.openSuperResolution = std::exchange(superResolutionRequested_, false);
            result.openSettings = std::exchange(settingsRequested_, false);
            fileSelected_ = false;
            ImGui::EndFrame();
            break;
        }

        ImGui::Render();
        int displayWidth = 0;
        int displayHeight = 0;
        glfwGetFramebufferSize(window->getGLFWWindow(), &displayWidth, &displayHeight);
        glViewport(0, 0, displayWidth, displayHeight);
        if (auto skin = SkinManager::instance().current()) {
            glClearColor(skin->colors.bgVoid.r, skin->colors.bgVoid.g, skin->colors.bgVoid.b, 1.0f);
        } else {
            glClearColor(0.07f, 0.07f, 0.09f, 1.0f);
        }
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        window->swapBuffers();
    }

    result.shouldQuit = window->shouldClose() && result.mediaPath.empty() &&
                        !result.openMerge && !result.openSuperResolution && !result.openSettings;
    return result;
}

void HomeScreen::renderUI() {
    if (!luaBackend_) return;
    auto& skins = SkinManager::instance();
    const ImGuiIO& io = ImGui::GetIO();
    const FluxUI::Rect bounds{0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y};
    if (!skins.hasLuaSurface("home") ||
        !skins.renderLuaSurface("home", *luaBackend_, bounds, io.DeltaTime)) {
        LOG_ERROR("Active skin does not provide a valid Lua home surface");
    }
}

void HomeScreen::chooseLocalFile() {
    const char* filters[] = {
        "*.mp4", "*.mkv", "*.avi", "*.mov", "*.flv", "*.wmv", "*.webm", "*.ts",
        "*.m4v", "*.3gp", "*.mp3", "*.wav", "*.flac", "*.aac", "*.ogg", "*.m4a",
        "*.mka", "*.opus", "*.jpg", "*.jpeg", "*.png", "*.yuv", "*.nv12"
    };
    const char* selected = tinyfd_openFileDialog(translateUi("Select Media File").c_str(), "", 23, filters,
                                                  translateUi("Media Files").c_str(), 0);
    if (!selected) return;
    selectedFile_ = selected;
    fileSelected_ = true;
    errorMessage_.clear();
}

std::vector<std::unordered_map<std::string, std::string>>
HomeScreen::provideLuaData(const std::string& name) const {
    std::vector<std::unordered_map<std::string, std::string>> rows;
    if (name == "hardware") {
        const auto performance = HardwareInfo::estimatePerformance();
        static const auto decoder = availableDecoders();
        static const auto encoder = availableEncoders();
        static const auto gpu = HardwareInfo::getGPUInfo();
        const bool enabled = Config::getInstance().read(&Config::Settings::hwaccel);
        const bool decoding = enabled && !decoder.empty();
        const auto cap = performance.maxSpeed1080p;
        const char* tier = performance.benchmarkRunning ? "Testing" :
                           cap >= 16 ? "Top tier" : cap >= 8 ? "High performance" :
                           cap >= 4 ? "Medium" : "Basic";
        rows.push_back({
            {"gpu", gpu},
            {"backend", decoding ? HardwareInfo::getCurrentHardwareDevice() : "Software"},
            {"device", gpu + " (" + HardwareInfo::getCurrentHardwareDeviceDisplay() + ")"},
            {"decoder", decoding ? decoder : "Software decode"},
            {"encoder", encoder},
            {"tier", performance.performanceTier},
            {"tierLabel", tier},
            {"speed1080", std::to_string(cap)},
            {"speed4k", std::to_string(performance.maxSpeed4K)},
            {"enabled", decoding ? "enabled" : "disabled"}
        });
        return rows;
    }
    if (name == "error" && !errorMessage_.empty()) {
        rows.push_back({{"message", errorMessage_}});
        return rows;
    }
    if (name != "history") return rows;

    const bool chinese = Config::getInstance().read(&Config::Settings::uiLanguage) == "zh-CN";
    rows.reserve(history_.size());
    for (const auto& entry : history_) {
        const auto thumbnail = thumbnails_.find(entry.id);
        const bool resumable = ResumePolicy::eligible(entry);
        const auto duration = ResumePolicy::formatTime(entry.duration);
        const auto position = ResumePolicy::formatTime(entry.lastPosition);
        rows.push_back({
            {"id", entry.id},
            {"path", entry.path},
            {"title", entry.title},
            {"thumbnail", thumbnail == thumbnails_.end() ? "" : thumbnail->second},
            {"position", resumable ? position : ""},
            {"duration", duration},
            {"lastPosition", std::to_string(entry.lastPosition)},
            {"progress", resumable ? std::to_string(entry.lastPosition / entry.duration) : "0"},
            {"progressText", resumable ? (chinese ? "已看 " : "Watched ") + position + " / " + duration : duration},
            {"source", entry.platform.empty()
                ? (entry.sourceType == HistorySourceType::LocalFile ? "local" : "stream")
                : entry.platform},
            {"index", std::to_string(rows.size() + 1)}
        });
    }
    return rows;
}

void HomeScreen::handleLuaAction(
    const std::string& action,
    const std::unordered_map<std::string, std::string>& payload) {
    if (action == "openLocalFile") {
        chooseLocalFile();
    } else if (action == "openSettings") {
        settingsRequested_ = true;
    } else if (action == "openSuperResolution") {
        superResolutionRequested_ = true;
    } else if (action == "openMerge") {
        mergeRequested_ = true;
    } else if (action == "playUrl") {
        const auto it = payload.find("url");
        if (it == payload.end() || it->second.empty()) return;
        selectedFile_ = it->second;
        fileSelected_ = true;
        errorMessage_.clear();
    } else if (action == "replayHistory") {
        const auto it = payload.find("path");
        if (it == payload.end() || it->second.empty()) return;
        selectedFile_ = it->second;
        fileSelected_ = true;
        errorMessage_.clear();
    } else if (action == "clearHistory") {
        std::string error;
        if (HistoryStore::clear(&error)) history_.clear();
        else errorMessage_ = "清空历史失败: " + error;
    } else if (action == "removeHistory") {
        const auto it = payload.find("id");
        if (it == payload.end() || it->second.empty()) return;
        std::string error;
        if (!HistoryStore::remove(it->second, &error)) {
            errorMessage_ = "删除历史失败: " + error;
            return;
        }
        history_.erase(std::remove_if(history_.begin(), history_.end(),
                                      [&](const HistoryEntry& entry) {
                                          return entry.id == it->second;
                                      }), history_.end());
    } else if (action != "widgetChanged") {
        LOG_WARN("Lua skin rejected unknown action: " + action);
    }
}

} // namespace FluxPlayer
