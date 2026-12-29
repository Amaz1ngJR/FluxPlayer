/**
 * @file DashMerger.h
 * @brief DASH 分离流合并器
 *
 * 使用 FFmpeg API 在后台线程将视频流和音频流合并，
 * 按时间戳交错投递到有界队列。
 *
 * 线程安全：start/stop 应在同一线程调用。
 */

#pragma once

#include "FluxPlayer/core/PlaybackTraffic.h"
#include <string>
#include <functional>
#include <utility>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <condition_variable>
#include <mutex>

struct AVStream;
struct AVPacket;
struct AVFormatContext;

namespace FluxPlayer {
class DashPacketSource;

class DashMerger {
public:
    std::shared_ptr<const PlaybackTraffic> traffic() const { return traffic_; }
    // 仅在 start 前配置，回调在候选准备期借用已验证并换算时基的视频包。
    void setVideoPreroll(std::function<bool(const AVPacket&)> submit) { submitVideo_ = std::move(submit); }
    DashMerger() = default;
    ~DashMerger();

    DashMerger(const DashMerger&) = delete;
    DashMerger& operator=(const DashMerger&) = delete;

    // 在 start 前调用；同一媒体会话共享压缩块和连接池，不共享 AVIO 游标、回调或解封装状态。
    void prepareSeekCache(const DashMerger* previous);
    // Call only after waitReady(). The preview does not borrow the merger or its HTTP pool.
    std::shared_ptr<const class Mp4CacheData> videoCache() const;
    const std::string& videoProxy() const { return videoProxy_; }
    bool preparePacketSeek(const AVStream* video, const AVStream* audio);
    std::shared_ptr<DashPacketSource> packets() const { return packets_; }
    bool copyTracks(AVFormatContext* target) const;

    /**
     * @brief 启动合并线程
     * @param videoUrl      视频流 URL
     * @param audioUrl      音频流 URL
     * @param headers       HTTP headers（"Key: Value\r\n" 格式）
     * @param startSeconds  从该位置开始下载（>0 时通过 FFmpeg "ss" 选项让上游
     *                      利用 HTTP Range 跳过前面的数据，用于 seek 重启场景）
     * @param useConfiguredProxy 允许直连失败后尝试配置代理；false 时仅显式直连
     * @param httpCookies   域名/路径受限的 Cookie jar，分别用于两路输入及重连
     * @return 成功返回 true
     */
    bool start(const std::string& videoUrl,
               const std::string& audioUrl,
               const std::string& headers,
               double startSeconds = 0.0,
               const std::atomic<uint64_t>* cancelGeneration = nullptr,
               uint64_t expectedGeneration = 0,
               const std::atomic<bool>* externalStop = nullptr,
               bool useConfiguredProxy = true,
               const std::string& httpCookies = "");

    /**
     * @brief 将已准备好的候选 merger 提交为当前播放源。
     *
     * 提交后不再响应后续 seek generation；播放器退出仍由 externalStop 中断。
     */
    void commitPreparedStream() {
        cancelOnGeneration_.store(false, std::memory_order_release);
    }

    /// 请求停止；可由拥有者调用，用 interrupt_callback 打断远程 I/O。
    void requestStop() {
        std::lock_guard<std::mutex> lock(readyMutex_);
        running_.store(false, std::memory_order_release);
        readyChanged_.notify_all();
    }

    /// 停止合并线程，等待线程完全退出。
    void stop();

    bool isRunning() const { return running_.load(); }
    /// 在队列 EOF 前发布；读端 EOF 只有在合并及尾部排空成功时才代表正常完成。
    bool completedSuccessfully() const { return completedSuccessfully_.load(std::memory_order_acquire); }

    /**
     * @brief 等待远程流和首包准备完成。
     * @return true 表示首包已验证；false 表示准备失败或被取消
     */
    bool waitReady() const {
        std::unique_lock<std::mutex> lock(readyMutex_);
        readyChanged_.wait(lock, [this] { return ready_.load() || !running_.load(); });
        return ready_.load(std::memory_order_acquire);
    }

private:
    std::shared_ptr<PlaybackTraffic> traffic_;
    struct Cache;
    std::function<bool(const AVPacket&)> submitVideo_;
    std::shared_ptr<Cache> cache_;
    std::string videoProxy_;
    std::shared_ptr<DashPacketSource> packets_;
    struct Tracks;
    std::shared_ptr<Tracks> tracks_;
    void publishReady() {
        std::lock_guard<std::mutex> lock(readyMutex_);
        ready_.store(true, std::memory_order_release);
        readyChanged_.notify_all();
    }
    mutable std::mutex readyMutex_;
    mutable std::condition_variable readyChanged_;
    /// 合并线程主函数
    void mergeLoop(const std::string& videoUrl,
                   const std::string& audioUrl,
                   const std::string& headers,
                   double startSeconds,
                   const std::atomic<uint64_t>* cancelGeneration,
                   uint64_t expectedGeneration,
                   const std::atomic<bool>* externalStop,
                   bool useConfiguredProxy,
                   const std::string& httpCookies);

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};   ///< 合并线程已完成 FFmpeg 初始化，可以开始写数据
    std::atomic<bool> completedSuccessfully_{false};
    std::atomic<bool> cancelOnGeneration_{true}; ///< 候选准备期响应 seek generation，提交后关闭
};

} // namespace FluxPlayer
