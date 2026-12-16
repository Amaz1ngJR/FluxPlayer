#pragma once

#include <string>
#include <atomic>
#include <mutex>
#include <utility>

namespace FluxPlayer {

class Config {
public:
    struct Settings {
        float volume = 1.0f;
        std::string logLevel = "INFO";
        int tcpLogPort = 9999;
        bool logFileEnabled = false;       ///< 是否启用文件日志
        std::string logFilePath;           ///< 日志基础路径（空则使用默认路径，自动添加日期和切片序号）
        int windowWidth = 960;
        int windowHeight = 600;
        bool uiVisible = true;
        bool showMediaInfo = false;
        bool showStats = false;
        bool loopPlayback = false;
        std::string screenshotDir;
        std::string screenshotFormat = "png";  // png 或 jpg
        bool screenshotSound = true;           // 截图音效开关
        bool screenshotToast = true;           // Toast 通知开关
        bool screenshotFlash = true;           // 截图闪光动画开关
        std::string recordDir;
        bool hwaccel = true;  // 硬件加速解码，默认开启

        // ==================== 字幕设置 ====================
        bool subtitleEnabled = true;          ///< 字幕总开关（解码+渲染）
        float subtitleFontScale = 1.4f;       ///< 字幕字体缩放比例（1.0 ~ 2.5）
        std::string subtitleFontPath = "";    ///< 自定义字体路径（留空按平台自动探测 CJK 字体）
        bool aiSubtitlesEnabled = false;     ///< AI captions override embedded captions; applies on open
        std::string aiSubtitleModel;         ///< Empty uses the offline package's model if present
        std::string aiSubtitleLanguage = "zh";
        bool aiSubtitleGpu = true;
        std::string aiSubtitleHints;         ///< Domain terms for ASR, not replacement rules

        // ==================== 网络代理设置 ====================
        std::string httpProxy = "http://127.0.0.1:7890";    ///< HTTP/HTTPS 代理
        std::string socksProxy = "socks5://127.0.0.1:7890"; ///< SOCKS5 代理（备用）
        bool proxyEnabled = true;                            ///< 代理总开关

        // ==================== 播放速度设置 ====================
        double playbackSpeed = 1.0;           ///< 默认播放速度（0.5 / 0.75 / 1.0 / 1.25 / 1.5 / 2.0 / 4.0 / 8.0 / 16.0）
        bool frameInterpolation = true;       ///< 慢放时是否启用帧插值（关闭则使用简单重复帧）

        // ==================== 诊断设置 ====================
        /// 采集录制写包耗时（P5 测量）。默认关闭，开启后退出录制时输出分位数统计。
        bool recordWriteLatencyStats = false;

        // ==================== 皮肤系统 ====================
        /// 当前激活皮肤 id（皮肤包目录名）。无效时回退到内置 cyberpunk-neon。
        std::string skinId = "cyberpunk-neon";
        std::string uiLanguage = "en";
        /// 是否监听激活皮肤目录变更并热加载。
        bool skinHotReload = true;

        // ==================== 画面处理 ====================
        /// 画质档位：off / standard / high / custom。off 表示退回单 pass 直出。
        std::string picturePreset = "standard";
        /// 视频显示比例模式：fit / fill / stretch / pixel。
        std::string aspectMode = "fit";
        /// 缩放滤波：bilinear / bicubic / lanczos3。
        std::string pictureScaler = "lanczos3";
        /// 拖动窗口时是否锁定视频宽高比。
        bool lockAspectOnResize = true;
        /// HDR（PQ / HLG）片源是否做色调映射。
        bool hdrToneMap = true;
        /// HDR 映射后保留的峰值亮度（nits）。
        double targetPeakNits = 200.0;
        /// 色温（K），6500 表示不改变。
        double colorTemperature = 6500.0;
        /// 输出 gamma，2.2 表示不改变。
        double pictureGamma = 2.2;
        /// 饱和度倍率，1.0 表示不改变。
        double pictureSaturation = 1.0;
        /// 去色带抖动强度，单位 LSB；0 关闭。
        double pictureDither = 1.0;
    };

    static Config& getInstance();

    // 多字段决策使用一致快照；高频单字段读取不复制整份配置。
    Settings get() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return settings_;
    }
    template<class T> T read(T Settings::*field) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return settings_.*field;
    }
    template<class T, class U> void set(T Settings::*field, U&& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_.*field = std::forward<U>(value);
    }

    bool load();
    bool save();
    void checkAndReload();

    /// 获取平台标准应用缓存目录（可丢失、可重生的数据）
    /// Windows: %LOCALAPPDATA%\FluxPlayer  macOS: ~/Library/Caches/FluxPlayer  Linux: ~/.cache/FluxPlayer
    static std::string getAppDataDir();

    /// 获取内置资源文件的绝对路径（相对可执行文件目录查找）
    static std::string getResourcePath(const std::string& filename);

private:
    Config();
    ~Config() = default;

    long getFileModTime();

    Settings settings_;
    std::string configPath_;
    std::atomic<long> lastModTime_{0};
    mutable std::mutex mutex_;
};

} // namespace FluxPlayer
