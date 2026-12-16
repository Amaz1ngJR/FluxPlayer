#pragma once

/**
 * 视频帧调度决策（P3）。
 *
 * 只回答“这一帧现在该等、该显示还是该丢”，不取帧、不睡眠、不持有窗口或 GL 资源。
 * Player::selectVideoFrame 校验凭证并消费队列，PlaybackHost 等待和绘制。
 */
enum class FrameDecision {
    Present,      ///< 已到显示时间：提交这一帧
    Wait,         ///< 尚未到显示时间：保持当前画面，等待主时钟
    DropCatchup,  ///< 直播落后过多：跳过中间画面，追到较新的帧
    DropSpeed,    ///< 倍速播放丢弃该帧（保留最后一张仍会被提交）

};

namespace VideoScheduler {

/// 一次调度的输入快照（全部为调用时刻的只读值）。
struct Input {
    double framePTS = 0.0;      ///< 候选帧 PTS
    double masterClock = 0.0;   ///< 当前主时钟
    double playbackRate = 1.0;  ///< 播放速率
    bool presentingSeek = false;///< 正在呈现定位目标帧：不受同步规则约束
    bool isLive = false;        ///< 直播
    bool hasAudio = false;      ///< 存在音频输出（决定直播是否可改写时钟）
    bool speedDrop = false;     ///< 倍速丢帧判定（由解码器 P 帧策略给出）
    int droppedThisTick = 0;    ///< 本轮已丢弃数量（限制单轮工作量）
    int maxCatchupDrops = 1;    ///< 直播追赶单轮上限
    int maxSpeedDrops = 1;      ///< 倍速丢帧单轮上限
    double presentThreshold = 0.005; ///< 提前多少秒算“已到时”
    double catchupLag = 0.25;   ///< 直播落后的追赶阈值
    double rebaseLag = 10.0;    ///< 纯视频直播落后多少秒建议重定位时钟
};

/// 决策结果。
struct Result {
    FrameDecision decision = FrameDecision::Wait;
    /// 直播纯视频落后过多时，建议把时钟重定位到该 PTS（<=0 表示不改）。
    double rebaseClockTo = -1.0;
    /// 建议的等待时长（秒，0 表示不等待）；执行侧自行换算为 sleep。
    double waitSeconds = 0.0;
};

/// 纯决策函数：无副作用，同样输入必定得到同样输出。
Result decide(const Input& in);

}  // namespace VideoScheduler
