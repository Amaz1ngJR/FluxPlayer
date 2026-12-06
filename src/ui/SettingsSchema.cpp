/**
 * @file SettingsSchema.cpp
 * @brief 设置项注册表实现：把 Lua 的 configChanged 落到 Config / 播放器 / 日志 / 皮肤
 *
 * 每个设置项的 write 都遵循同一约定：解析 → 校验 → 落地 → save()。
 * save() 只在这一处调用，因此「改设置就持久化」不需要在皮肤或绘制代码里重复。
 */

#include "FluxPlayer/ui/SettingsSchema.h"

#include "FluxPlayer/renderer/DisplayGeometry.h"
#include "FluxPlayer/renderer/PictureSettings.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/SettingsParsing.h"

#include <cstdio>

namespace FluxPlayer {
namespace {

// ─── 取值辅助 ──────────────────────────────────────────────────────────────

using namespace SettingsParsing;

std::string boolText(bool value) { return value ? "true" : "false"; }

/// 写失败只记日志，不回滚本次会话的内存值，也不保证重启后保留。
void persist() {
    if (!Config::getInstance().save()) {
        LOG_WARN("Settings: config save failed, change is active but not persisted");
    }
}

// ─── 各设置项 ──────────────────────────────────────────────────────────────
//
// 命名：<group>_<name>_read / _write。新增设置项时在这里加一对函数，
// 再到下面的表里登记一行即可，绘制代码无需改动。

// ── Playback ──
std::string loop_read() { return boolText(Config::getInstance().read(&Config::Settings::loopPlayback)); }
bool loop_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::loopPlayback, enabled);
    persist();
    return true;
}

// 默认播放速度：候选固定（与旧版 kSpeedVals 一致），存原始数值便于比较
const SettingOption kSpeedOptions[] = {
    {"0.5", "0.5x"}, {"0.75", "0.75x"}, {"1", "1.0x"}, {"1.25", "1.25x"}, {"1.5", "1.5x"},
    {"2", "2.0x"}, {"4", "4.0x"}, {"8", "8.0x"}, {"16", "16.0x"},
};
std::string speed_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", Config::getInstance().read(&Config::Settings::playbackSpeed));
    return buf;
}
bool speed_write(const std::string& value) {
    // 只接受候选档位：这是下拉控件，落到别的值会让界面上「没有选中项」
    double speed;
    if (!parsePlaybackSpeed(value, speed)) return false;
    Config::getInstance().set(&Config::Settings::playbackSpeed, speed);
    persist();
    return true;
}

std::string frameInterp_read() { return boolText(Config::getInstance().read(&Config::Settings::frameInterpolation)); }
bool frameInterp_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::frameInterpolation, enabled);
    persist();
    return true;
}

std::string hwaccel_read() { return boolText(Config::getInstance().read(&Config::Settings::hwaccel)); }
bool hwaccel_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::hwaccel, enabled);
    persist();
    return true;
}

std::string mediaInfo_read() { return boolText(Config::getInstance().read(&Config::Settings::showMediaInfo)); }
bool mediaInfo_write(const std::string& value) {
    bool show = false;
    if (!parseBool(value, show)) return false;
    Config::getInstance().set(&Config::Settings::showMediaInfo, show);
    persist();
    return true;
}

std::string stats_read() { return boolText(Config::getInstance().read(&Config::Settings::showStats)); }
bool stats_write(const std::string& value) {
    bool show = false;
    if (!parseBool(value, show)) return false;
    Config::getInstance().set(&Config::Settings::showStats, show);
    persist();
    return true;
}

// 窗口尺寸与 UI 可见性：只在启动时读取，因此标记为需重启
std::string windowWidth_read() { return std::to_string(Config::getInstance().read(&Config::Settings::windowWidth)); }
bool windowWidth_write(const std::string& value) {
    int w = 960;
    if (!parseClampedInt(value, kWindowWidthMin, kWindowWidthMax, w)) return false;
    Config::getInstance().set(&Config::Settings::windowWidth, w);
    persist();
    return true;
}
std::string windowHeight_read() { return std::to_string(Config::getInstance().read(&Config::Settings::windowHeight)); }
bool windowHeight_write(const std::string& value) {
    int h = 600;
    if (!parseClampedInt(value, kWindowHeightMin, kWindowHeightMax, h)) return false;
    Config::getInstance().set(&Config::Settings::windowHeight, h);
    persist();
    return true;
}
std::string uiVisible_read() { return boolText(Config::getInstance().read(&Config::Settings::uiVisible)); }
bool uiVisible_write(const std::string& value) {
    bool show = true;
    if (!parseBool(value, show)) return false;
    Config::getInstance().set(&Config::Settings::uiVisible, show);
    persist();
    return true;
}

// 音量：既是运行时状态（立即作用到播放器）也是配置项（下次启动的初始音量）。
// 皮肤用 0..1 的滑块驱动，这里同时落盘与作用到当前会话。
std::string volume_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(Config::getInstance().read(&Config::Settings::volume)));
    return buf;
}
bool volume_write(const std::string& value) {
    double vol = 1.0;
    if (!parseClampedDouble(value, kVolumeMin, kVolumeMax, vol)) return false;
    Config::getInstance().set(&Config::Settings::volume, static_cast<float>(vol));
    persist();
    return true;
}

// ── Subtitles ──
std::string aiHints_read() { return Config::getInstance().read(&Config::Settings::aiSubtitleHints); }
bool aiHints_write(const std::string& value) {
    if (value.size() > 1024 || value.find_first_of("\r\n") != std::string::npos) return false;
    Config::getInstance().set(&Config::Settings::aiSubtitleHints, value);
    persist(); return true;
}
std::string aiEnabled_read() { return boolText(Config::getInstance().read(&Config::Settings::aiSubtitlesEnabled)); }
bool aiEnabled_write(const std::string& value) {
    bool enabled;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::aiSubtitlesEnabled, enabled);
    persist(); return true;
}
std::string aiModel_read() { return Config::getInstance().read(&Config::Settings::aiSubtitleModel); }
bool aiModel_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::aiSubtitleModel, value);
    persist(); return true;
}
std::string aiLanguage_read() { return Config::getInstance().read(&Config::Settings::aiSubtitleLanguage); }
bool aiLanguage_write(const std::string& value) {
    if (value.empty() || value.size() > 16 || value.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != std::string::npos) return false;
    Config::getInstance().set(&Config::Settings::aiSubtitleLanguage, value);
    persist(); return true;
}
std::string aiGpu_read() { return boolText(Config::getInstance().read(&Config::Settings::aiSubtitleGpu)); }
bool aiGpu_write(const std::string& value) {
    bool enabled;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::aiSubtitleGpu, enabled);
    persist(); return true;
}
std::string subtitleEnabled_read() { return boolText(Config::getInstance().read(&Config::Settings::subtitleEnabled)); }
bool subtitleEnabled_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::subtitleEnabled, enabled);
    persist();
    return true;
}

std::string subtitleScale_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", Config::getInstance().read(&Config::Settings::subtitleFontScale));
    return buf;
}
bool subtitleScale_write(const std::string& value) {
    double scale = 1.4;
    if (!parseClampedDouble(value, kSubtitleFontScaleMin, kSubtitleFontScaleMax, scale)) return false;
    Config::getInstance().set(&Config::Settings::subtitleFontScale, static_cast<float>(scale));
    persist();
    return true;
}

std::string subtitleFont_read() { return Config::getInstance().read(&Config::Settings::subtitleFontPath); }
bool subtitleFont_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::subtitleFontPath, value);
    persist();
    return true;
}

// ── Capture（截图 / 录制）──
std::string screenshotDir_read() { return Config::getInstance().read(&Config::Settings::screenshotDir); }
bool screenshotDir_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::screenshotDir, value);
    persist();
    return true;
}

// 截图格式：png/jpg 为编码输出，yuv(I420)/nv12 为原始数据（调试与画质对比用）
const SettingOption kFormatOptions[] = {
    {"png", "png"}, {"jpg", "jpg"}, {"yuv", "yuv (I420)"}, {"nv12", "nv12"},
};
std::string screenshotFormat_read() { return Config::getInstance().read(&Config::Settings::screenshotFormat); }
bool screenshotFormat_write(const std::string& value) {
    static const char* kAllowed[] = {"png", "jpg", "yuv", "nv12"};
    bool ok = false;
    for (const char* a : kAllowed) if (value == a) ok = true;
    if (!ok) return false;
    Config::getInstance().set(&Config::Settings::screenshotFormat, value);
    persist();
    return true;
}

std::string screenshotSound_read() { return boolText(Config::getInstance().read(&Config::Settings::screenshotSound)); }
bool screenshotSound_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::screenshotSound, enabled);
    persist();
    return true;
}

std::string screenshotToast_read() { return boolText(Config::getInstance().read(&Config::Settings::screenshotToast)); }
bool screenshotToast_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::screenshotToast, enabled);
    persist();
    return true;
}

std::string screenshotFlash_read() { return boolText(Config::getInstance().read(&Config::Settings::screenshotFlash)); }
bool screenshotFlash_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::screenshotFlash, enabled);
    persist();
    return true;
}

std::string recordDir_read() { return Config::getInstance().read(&Config::Settings::recordDir); }
bool recordDir_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::recordDir, value);
    persist();
    return true;
}

// ── Proxy ──
std::string proxyEnabled_read() { return boolText(Config::getInstance().read(&Config::Settings::proxyEnabled)); }
bool proxyEnabled_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::proxyEnabled, enabled);
    persist();
    return true;
}

std::string httpProxy_read() { return Config::getInstance().read(&Config::Settings::httpProxy); }
bool httpProxy_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::httpProxy, value);
    persist();
    return true;
}

std::string socksProxy_read() { return Config::getInstance().read(&Config::Settings::socksProxy); }
bool socksProxy_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::socksProxy, value);
    persist();
    return true;
}

// ── Logging ──
const SettingOption kLogLevelOptions[] = {
    {"DEBUG", "DEBUG"}, {"INFO", "INFO"}, {"WARN", "WARN"}, {"ERROR", "ERROR"},
};
std::string logLevel_read() { return Config::getInstance().read(&Config::Settings::logLevel); }
bool logLevel_write(const std::string& value) {
    // 白名单：Logger 只认这四个，写入未知值会让日志静默消失
    if (value != "DEBUG" && value != "INFO" && value != "WARN" && value != "ERROR") return false;
    Config::getInstance().set(&Config::Settings::logLevel, value);
    // 日志级别是立即生效的运行时状态，不能只落盘
    Logger::getInstance().setLogLevel(
        value == "DEBUG" ? LogLevel::LOG_DEBUG :
        value == "INFO"  ? LogLevel::LOG_INFO  :
        value == "WARN"  ? LogLevel::LOG_WARN  : LogLevel::LOG_ERROR);
    persist();
    return true;
}

std::string logFileEnabled_read() { return boolText(Config::getInstance().read(&Config::Settings::logFileEnabled)); }
bool logFileEnabled_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::logFileEnabled, enabled);
    // 文件日志开关切换后必须立刻生效，否则用户以为开了却没写文件
    if (enabled) {
        const std::string path = Config::getInstance().read(&Config::Settings::logFilePath);
        Logger::getInstance().enableFileOutput(path);
    } else {
        Logger::getInstance().disableFileOutput();
    }
    persist();
    return true;
}

std::string logFilePath_read() { return Config::getInstance().read(&Config::Settings::logFilePath); }
bool logFilePath_write(const std::string& value) {
    Config::getInstance().set(&Config::Settings::logFilePath, value);
    if (Config::getInstance().read(&Config::Settings::logFileEnabled)) {
        Logger::getInstance().enableFileOutput(value);
    }
    persist();
    return true;
}

std::string tcpLogPort_read() { return std::to_string(Config::getInstance().read(&Config::Settings::tcpLogPort)); }
bool tcpLogPort_write(const std::string& value) {
    int port = 9999;
    if (!parseClampedInt(value, kTcpLogPortMin, kTcpLogPortMax, port)) return false;
    Config::getInstance().set(&Config::Settings::tcpLogPort, port);
    persist();
    return true;
}

// ── Appearance ──
constexpr SettingOption kLanguageOptions[] = {{"en", "English"}, {"zh-CN", "简体中文"}};

std::string uiLanguage_read() { return Config::getInstance().read(&Config::Settings::uiLanguage); }
bool uiLanguage_write(const std::string& value) {
    if (value != "en" && value != "zh-CN") return false;
    Config::getInstance().set(&Config::Settings::uiLanguage, value);
    persist();
    return true;
}

std::string skinId_read() { return Config::getInstance().read(&Config::Settings::skinId); }
bool skinId_write(const std::string& value) {
    // 皮肤切换可能失败（目录损坏、脚本报错）：失败就保留原皮肤与原配置，
    // 皮肤列表里会把它标成 [INVALID]，不必回滚配置。
    if (!SkinManager::instance().selectSkin(value)) {
        LOG_WARN("Settings: skin switch failed, keeping current skin: " + value);
        return false;
    }
    Config::getInstance().set(&Config::Settings::skinId, value);
    persist();
    return true;
}

std::string skinHotReload_read() { return boolText(Config::getInstance().read(&Config::Settings::skinHotReload)); }
bool skinHotReload_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::skinHotReload, enabled);
    SkinManager::instance().setHotReloadEnabled(enabled);
    persist();
    return true;
}

// ── Picture ──
//
// 画质项的写入只负责落盘；让当前会话立即生效由 Controller 在 configChanged 分派里
// 调用 Player::applyPictureSettings() 完成——Schema 不认识 Player，反向依赖会形成环。

const SettingOption kPresetOptions[] = {
    {"off", "Off (original)"}, {"standard", "Standard"}, {"high", "High"}, {"custom", "Custom"},
};
std::string picturePreset_read() { return Config::getInstance().read(&Config::Settings::picturePreset); }
bool picturePreset_write(const std::string& value) {
    PicturePreset preset = PicturePreset::Standard;
    if (!parsePicturePreset(value.c_str(), preset)) return false;
    Config::getInstance().set(&Config::Settings::picturePreset,
                              std::string(picturePresetName(preset)));
    persist();
    return true;
}

const SettingOption kAspectOptions[] = {
    {"fit", "Fit (letterbox)"}, {"fill", "Fill (crop)"},
    {"stretch", "Stretch"},     {"pixel", "1:1 Pixel"},
};
std::string aspectMode_read() { return Config::getInstance().read(&Config::Settings::aspectMode); }
bool aspectMode_write(const std::string& value) {
    ViewportMode mode = ViewportMode::Fit;
    if (!parseViewportMode(value.c_str(), mode)) return false;
    Config::getInstance().set(&Config::Settings::aspectMode,
                              std::string(viewportModeName(mode)));
    persist();
    return true;
}

const SettingOption kScalerOptions[] = {
    {"bilinear", "Bilinear (fast)"}, {"bicubic", "Bicubic"},
    {"lanczos3", "Lanczos3 (sharpest)"},
};
std::string scaler_read() { return Config::getInstance().read(&Config::Settings::pictureScaler); }
bool scaler_write(const std::string& value) {
    ScalerKind kind = ScalerKind::Lanczos3;
    if (!parseScalerKind(value.c_str(), kind)) return false;
    Config::getInstance().set(&Config::Settings::pictureScaler,
                              std::string(scalerKindName(kind)));
    persist();
    return true;
}

std::string lockAspect_read() { return boolText(Config::getInstance().read(&Config::Settings::lockAspectOnResize)); }
bool lockAspect_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::lockAspectOnResize, enabled);
    persist();
    return true;
}

std::string hdrToneMap_read() { return boolText(Config::getInstance().read(&Config::Settings::hdrToneMap)); }
bool hdrToneMap_write(const std::string& value) {
    bool enabled = false;
    if (!parseBool(value, enabled)) return false;
    Config::getInstance().set(&Config::Settings::hdrToneMap, enabled);
    persist();
    return true;
}

std::string targetPeak_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g",
                  Config::getInstance().read(&Config::Settings::targetPeakNits));
    return buf;
}
bool targetPeak_write(const std::string& value) {
    double nits = 200.0;
    if (!parseClampedDouble(value, 80.0, 400.0, nits)) return false;
    Config::getInstance().set(&Config::Settings::targetPeakNits, nits);
    persist();
    return true;
}

std::string pictureDither_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g",
                  Config::getInstance().read(&Config::Settings::pictureDither));
    return buf;
}
bool pictureDither_write(const std::string& value) {
    double dither = 0.0;
    if (!parseClampedDouble(value, 0.0, 2.0, dither)) return false;
    Config::getInstance().set(&Config::Settings::pictureDither, dither);
    persist();
    return true;
}

std::string colorTemp_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g",
                  Config::getInstance().read(&Config::Settings::colorTemperature));
    return buf;
}
bool colorTemp_write(const std::string& value) {
    double kelvin = 6500.0;
    if (!parseClampedDouble(value, 4000.0, 10000.0, kelvin)) return false;
    Config::getInstance().set(&Config::Settings::colorTemperature, kelvin);
    persist();
    return true;
}

std::string gamma_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g",
                  Config::getInstance().read(&Config::Settings::pictureGamma));
    return buf;
}
bool gamma_write(const std::string& value) {
    double gamma = 2.2;
    if (!parseClampedDouble(value, 1.8, 2.8, gamma)) return false;
    Config::getInstance().set(&Config::Settings::pictureGamma, gamma);
    persist();
    return true;
}

std::string saturation_read() {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g",
                  Config::getInstance().read(&Config::Settings::pictureSaturation));
    return buf;
}
bool saturation_write(const std::string& value) {
    double saturation = 1.0;
    if (!parseClampedDouble(value, 0.0, 2.0, saturation)) return false;
    Config::getInstance().set(&Config::Settings::pictureSaturation, saturation);
    persist();
    return true;
}

std::string pictureReset_read() { return {}; }
bool pictureReset_write(const std::string& value) {
    // 动作型设置：value 没有语义，点击即重置三项调色参数到中性值。
    // 只重置色温/gamma/饱和度，不动比例、缩放、HDR 等其他画面设置——
    // 「恢复默认」在这种面板里必须范围可预期，顺手全清会让用户丢掉别的配置。
    (void)value;
    auto& config = Config::getInstance();
    config.set(&Config::Settings::colorTemperature, 6500.0);
    config.set(&Config::Settings::pictureGamma, 2.2);
    config.set(&Config::Settings::pictureSaturation, 1.0);
    persist();
    return true;
}

// ─── 注册表 ────────────────────────────────────────────────────────────────

const SettingEntry kSettings[] = {
    // ── PLAYBACK ──────────────────────────────────────────────────────────
    {"loopPlayback",      "Loop Playback",         SettingType::Boolean, "playback", "PLAYBACK", 0, 0, 0, false, loop_read,      loop_write,      nullptr},
    {"volume",            "Volume",                SettingType::Number,  "playback", "AUDIO", 1.0, kVolumeMin, kVolumeMax, false, volume_read, volume_write, nullptr,
                          nullptr, 0, 0.55},
    // Option 型：候选项由 kSpeedOptions 提供，写入时仍按数值校验
    {"playbackSpeed",     "Default Playback Speed", SettingType::Option, "playback", "PLAYBACK", 0, 0, 0, false,
                          speed_read, speed_write, nullptr,
                          kSpeedOptions, sizeof(kSpeedOptions)/sizeof(kSpeedOptions[0]), 0.55},
    {"frameInterpolation","Frame Interpolation",   SettingType::Boolean, "playback", "PLAYBACK", 0, 0, 0, false, frameInterp_read, frameInterp_write, "Slow-motion only."},
    {"hwaccel",           "Hardware Decoding",     SettingType::Boolean, "playback", "PLAYBACK", 0, 0, 0, true,  hwaccel_read,   hwaccel_write,   "Takes effect when you open the next media or start an offline SR task."},

    // ── SUBTITLES（旧版在 GENERAL 页内的小节）───────────────────────────
    {"aiSubtitlesEnabled", "AI Subtitles", SettingType::Boolean, "subtitle", "SUBTITLES", 0, 0, 0, true, aiEnabled_read, aiEnabled_write, "Local speech recognition; replaces embedded subtitles. Reopen media to apply."},
    {"aiSubtitleModel", "Whisper Model", SettingType::Text, "subtitle", "SUBTITLES", 0, 0, 0, true, aiModel_read, aiModel_write, "Empty uses the built-in small Q3_K. Optional base: https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.bin (141 MiB). Select the downloaded file and reopen media.",
        nullptr, 0, 0.75, PathKind::File, "*.bin", "Select Whisper Model"},
    {"aiSubtitleLanguage", "Speech Language", SettingType::Text, "subtitle", "SUBTITLES", 0, 0, 0, true, aiLanguage_read, aiLanguage_write, "zh / en / ja / auto. Reopen media to apply.", nullptr, 0, 0.55},
    {"aiSubtitleHints", "Recognition Hints", SettingType::Text, "subtitle", "SUBTITLES", 0, 0, 0, true, aiHints_read, aiHints_write, "Names and domain terms, e.g. email, account, login. Use a short list. Reopen media to apply.", nullptr, 0, 0.75},
    {"aiSubtitleGpu", "AI GPU Acceleration", SettingType::Boolean, "subtitle", "SUBTITLES", 0, 0, 0, true, aiGpu_read, aiGpu_write, "Uses the backend enabled in whisper.cpp. Reopen media to apply."},
    {"subtitleEnabled",   "Subtitles",             SettingType::Boolean, "subtitle", "SUBTITLES", 0, 0, 0, false, subtitleEnabled_read, subtitleEnabled_write, nullptr},
    {"subtitleFontScale", "Font Scale",            SettingType::Number,  "subtitle", "SUBTITLES", 1.4, kSubtitleFontScaleMin, kSubtitleFontScaleMax, false, subtitleScale_read, subtitleScale_write, nullptr,
                          nullptr, 0, 0.55},
    {"subtitleFontPath",  "Custom Font Path",      SettingType::Text,    "subtitle", "SUBTITLES", 0, 0, 0, true,  subtitleFont_read, subtitleFont_write, "Path to .ttf/.ttc/.otf. Empty auto-detects a CJK font. Applies on next launch.",
                          nullptr, 0, 0.75, PathKind::File, "*.ttf *.ttc *.otf", "Select Font File"},

    // ── NETWORK（旧版同属 GENERAL 页）─────────────────────────────────
    {"proxyEnabled",      "Use Proxy",             SettingType::Boolean, "proxy", "NETWORK", 0, 0, 0, false, proxyEnabled_read, proxyEnabled_write, nullptr},
    {"httpProxy",         "HTTP Proxy",            SettingType::Text,    "proxy", "NETWORK", 0, 0, 0, false, httpProxy_read,  httpProxy_write,  nullptr,
                          nullptr, 0, 0.75},
    {"socksProxy",        "SOCKS5 Proxy",          SettingType::Text,    "proxy", "NETWORK", 0, 0, 0, false, socksProxy_read, socksProxy_write, "Applied on next stream open.",
                          nullptr, 0, 0.75},

    // ── RECORDING ─────────────────────────────────────────────────────────
    {"recordDir",         "Record Dir",            SettingType::Text,    "capture", "RECORDING", 0, 0, 0, false, recordDir_read, recordDir_write, nullptr,
                          nullptr, 0, 0.62, PathKind::Directory},

    // ── SCREENSHOT ────────────────────────────────────────────────────────
    {"screenshotDir",     "Screenshot Dir",        SettingType::Text,    "capture", "SCREENSHOT", 0, 0, 0, false, screenshotDir_read, screenshotDir_write, nullptr,
                          nullptr, 0, 0.62, PathKind::Directory},
    {"screenshotFormat",  "Format",                SettingType::Option,  "capture", "SCREENSHOT", 0, 0, 0, false,
                          screenshotFormat_read, screenshotFormat_write, nullptr,
                          kFormatOptions, sizeof(kFormatOptions)/sizeof(kFormatOptions[0]), 0.30},
    {"screenshotSound",   "Play sound",            SettingType::Boolean, "capture", "SCREENSHOT", 0, 0, 0, false, screenshotSound_read, screenshotSound_write, nullptr},
    {"screenshotToast",   "Show toast notification", SettingType::Boolean, "capture", "SCREENSHOT", 0, 0, 0, false, screenshotToast_read, screenshotToast_write, nullptr},
    {"screenshotFlash",   "Flash animation",       SettingType::Boolean, "capture", "SCREENSHOT", 0, 0, 0, false, screenshotFlash_read, screenshotFlash_write, nullptr},

    // ── PANELS（旧版在 CAPTURE 页）─────────────────────────────────────
    {"showMediaInfo",     "Show Media Info Panel", SettingType::Boolean, "panels", "PANELS", 0, 0, 0, false, mediaInfo_read, mediaInfo_write, nullptr},
    {"showStats",         "Show Statistics Panel", SettingType::Boolean, "panels", "PANELS", 0, 0, 0, false, stats_read,     stats_write,     nullptr},

    // ── GENERAL（窗口与 UI 可见性；旧版设置面板里没有，按 ini 补上）──
    {"windowWidth",       "Window Width",          SettingType::Integer, "general", "WINDOW", 960, kWindowWidthMin, kWindowWidthMax, true, windowWidth_read, windowWidth_write, "Applied on next launch.", nullptr, 0, 0.30},
    {"windowHeight",      "Window Height",         SettingType::Integer, "general", "WINDOW", 600, kWindowHeightMin, kWindowHeightMax, true, windowHeight_read, windowHeight_write, "Applied on next launch.", nullptr, 0, 0.30},
    {"uiVisible",         "Show Controls On Start", SettingType::Boolean, "general", "WINDOW", 0, 0, 0, false, uiVisible_read, uiVisible_write, nullptr},

    // ── LOGGING ───────────────────────────────────────────────────────────
    {"logLevel",          "Log Level",             SettingType::Option,  "logging", "LOGGING", 0, 0, 0, false,
                          logLevel_read, logLevel_write, nullptr,
                          kLogLevelOptions, sizeof(kLogLevelOptions)/sizeof(kLogLevelOptions[0]), 0.40},
    {"logFileEnabled",    "Write log to file",     SettingType::Boolean, "logging", "LOGGING", 0, 0, 0, false, logFileEnabled_read, logFileEnabled_write, nullptr},
    {"logFilePath",       "Log File Path",         SettingType::Text,    "logging", "LOGGING", 0, 0, 0, false, logFilePath_read, logFilePath_write, "Base path; date/index added automatically. Empty = app cache dir.",
                          nullptr, 0, 0.62, PathKind::File, "*.log", "Select Log File"},
    {"tcpLogPort",        "TCP Log Port",          SettingType::Integer, "logging", "LOGGING", 9999, kTcpLogPortMin, kTcpLogPortMax, true, tcpLogPort_read, tcpLogPort_write, "Requires restart.",
                          nullptr, 0, 0.62},

    // ── PICTURE ───────────────────────────────────────────────────────────
    {"picturePreset",     "Quality Preset",        SettingType::Option,  "picture", "PICTURE / COLOR", 0, 0, 0, false,
                          picturePreset_read, picturePreset_write, "Off matches the previous version pixel for pixel.",
                          kPresetOptions, sizeof(kPresetOptions)/sizeof(kPresetOptions[0]), 0.55},
    {"aspectMode",        "Aspect",                SettingType::Option,  "picture", "PICTURE / GEOMETRY", 0, 0, 0, false,
                          aspectMode_read, aspectMode_write, "Fit keeps the whole frame; fill crops to fill the screen.",
                          kAspectOptions, sizeof(kAspectOptions)/sizeof(kAspectOptions[0]), 0.55},
    {"pictureScaler",     "Scaler",                SettingType::Option,  "picture", "PICTURE / GEOMETRY", 0, 0, 0, false,
                          scaler_read, scaler_write, "Only used when the display size differs from the video size.",
                          kScalerOptions, sizeof(kScalerOptions)/sizeof(kScalerOptions[0]), 0.55},
    {"lockAspectOnResize","Lock Aspect on Resize", SettingType::Boolean, "picture", "PICTURE / GEOMETRY", 0, 0, 0, false,
                          lockAspect_read, lockAspect_write, "Keeps the window at the video aspect while dragging (windowed only)."},
    {"hdrToneMap",        "HDR Tone Mapping",      SettingType::Boolean, "picture", "PICTURE / HDR", 0, 0, 0, false,
                          hdrToneMap_read, hdrToneMap_write, "Maps PQ/HLG highlights instead of clipping them to white."},
    {"targetPeakNits",    "HDR Peak (nits)",       SettingType::Number,  "picture", "PICTURE / HDR", 200.0, 80.0, 400.0, false,
                          targetPeak_read, targetPeak_write, "Lower keeps more highlight detail; higher looks punchier."},
    {"pictureDither",     "Deband Dither",         SettingType::Number,  "picture", "PICTURE / COLOR", 1.0, 0.0, 2.0, false,
                          pictureDither_read, pictureDither_write, "Removes banding in smooth gradients; 0 disables.",
                          nullptr, 0, 0.55},
    {"colorTemperature",  "Color Temperature (K)", SettingType::Number,  "picture", "PICTURE / COLOR", 6500, 4000, 10000, false,
                          colorTemp_read, colorTemp_write, "6500 is neutral; lower is warmer, higher is cooler.", nullptr, 0, 0.55},
    {"pictureGamma",      "Gamma",                 SettingType::Number,  "picture", "PICTURE / COLOR", 2.2, 1.8, 2.8, false,
                          gamma_read, gamma_write, "2.2 is neutral.", nullptr, 0, 0.55},
    {"pictureSaturation", "Saturation",            SettingType::Number,  "picture", "PICTURE / COLOR", 1.0, 0.0, 2.0, false,
                          saturation_read, saturation_write, "1.0 is neutral; luma preserving.", nullptr, 0, 0.55},
    {"pictureReset",      "Reset Color Adjustments", SettingType::Action, "picture", "PICTURE / COLOR", 0, 0, 0, false,
                          pictureReset_read, pictureReset_write, "Restores 6500 K, gamma 2.2 and saturation 1.0."},

    // ── APPEARANCE ────────────────────────────────────────────────────────
    {"uiLanguage",        "Interface Language / 界面语言", SettingType::Option, "appearance", "INTERFACE", 0, 0, 0, false,
                          uiLanguage_read, uiLanguage_write, nullptr,
                          kLanguageOptions, sizeof(kLanguageOptions)/sizeof(kLanguageOptions[0]), 0.55},
    {"skinId",            "Skin",                  SettingType::Text,    "appearance", "APPEARANCE / SKINS", 0, 0, 0, false, skinId_read, skinId_write, nullptr},
    {"skinHotReload",     "Hot Reload",            SettingType::Boolean, "appearance", "APPEARANCE / SKINS", 0, 0, 0, false, skinHotReload_read, skinHotReload_write, nullptr},
};

} // namespace

const SettingEntry* settingsSchema(size_t& count) {
    count = sizeof(kSettings) / sizeof(kSettings[0]);
    return kSettings;
}

const SettingEntry* findSetting(const std::string& key) {
    for (const auto& entry : kSettings) {
        if (key == entry.key) return &entry;
    }
    return nullptr;
}

} // namespace FluxPlayer
