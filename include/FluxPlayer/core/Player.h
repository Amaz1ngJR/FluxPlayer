#pragma once

#include "FluxPlayer/core/WorkerPorts.h"
#include "FluxPlayer/decoder/TrackSelection.h"
#include <string>
#include <utility>
#include <memory>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>

#include "FluxPlayer/utils/MediaSource.h"  // ExtractedStream（DASH 流 seek 重启复用）
#include "FluxPlayer/core/PlayerState.h"        // PlayerState 枚举
#include "FluxPlayer/core/LiveLatencyTracker.h"
#include "FluxPlayer/core/FrameQueue.h"
#include "FluxPlayer/core/SeekCoordinator.h"  // SeekState（seek 目标与分支就绪）

// 前向声明 FFmpeg 类型，避免头文件引入平台 SDK
struct AVFrame;
struct AVFormatContext;

namespace FluxPlayer {

// 前向声明
class Window;
class GLRenderer;
class Demuxer;
class VideoDecoder;
class AudioDecoder;
class AVSync;
class Frame;
class FrameQueue;
class MediaInfo;
class PacketQueue;
class PTSNormalizer;
class AudioOutput;
class Controller;
class Recorder;
class SubtitleDecoder;
class SubtitleManager;
class FrameInterpolator;
class DashMerger;
class CommandQueue;
class RecordingService;
class ClockController;
class QueueManager;
class StateManager;
class DemuxWorker;
class DecodeWorker;
class ToastManager;
class ScreenshotEffect;

/**
 * 播放器统计信息
 */
struct PlayerStats {
    double currentTime;     // 当前播放时间（秒）
    double duration;        // 媒体总时长（秒）
    double fps;             // 当前 FPS
    int droppedFrames;      // 丢帧数
    double bitrate;         // 当前码率（Mbps）
    size_t videoQueueSize;  // 视频队列大小
    size_t audioQueueSize;  // 音频队列大小
    PlayerState state;      // 当前状态

    // “链路就绪”与“当前帧启用”必须分开：前者表示平台互操作初始化成功，
    // 后者才表示正在显示的画面确实来自硬件 surface，没有经过 CPU 像素上传。
    bool videoFramePresented = false;
    bool hardwareDecodeFallback = false;
    bool hardwareInteropReady = false;
    bool hardwareFrameActive = false;
    bool zeroCopyActive = false;
    std::string hardwareBackend = "Software";
    std::string hardwareDevice = "CPU";
    std::string zeroCopyMode = "Disabled";
};

/**
 * Player 类 - 播放器核心控制类
 *
 * 职责：
 * - 管理播放器生命周期
 * - 控制播放状态（播放、暂停、停止、跳转）
 * - 协调解码器、渲染器、音视频同步
 * - 提供播放器事件回调接口
 */
class PlaybackHost;
class Player : private DemuxProgress, private DecodeProgress {
    friend class PlaybackHost;
    // 命令类需访问 *Internal() 方法
    friend struct PlayerCommand;
    friend struct SeekCommand;
    friend struct PauseCommand;
    friend struct ResumeCommand;
    friend struct StopCommand;
    friend struct SetSpeedCommand;
    friend struct SwitchQualityCommand;
    friend struct StartRecordingCommand;
    friend struct StopRecordingCommand;

    PlaybackSession session_;

public:
    Player();
    ~Player();

    // 禁止拷贝和赋值
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /**
     * 打开媒体文件
     * @param filePath 文件路径
     * @return 成功返回 true，失败返回 false
     */
    bool open(const std::string& filePath);

    /**
     * @brief 使用外部已有窗口打开媒体（供 OpeningScreen 共享窗口使用）
     *
     * 与 open(filePath) 行为相同，但 initWindowAndRenderer 跳过窗口创建，
     * 直接使用调用方提供的 externalWindow。Player 不拥有该窗口，cleanup 时不销毁。
     * 调用方必须保证 externalWindow 在 Player::close() 之前有效。
     *
     * @param externalWindow 外部 GLFW 窗口（不可为 nullptr）
     */
    bool open(const std::string& filePath, Window* externalWindow);

    /**
     * @brief 注入由调用方在工作线程预先完成的网页流提取结果
     *
     * OpeningScreen 在主线程展示浏览器，后台解析主清单和准备网络输入。
     * 本接口接收已捕获的会话；调用者在工作结束后由主线程安装播放管线。
     *
     * 调用本接口后下一次 open() 会跳过自身的提取阶段，直接使用注入的 info。
     * 注入的状态仅一次有效，open() 消费后清空。
     *
     * @param pageUrl 原始网页 URL（即将传给 open() 的 filePath）
     * @param info    浏览器捕获 返回的 ExtractedStream
     */
    void setPreExtractedInfo(const std::string& pageUrl, const ExtractedStream& info);

    /** OpeningScreen 主线程 begin，后台只准备输入，join 后主线程 open 安装。 */
    bool beginOpenPreparation();
    bool prepareOpenInput(const std::string& path, std::string& error);
    void cancelOpenPreparation();

    /** @brief 画质切换完成快照；仅在主线程投递/查询，不作为后台共享状态。 */
    struct QualitySwitchStatus {
        uint64_t requestId = 0;
        bool pending = false;
        bool success = false;
        std::string formatId;
        std::string error;
    };

    /**
     * @brief 主线程请求切换网页画质；返回 true 仅表示接单。
     * @param formatId 提取器提供的画质 ID
     * @param seekTime 非负、有限的目标秒数
     * @note 后台准备支持 latest-wins；完成快照只在主线程安装后发布。
     */
    bool switchQuality(const std::string& formatId, double seekTime);

    /** @brief 主线程读取最近请求/完成快照，pending=false 时 success/error 才是结果。 */
    const QualitySwitchStatus& getQualitySwitchStatus() const { return qualitySwitch_; }
    /** @brief 成功安装时、Worker 启动前获取的只读媒体信息；仅主线程访问。 */
    const MediaInfo* getMediaInfo() const { return mediaInfo_.get(); }
    bool canProbeLocalVideo() const { return isLocalFile_ && !isImageMode_ && !audioOnly_ && !isLiveStream_; }

    /**
     * 开始播放
     * @return 成功返回 true，失败返回 false
     */
    bool play();

    /**
     * 暂停播放
     */
    void pause();

    /**
     * 恢复播放
     */
    void resume();

    /**
     * 停止播放
     */
    void stop();

    /**
     * 跳转到指定时间
     * @param seconds 目标时间（秒）
     * @return 成功返回 true，失败返回 false
     */
    bool seek(double seconds) override;

    /**
     * 关闭当前媒体
     */
    void close();

    /**
     * 播放器主循环（阻塞调用）
     * 在调用 open() 和 play() 后调用此方法进入播放循环
     */
    void run();
#ifdef FLUX_SEEK_PROBE
    bool probeWithoutWindow(const std::string& filePath);
#endif

    /**
     * 退出播放循环
     */
    void quit();

    /**
     * 获取 Toast 管理器（供 UI 渲染使用）
     */
    ToastManager* getToastManager() const;

    // ===== 状态查询 =====

    /**
     * 获取当前播放状态
     */
    PlayerState getState() const;

    /// 获取最近一次打开的网页 URL（仅用于画质切换）
    const std::string& getLastPageUrl() const { return lastPageUrl_; }

    /**
     * @brief 获取当前媒体的原始输入来源。
     *
     * 返回用户传给 open() 的 URL，而不是 浏览器捕获 临时地址或 DASH pipe；下载器据此
     * 可在签名过期后重新提取。媒体关闭后返回空字符串。
     */
    const std::string& getCurrentSourceUrl() const { return currentSourceUrl_; }

    /** @brief 当前来源是否为网络协议 URL；本地文件和图片不显示 Download。 */
    bool isCurrentSourceNetwork() const { return currentSourceIsNetwork_; }

    /**
     * @brief 当前精确 seek 的超时预算。
     *
     * HTTP VOD 的 Range 请求和 CDN 首包可能超过本地文件的 2 秒；统一由 Player 根据
     * 原始来源返回预算，避免 DecodeWorker 各自硬编码后提前解除 seek 门控。
     */
    double seekTimeoutSeconds() const override { return currentSourceIsNetwork_ ? 8.0 : 2.0; }

    /// 获取最近一次提取的流信息（含画质列表、上传者等）
    const ExtractedStream& getLastExtractedInfo() const { return lastExtractedInfo_; }
    /// Main/UI thread only. Returns an owned snapshot, never references live playback objects.
    ExtractedStream getDownloadSession() const override;

    /**
     * 是否正在播放
     */
    bool isPlaying() const;

    /**
     * 是否已暂停
     */
    bool isPaused() const;

    /**
     * 获取当前播放时间（秒）
     */
    double getCurrentTime() const;
    bool showSeekIndicator() const;
    bool awaitingSeekFrame(double target) const;

    /**
     * 获取媒体总时长（秒）
     */
    double getDuration() const;

    /// 整片已驻留时返回剩余时长，否则按待解码包估计前向缓存（秒）。
    double getBufferedDuration(double current) const;
    std::shared_ptr<const class Mp4CacheData> cachedInput() const;
    std::shared_ptr<const struct WebPreviewSource> webPreviewSource() const;

    /**
     * 获取播放器统计信息
     */
    PlayerStats getStats() const;
    std::shared_ptr<const struct PlaybackTraffic> playbackTraffic() const;

    /**
     * 获取窗口引用
     * 用于 UI 控制器等需要访问窗口的组件
     */
    Window* getWindow() const;

    /**
     * 获取已打开流的 AVFormatContext（来自内部 Demuxer）
     * 用于在不重复连接的情况下提取媒体信息（如网络流的编解码器）；
     * 未打开任何媒体时返回 nullptr
     */
    AVFormatContext* getFormatContext() const;

    // ===== 设置接口 =====

    /**
     * 设置音量（0.0 - 1.0）
     */
    void setVolume(float volume);

    /**
     * 获取当前音量
     */
    float getVolume() const { return volume_; }

    /**
     * @brief 设置显示亮度倍率。
     * @param brightness 0.25~2.0，1.0 为原始亮度
     *
     * 只更新渲染器 shader uniform，不修改视频帧或解码器，因此不会破坏硬件零拷贝。
     */
    void setBrightness(float brightness);
    float getBrightness() const { return brightness_.load(); }

    /**
     * @brief 从配置快照读取画面处理参数并下发给渲染器
     *
     * 渲染线程直接消费渲染器内的缓存，不逐帧读 Config（那会变成每帧加锁）。
     * 因此配置变化后必须显式调用一次：设置面板改动时由 Controller 触发，
     * 渲染器重建后由内部触发。
     */
    void applyPictureSettings();

    /**
     * 设置静音
     */
    void setMute(bool mute);

    /**
     * 是否静音
     */
    bool isMuted() const { return muted_; }

    /**
     * 设置播放速度
     * @param speed 速率倍数（0.5 / 0.75 / 1.0 / 1.25 / 1.5 / 2.0 / 4.0 / 8.0 / 16.0）
     */
    void setPlaybackSpeed(double speed);

    /**
     * 获取当前播放速度
     */
    double getPlaybackSpeed() const { return playbackRate_.load(); }

    /**
     * 设置循环播放
     */
    void setLoopPlayback(bool loop);

    /**
     * 是否循环播放
     */
    bool isLoopPlayback() const { return loopPlayback_; }

    // ===== 录制控制 =====

    void startVideoRecording();
    void stopVideoRecording();
    void startAudioRecording();
    void stopAudioRecording();
    bool isVideoRecording() const;
    bool isAudioRecording() const;
    double getVideoRecordingTime() const;
    double getAudioRecordingTime() const;
    int64_t getVideoRecordingSize() const;
    int64_t getAudioRecordingSize() const;

    // ===== 事件回调 =====

    /**
     * 设置状态变化回调
     * @param callback 回调函数，参数为新状态
     */
    void setStateChangeCallback(std::function<void(PlayerState)> callback) {
        stateChangeCallback_ = callback;
    }

    /**
     * 设置错误回调
     * @param callback 回调函数，参数为错误信息
     */
    void setErrorCallback(std::function<void(const std::string&)> callback) {
        errorCallback_ = callback;
    }

    /**
     * 设置播放完成回调
     */
    void setPlaybackFinishedCallback(std::function<void()> callback) {
        playbackFinishedCallback_ = callback;
    }

    /**
     * 设置渲染回调
     * 在每帧渲染后调用，用于渲染 UI
     * @param callback 回调函数
     */
    void setRenderCallback(std::function<void()> callback) {
        renderCallback_ = callback;
    }

    /**
     * 设置首帧 ready 回调
     *
     * 解码线程首次成功把视频帧推入队列后触发一次（仅一次）。
     * 用于 OpeningScreen 等异步 UI 判断 BUFFER FIRST FRAME 步骤完成。
     * 纯音频流目前不会触发，调用方需结合 PlayerState=PLAYING 兜底。
     *
     * @param callback 仅主线程命令泵触发；过期 serial 的首帧通知被丢弃。
     */
    void setFirstFrameCallback(std::function<void()> callback) {
        firstFrameCallback_ = callback;
        firstFrameSignaled_.store(false, std::memory_order_release);
    }

    /**
     * 设置 UI 控制器
     * 用于键盘快捷键控制 UI 面板
     * @param controller UI 控制器指针
     */
    void setController(Controller* controller);

    // ===== 字幕 =====

    /**
     * @brief 获取字幕管理器（可能为 nullptr）
     *
     * 当媒体无字幕流 / 配置关闭 / 解码器初始化失败时返回 nullptr。
     * Controller 每帧查询，不持有所有权。
     */
    SubtitleManager* getSubtitleManager() const { return session_.subtitleManager_.get(); }
    std::string getSubtitleText(double delay = 0.0);
    // 仅 UI/控制线程使用快照，不在 demux 运行时读取 AVFormatContext。
    const std::vector<TrackInfo>& tracks() const { return tracks_; }
    TrackSelection selectedTracks() const { return selectedTracks_; }
    int selectedAudioOrdinal() const;
    bool localMedia() const { return isLocalFile_ && !isImageMode_; }
    bool reachedEnd() const { return reachedEnd_; }
    bool canSeekMedia() const { return seekable_ && !isImageMode_ && !isLiveStream_ && !lastExtractedInfo_.isLive; }
    bool seeking() const { return seekState_.pending(); }
    bool requestTrackSwitch(TrackSelection selection);
    bool switchingTracks() const { return trackCandidate_ != nullptr; }
    const std::string& trackError() const { return trackError_; }

    /** @brief 当前媒体是否有可用的内嵌字幕流 */
    bool hasSubtitleStream() const { return session_.subtitleDecoder_ != nullptr; }

private:
    // ===== 命令队列与控制流 =====

    /**
     * 泵取并执行命令队列中的所有待处理命令
     *
     * 由控制线程（主循环 run()）每帧调用，串行执行本帧投递的所有命令。
     */
    void pumpCommands();

    /**
     * 命令 execute() 调用的内部执行方法
     *
     * 公开方法（seek/pause/...）投递命令，控制线程的命令 execute()
     * 调用这些 *Internal() 方法落地，不再反向调用公开入口。
     */
    void seekInternal(double seconds, int64_t requestNs = 0, bool retry = false);
    void pauseInternal();
    void resumeInternal();
    void stopInternal();
    void setPlaybackSpeedInternal(double speed);
    void switchQualityInternal(const std::string& formatId, double seekTime, uint64_t requestId);
    bool installQualityStream(const ExtractedStream& info, double seekTime, bool wasPlaying,
                              std::unique_ptr<DashMerger> merger, std::unique_ptr<Demuxer> demuxer);
    std::atomic<int> failedDashSeekSerial_{-1}; ///< demux 发布，主线程按当前 serial 消费错误。
    QualitySwitchStatus qualitySwitch_; ///< 主线程独占；ID 在 close/open 后也不归零。
    struct QualityCandidate; ///< 仅准备输入，不触碰 Player 活跃资源、GL 或设备。
    std::unique_ptr<QualityCandidate> qualityCandidate_;
    std::unique_ptr<DashMerger> preparedOpenMerger_;
    std::unique_ptr<Demuxer> preparedOpenInput_;
    std::string preparedOpenPath_; ///< 仅准备线程写，join 后主线程消费。
    std::atomic<uint64_t> qualityPrepareGeneration_{0}; ///< 寿命覆盖所有候选 merger。
    void pollQualityCandidate();
    struct TrackCandidate;
    std::unique_ptr<TrackCandidate> trackCandidate_;
    bool reachedEnd_ = false;
    bool seekable_ = false;
    int videoCodecId_ = 0;
    std::vector<TrackInfo> tracks_;
    TrackSelection selectedTracks_;
    std::string trackError_;
    void pollTrackCandidate();
    std::unique_ptr<AudioOutput> prepareAudioOutput(AudioDecoder& decoder);
    void cancelQualityCandidate(bool wait);
    bool pausedForQualityInstall_ = false; ///< 安装事务持有期间，Pause/Resume 只更新意图，不直接操作设备。
    bool qualityInstallWantsPlaying_ = false; ///< 控制线程拥有的最新安装恢复意图。
    void resetQualityPlayback(const ExtractedStream& info, double seekTime); ///< Worker 启动前重置会话状态。
    void snapshotMediaInfo(AVFormatContext* fmt);
    std::unique_ptr<MediaInfo> mediaInfo_; ///< 避免 UI 与 demux 并发解析输入上下文。
    void startVideoRecordingInternal();
    void stopVideoRecordingInternal();
    void startAudioRecordingInternal();
    void stopAudioRecordingInternal();

    /**
     * demux 线程函数
     * 只负责从 demuxer 读包，按流分发到 videoPktQueue_ / audioPktQueue_，
     * 字幕包同步解码，处理 seek / DASH 重启 / 直播重连 / 录制 writePacket。
     * 不触碰任何解码器（解码器由各自 decode 线程独占）。
     */

    /**
     * 启动 packet/frame 队列并创建 demux + video/audio decode 线程
     * 由 play / handleLoopRestart / switchQuality 复用，统一线程生命周期管理。
     */
    void startWorkerThreads(bool restartDash = false);

    /**
     * 终止队列并 join 所有 worker 线程（demux + video/audio decode）
     * 由 stop / cleanup / handleLoopRestart / switchQuality 复用。
     * @param abortQueues true 时先 abort 队列唤醒阻塞/停泊线程（stop/cleanup/EOF 场景）
     *
     * 注意（v0.5.1）：改造后 decode 线程 EOF 不再自然退出而是停泊在 PacketQueue::get()，
     * 仅 shouldQuit_ 无法唤醒它们。凡是需要 join 可能处于 EOF 停泊态的 worker 的调用点，
     * 必须传 abortQueues=true，否则 join 死锁。
     */
    void joinWorkerThreads(bool abortQueues);

    /**
     * run() 最终退出（自然 EOF、ESC 或窗口关闭）时停止音频并收尾 worker 线程。
     *
     * 关闭顺序必须是：
     * 1. 停止音频设备及其回调线程，避免它继续读取 audioFrameQueue_；
     * 2. abort 所有队列，唤醒停泊/阻塞中的 demux 与 decode 线程；
     * 3. join worker 并清空队列。
     *
     * 这样 run() 返回时不再有后台线程访问 Player，后续 close() 只做幂等清理。
     */
    void shutdownWorkersAfterRun();

    bool selectVideoFrame(Frame&, int64_t, bool, double&, double&);
    bool tick();
    void finishTick();

    /**
     * run() 辅助函数：每秒打印一次播放状态
     * 包括 FPS、时钟、丢帧数、队列深度、码率等
     * @param currentTime 当前计时器时间
     * @param lastPrint 上次打印时间（会被更新）
     * @param lastBytesRead 上次统计码率时的累计字节数（会被更新）
     */
    void updatePlaybackStats(double currentTime, double& lastPrint, size_t& lastBytesRead);

    /**
     * run() 辅助函数：处理循环播放重启
     * 等待解码线程结束、清空队列、seek 到开头、重启解码线程
     * @return true 表示已重启应继续外层循环，false 表示应退出
     */
    bool handleLoopRestart();

    /**
     * 更新播放状态
     */
    void setState(PlayerState newState);

    /**
     * 触发错误
     */
    void triggerError(const std::string& errorMsg);
    /** 主线程消费录制错误；不执行命令，关闭封口后也可调用。 */
    void notifyRecordingErrors();

    /**
     * 清理资源
     */
    void cleanup();

    bool initAudioOutput(std::unique_ptr<AudioOutput> prepared = nullptr);
    bool disableAudioPlayback(); ///< 仅在设备及所有 Worker 停止时拆除音频播放分支。
    bool activateAudioOutput(); ///< 主线程启动/恢复设备，失败时停止并回收活跃使用者。
    bool handleAudioOutputFailure(); ///< 停止旧使用者后仅保留视频；纯音频报错。

    /**
     * 初始化解码器
     */
    bool initDecoders();

    /**
     * 音频输出回调函数
     * 从音频队列中获取数据并填充到缓冲区
     */
    size_t audioOutputCallback(uint8_t* buffer, size_t bufferSize);

private:
    // ===== 命令队列 =====
    std::unique_ptr<CommandQueue> commandQueue_;  ///< 控制命令队列（UI 线程投递，控制线程执行）
    /// 本批剩余命令数：执行期间告诉 *Internal 实现“后面还有同类命令”。
    /// 不能用队列预览代替——命令在 drain 时已离开队列，执行集合内看不到它。
    int commandsRemainingInBatch_ = 0;

    // 播放器状态（收口到 StateManager）
    std::unique_ptr<StateManager> stateManager_;
    std::atomic<bool> shouldQuit_;
    std::atomic<int> inputReadFailure_{0}; ///< Worker 发布 FFmpeg 错误码，主线程通知错误而非正常完成。
    std::atomic<bool> userStopped_{false}; ///< 用户主动 Stop，循环播放不重启
    std::atomic<bool> decodingFinished_;  ///< demux 线程已读完所有数据（解码线程可能仍在 drain，队列可能仍有剩余帧）
    std::atomic<double> lastRenderedPTS_;  // 最后实际渲染的帧的 PTS
    std::atomic<int64_t> seekFirstFrameStartNs_{0}; // 非零：本次 Seek 尚未提交第一张新画面
    int64_t firstVideoFrameStartNs_ = 0; // 从 open 到首次视频画面交换缓冲区

    // 媒体信息
    std::string filePath_;
    std::string currentSourceUrl_;          ///< 当前用户输入的原始来源，不保存提取后的临时 URL
    bool currentSourceIsNetwork_ = false;   ///< 与 currentSourceUrl_ 同步，由 open/cleanup 维护
    std::string liveReopenPath_;     ///< 实时流重连用：实际打开 demuxer 的 URL（可能来自 浏览器捕获 提取）
    CctvProtectionMode liveReopenCctvProtection_ = CctvProtectionMode::None;
    std::string liveReopenCookies_;  ///< 域名/路径受限的浏览器 Cookie jar
    std::string liveReopenHeaders_;  ///< 实时流重连用：HTTP 头
    double liveReopenDuration_{0.0}; ///< 实时流重连用：已知时长，0 表示无
    double duration_;
    int videoWidth_;
    int videoHeight_;
    double videoFrameInterval_;  // 视频帧间隔（秒），由帧率计算得出

    // 实时流处理
    bool isLiveStream_;                            // 是否为实时流
    bool rebaseLiveVideo_ = false; // main thread, video-only live resume
    // 实时流 PTS 归一化的组合状态（首帧记录 + 统一基准 + 回绕 + reset）集中到
    // PTSNormalizer，由 video/audio 两个 decode 线程共用并以内部 mutex 保护，
    // 避免拆线程后多个 atomic 拼接状态出现竞态。
    // 以下两个仅由各自的单一线程访问，保留为原子量即可：
    std::atomic<double> lastEnqueuedVideoPTS_{0.0}; // 最后一个入队视频帧的 PTS，强制队列内单调递增防止进度条跳变（仅 video decode 线程写）
    std::atomic<bool> sawFirstKeyframe_{false};     // 实时流：是否已收到第一个关键帧（IDR），起播阶段丢弃 IDR 之前的视频包以追到最新画面（仅 demux 线程读写）

    // 播放速率控制
    std::atomic<double> playbackRate_{1.0};     // 当前播放速率（0.5 ~ 16.0，受硬件性能上限限制）
    void* speedSwrContext_{nullptr};            // 音频变速重采样器（SwrContext*，pImpl 隔离）
    uint64_t frameDropCounter_{0};              // 丢帧计数器（用于均匀分布丢帧）
    uint64_t frameRenderCounter_{0};            // 渲染帧计数器（高倍数抽帧用）
    bool isLocalFile_{true};                    // 是否为本地文件（用于高倍数抽帧判断）

    // 帧插值器（慢放时生成中间帧）
    std::unique_ptr<FrameInterpolator> frameInterpolator_;
    Frame* prevVideoFrame_{nullptr};            // 上一帧（慢放插值用，不拥有，指向 keep-last 帧）

    // 变速丢帧策略常量
    static constexpr double kPFrameDropMinRate = 2.0;  // P 帧丢弃的最低速率阈值
    static constexpr int kPFrameDropInterval = 4;      // P 帧丢弃间隔（每 4 帧丢 1 帧）

    /**
     * 快放时判断是否应丢弃该帧
     * @param avFrame FFmpeg 帧（用于读取帧类型）
     * @param rate 当前播放速率
     */
    bool shouldDropFrameForSpeed(const AVFrame* avFrame, double rate);

    // 音量与显示亮度控制（原子值可由 UI 线程安全读取）
    std::atomic<float> volume_;
    std::atomic<bool> muted_;
    std::atomic<float> brightness_{1.0f};

    // 循环播放控制
    std::atomic<bool> loopPlayback_;

    // 音频播放位置跟踪
    std::atomic<double> currentAudioFramePTS_;   // 当前正在播放的音频帧PTS
    std::atomic<int> samplesPlayedInFrame_;      // 当前帧内已播放的样本数
    int audioSampleRate_;                         // 音频采样率
    int audioChannels_;                           // 音频声道数

    // 音频帧残留偏移（处理部分消费的帧）
    // 帧本身保留在 audioQueue_ 中（不 next()），下次 peek() 返回同一帧。
    // 平台音频线程读写；audio decode 线程 seek flush 时也会清零，故用原子量，
    // 且回调内对其做边界保护，避免 flush 后旧偏移越界访问新帧。
    std::vector<double> audioCoverageStarts_, audioCoverageEnds_; ///< 启动前分配，回调只写。
    size_t audioCoverageCount_ = 0; ///< audioCallbackMutex_ 保护，当前填充块的有效帧数。
    size_t audioSubmittedFrames_ = 0; ///< 同锁保护，含 ALSA 分段提交，EOF 等待未提交尾部。
    std::atomic<size_t> pendingAudioOffset_;     // 当前队头帧已消费的字节偏移
    FrameQueue::ReadToken pendingAudioToken_;   ///< 仅音频回调读写，偏移随元素身份失效。

    // 音频追赶目标。变速切换时，视频队列可能已经显示到较新的 PTS，
    // 但音频 frame/packet 队列里还压着旧速率下缓存的较早音频帧。
    // 如果继续按这些旧音频帧更新 AClock，主时钟会倒退，视频调度就会等待
    // AClock 重新追上 VClock，表现为画面停在最后一帧。
    //
    // 值 >= 0 表示正在追赶：音频解码线程和音频回调都会丢弃/跳过该 PTS
    // 之前的音频数据；值 < 0 表示没有追赶任务。
    std::atomic<double> audioCatchupTargetPTS_{-1.0};

    // 音频缓冲延迟管理
    double audioBufferDelay_;                     // 动态计算的音频缓冲延迟（秒）
    std::atomic<size_t> audioQueueDepth_;        // 当前音频队列深度
    std::atomic<int> audioUnderrunCount_;        // 音频欠载计数（队列为空）

    // 核心组件（使用智能指针管理）
    std::unique_ptr<PlaybackHost> host_;

    mutable std::mutex mediaSessionMutex_;
    ExtractedStream activeMediaSession_; // Published snapshots, shared with the downloader.
    void publishMediaSession(const ExtractedStream& session) override {
        std::lock_guard<std::mutex> lock(mediaSessionMutex_);
        activeMediaSession_ = session;
    }
    ExtractedStream lastExtractedInfo_;       ///< DASH 流提取结果，seek 时重启 merger 复用

    // 网页视频提取相关
    std::string lastPageUrl_;   ///< 最近一次打开的网页 URL（用于下载功能）

    // 预先提取的流信息（由 OpeningScreen 在工作线程跑完 浏览器捕获 后注入；
    // 下一次 open() 消费后清空）
    bool             hasPreExtracted_ = false;
    ExtractedStream  preExtractedInfo_;
    std::string      preExtractedPageUrl_;

    bool audioOnly_{false};     ///< 纯音频模式（无视频流时为 true）
    bool hasVideoStream_{false}; ///< 启用的视频播放分支（EOF/Seek/直播等待用）
    bool hasAudioStream_{false}; ///< 启用的音频播放分支；源音轨另查 Demuxer，不能据此禁用录制。
    // 上述拓扑在 Worker 启动前确定，运行期间只读；必须 join 后才能修改。
    bool isImageMode_{false};    ///< 静态图片模式（无 worker 线程，单帧永驻）

    /// 纯音频模式：提取封面图并上传到渲染器
    void loadCoverImage();

    /**
     * 打开静态图片文件（JPG/PNG/YUV/NV12）
     * - 使用 FFmpeg 解码 JPEG/PNG；YUV/NV12 直接读取原始字节（需同名 .txt 元数据）
     * - 解码帧推入 videoFrameQueue，主循环在 PLAYING 状态渲染首帧后靠 keep-last 持续复用
     * - 不启动 DemuxWorker / DecodeWorker，不需要 PacketQueue
     */
    bool openImageFile(const std::string& path);

    /**
     * 检测文件是否为播放器支持的静态图片格式
     * @return 扩展名为 jpg/jpeg/png/yuv/nv12/i420 时返回 true
     */
    static bool isImageFile(const std::string& path);

    // 各线程结束/停泊标志（EOF 判定）：
    // - demuxFinished_：demux 线程读到 EOF 并已向各 packet 队列投递 null 包（seek 恢复时清零）
    // - videoDrainedEof_ / audioDrainedEof_：对应 decode 线程已 drain 完残留帧并停泊
    //   （v0.5.1：EOF 后 decode 线程不再退出，而是设此标志后回到 get() 停泊，等 seek 唤醒；
    //    serial 变化恢复消费时清零。线程真正退出只发生在 abort/shouldQuit_）
    // 不存在的流，其标志在 startWorkerThreads 中初始化为 true，避免 EOF 判定永远等待
    std::atomic<bool> demuxFinished_{false};
    std::atomic<bool> videoDrainedEof_{false};
    std::atomic<bool> audioDrainedEof_{false};

    // 队列管理器（统一管理 packet×2 + frame×2 的生命周期）
    // QueueManager 独占队列；访问器只借用，生命周期变更走显式方法。

    // 网络流预缓冲状态
    std::atomic<bool> prebuffering_{false};  // 是否正在预缓冲（等待队列填充到安全水位）
    // 所有 DashMerger（含首次打开）都观察该代号。每次 seek 递增即可从 interrupt_callback
    // 打断旧目标的 HTTP open/read，无需跨线程解引用 session_.dashMerger_ 智能指针。
    std::atomic<uint64_t> dashSeekGeneration_{0};
    // 任意可 seek 媒体跳转期间的音频门控。先暂停设备并清空旧 frame，目标后的首个
    // 音频帧入队后再恢复；该标志也让 UI 在此期间绕过旧 AClock，显示 seek 目标/视频位置。
    std::atomic<bool> audioPausedForSeek_{false};

    // 先在回调锁下发布门控，再执行平台暂停/清空。解码线程即使同时看到目标帧，也会
    // 因 audioDeviceFlushReady_=false 不能恢复设备；避免日志中的 Resume 先于 Paused+Flushed。
    mutable std::mutex audioCallbackMutex_;
    std::atomic<bool> audioDeviceFlushReady_{true};
    // seek 后第一批音频允许 AClock 向后重定位；目标音频真正入队时置 true，设备回调
    // 首次消费新帧后 exchange(false)，仅跳过一次普通播放使用的“禁止时钟倒退”保护。
    std::atomic<bool> allowAudioClockRebase_{false};

    /**
     * @brief 解除 seek 音频门控，并按 PlayerState 决定是否恢复设备。
     * @return true 表示本次调用确实解除门控
     */
    std::atomic<bool> audioResumePending_{false}; ///< Worker 发布恢复意图，由主线程调用平台设备。
    /// 平台 Reset 期间仅门控设备，Worker 不应按上一次的目标裁剪连续 PCM。
    bool isAudioGatedForSeek() const override {
        return audioPausedForSeek_.load(std::memory_order_acquire) &&
               audioDeviceFlushReady_.load(std::memory_order_acquire);
    }

    // ===== Worker 进度上报 =====
    void resetDrainAfterSeek() override {
        reportStreamDrained(true, !hasVideoStream_);
        reportStreamDrained(false, !hasAudioStream_);
    }
    // 解码/demux 线程通过这些方法报告“某条流已 drain / 又开始消费”，
    // 不再直接写 EOF 停泊标志，避免与 Player 内部语义耦合。
    /// 记录某条流当前的 drain（EOF 停泊）状态。
    void reportStreamDrained(bool video, bool drained) override {
        std::atomic<bool>& flag = video ? videoDrainedEof_ : audioDrainedEof_;
        flag.store(drained, std::memory_order_release);
    }
    /// 开始消费新代际数据：退出 EOF 停泊态并清空作废的入队位置。
    void reportStreamResumed(bool video) override {
        reportStreamDrained(video, false);
        if (video) lastEnqueuedVideoPTS_.store(0.0);
    }
    bool releaseAudioSeekGate();
    bool releaseAudioSeekGateLocked() override; // 调用方已持 audioCallbackMutex_
    bool isAudioPlaybackDrainedLocked() const; // 同锁检查解码、软件 PCM 和设备覆盖
    void checkSeekProgress(); // 控制线程区分实际对齐、音轨耗尽与定位超时
    /// P5 诊断：按配置输出录制写包耗时分位数（写入线程退出后调用）。
    void logRecordingWriteLatencyIfEnabled();

    // seek A/V 对齐状态独立于 decodingToTarget。视频可能先结束精确丢帧，音频设备也可能
    // 已恢复但 AClock 尚未被首个回调提交；UI 仅在两路均 ready 后重新采用 AClock。
    // 字段读写统一走 SeekState（内部加锁），Worker 通过它报告进度，不再直接改私有成员。
    SeekState seekState_;

    /**
     * @brief 发布 seek 后视频已对齐到目标位置。
     * @param pts 实际可播放视频 PTS
     */
    bool markSeekVideoAligned(uint64_t requestId, double pts) override;

    /**
     * @brief 发布 seek 后音频帧已实际入队并完成 AClock 基准校准。
     * @param pts 实际入队音频 PTS
     */
    uint64_t audioSeekId_ = 0; ///< 与设备覆盖一起在 audioCallbackMutex_ 下换代。
    void markSeekAudioAligned(double pts);

    /** @brief seek 失败或取消时结束 UI 对齐保持，回到正常主时钟。 */
    void cancelSeekAlignment() override;

    // 源时间域中的音视频最新进度，在启动工作线程前重置。
    // 不可与归一化后的 AClock/VClock 比较，两者时间原点不同。
    LiveLatencyTracker liveVideoLatency_;
    LiveLatencyTracker liveAudioLatency_;

    // 统计信息
    std::atomic<int> droppedFrames_;
    std::atomic<double> currentFPS_;
    std::atomic<size_t> totalBytesRead_;     // 累计读取的字节数
    std::atomic<double> bitrateUpdateTime_;  // 上次更新码率的时间
    std::atomic<double> currentBitrate_;     // 当前码率（Mbps）

    // 回调函数
    std::function<void(PlayerState)> stateChangeCallback_;
    std::function<void(const std::string&)> errorCallback_;
    std::function<void()> playbackFinishedCallback_;
    std::function<void()> renderCallback_;
    std::function<void()> firstFrameCallback_;        ///< 首帧推入队列后触发一次
    std::atomic<int> firstFrameSerial_{-1}; ///< 解码发布、主线程验证当前输入 serial 后回调。
    std::atomic<bool>     firstFrameSignaled_{false}; ///< 防止 firstFrameCallback_ 重复触发
};

} // namespace FluxPlayer
