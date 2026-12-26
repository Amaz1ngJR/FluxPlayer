#pragma once

#include <future>
#include <string>

struct AVFrame;

namespace FluxPlayer {

// 每次播放一个实例。只接收已经显示的帧，离开播放循环时等待最后一次写入。
class HistoryThumbnail {
public:
    HistoryThumbnail(const std::string& path, double duration);
    void offer(const AVFrame* frame, double pts);

    // 消费传入的独立帧引用。黑帧和不支持的格式返回空。
    static std::string encode(AVFrame* frame);

private:
    std::string path_;
    double nextPts_ = 3.0;
    int remaining_ = 0;
    std::future<bool> pending_;
};

} // namespace FluxPlayer
