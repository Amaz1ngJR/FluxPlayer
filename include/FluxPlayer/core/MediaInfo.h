#pragma once

#include <string>
#include <map>
#include <vector>
#include <atomic>

extern "C" {
#include <libavformat/avformat.h>
}

namespace FluxPlayer {

/**
 * 流信息结构
 */
struct StreamInfo {
    int index;                  // 流索引
    std::string codecName;      // 编解码器名称（如 "aac", "h264"）
    std::string codecLongName;  // 编解码器详细名称
    std::string profile;        // 编解码器 profile（如 "LC", "HE-AAC", "Main"）
    std::string level;          // 编解码器 level（如 "4.0", "5.1"）
    int64_t bitrate;           // 比特率
    double duration;           // 时长（秒）
    std::string language;      // 语言（如 "eng", "chi"）
    std::string title;         // 流标题（来自元数据）

    // 视频流特有信息
    int width;                 // 宽度
    int height;                // 高度
    double fps;                // 帧率
    int gopSize;               // GOP 大小（关键帧间隔，单位：帧数）
    std::string pixelFormat;   // 像素格式（如 "yuv420p", "nv12"）
    int pixelDepth;           // 每个颜色分量的位数
    std::string displayAspect; // 含非方形像素的显示宽高比
    std::string colorPrimaries; // 色彩原色（如 bt709、bt2020）
    std::string colorTransfer; // 传递特性（如 smpte2084、arib-std-b67）
    std::string colorSpace;    // 色彩空间（如 "bt709", "bt601"）
    std::string colorRange;    // 色彩范围（"tv", "pc"）
    int64_t numFrames;        // 总帧数
    bool framesEstimated;     // 非容器声明，由时长与帧率估算

    // 音频流特有信息
    int sampleRate;            // 采样率（Hz）
    int channels;              // 声道数
    std::string channelLayout; // 声道布局（如 "stereo", "5.1"）
    std::string sampleFormat;  // 采样格式（如 "s16", "fltp"）
    int bitsPerSample;        // 位深度
};


/**
 * MediaInfo 类 - 媒体信息管理
 *
 * 职责：
 * - 解析媒体文件元数据
 * - 提供流信息查询接口
 * - 提供格式化的媒体信息字符串
 */
class MediaInfo {
public:
    MediaInfo();
    ~MediaInfo();

    /**
     * 从 AVFormatContext 提取信息
     * @param formatCtx FFmpeg 格式上下文
     * @return 成功返回 true
     */
    bool extractFromContext(AVFormatContext* formatCtx);

    /// 仅供本地视频详情后台补算；使用独立输入，取消或无法估计时返回 0。
    static int probeLocalGop(const std::string& filePath, std::atomic_bool& cancelled);

    // ===== 基本信息 =====

    /**
     * 获取文件路径
     */
    std::string getFilePath() const { return filePath_; }

    /**
     * 获取格式名称
     */
    std::string getFormatName() const { return formatName_; }

    /**
     * 获取格式详细名称
     */
    std::string getFormatLongName() const { return formatLongName_; }

    /**
     * 获取总时长（秒）
     */
    double getDuration() const { return duration_; }

    /**
     * 获取总比特率
     */
    int64_t getBitrate() const { return bitrate_; }

    /**
     * 获取文件大小（字节）
     */
    int64_t getFileSize() const { return fileSize_; }

    // ===== 流信息 =====

    /**
     * 获取视频流数量
     */
    int getVideoStreamCount() const { return videoStreamCount_; }

    /**
     * 获取音频流数量
     */
    int getAudioStreamCount() const { return audioStreamCount_; }

    /**
     * 获取字幕流数量
     */
    int getSubtitleStreamCount() const { return subtitleStreamCount_; }

    /**
     * 获取视频流信息
     * @param index 流索引（默认 0 为第一个视频流）
     */
    StreamInfo getVideoStreamInfo(int index = 0) const;

    /// 仅用于缩略图复用，不改变正式 Seek 的时间。无可靠索引时返回原时间。
    double previewTime(double seconds) const;

    /**
     * 获取音频流信息
     * @param index 流索引（默认 0 为第一个音频流）
     */
    StreamInfo getAudioStreamInfo(int index = 0) const;

    // ===== 元数据 =====

    /**
     * 获取所有元数据
     * @return 键值对 map
     */
    std::map<std::string, std::string> getMetadata() const { return metadata_; }

    /**
     * 获取指定的元数据
     * @param key 元数据键（如 "title", "artist", "album" 等）
     * @return 元数据值，不存在则返回空字符串
     */
    std::string getMetadata(const std::string& key) const;

    // ===== 格式化输出 =====

    /**
     * 生成格式化的媒体信息字符串
     * @return 包含所有媒体信息的可读字符串
     */
    std::string toString() const;

    /**
     * 生成简短的媒体信息字符串
     * @return 包含基本信息的简短字符串
     */
    std::string toShortString() const;

private:
    /**
     * 解析流信息
     */
    StreamInfo parseStreamInfo(AVStream* stream) const;

    /**
     * 格式化时长为可读字符串
     */
    std::string formatDuration(double seconds) const;

    /**
     * 格式化文件大小为可读字符串
     */
    std::string formatFileSize(int64_t bytes) const;

    /**
     * 格式化比特率为可读字符串
     */
    std::string formatBitrate(int64_t bitrate) const;

private:
    // 基本信息
    std::string filePath_;
    std::string formatName_;
    std::string formatLongName_;
    double duration_;          // 秒
    int64_t bitrate_;         // bps
    int64_t fileSize_;        // 字节

    // 流计数
    int videoStreamCount_;
    int audioStreamCount_;
    int subtitleStreamCount_;

    // 流信息
    std::map<int, StreamInfo> videoStreams_;
    std::vector<double> previewKeys_;
    std::map<int, StreamInfo> audioStreams_;

    // 元数据
    std::map<std::string, std::string> metadata_;
};

} // namespace FluxPlayer
