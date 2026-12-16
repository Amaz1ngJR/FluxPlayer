#pragma once

#include <cstdint>
#include <string>

namespace FluxPlayer {

// 前向声明
class Player;

/**
 * 播放器命令基类
 *
 * 控制线程从队列取出命令后调用 execute()，在控制线程上下文执行。
 * 所有改变播放管线状态的操作（seek/pause/resume/stop/录制 start/stop/变速/
 * 画质切换）都封装为命令，由 UI 线程投递、控制线程串行执行，消除「UI 线程
 * 直接改内部状态」的并发脆弱性。
 */
struct PlayerCommand {
    virtual ~PlayerCommand() = default;

    /**
     * 在控制线程上下文执行命令
     * @param player 播放器实例（控制线程持有，命令通过它操作播放管线）
     */
    virtual void execute(Player& player) = 0;
};

// ===== 具体命令类型（后续阶段逐步补充）=====

/**
 * Seek 命令：跳转到指定时间
 * 在控制线程执行 seek：置精确跳转状态 + flush 队列 + 投递 demux 内部 seek 请求
 */
struct SeekCommand : PlayerCommand {
    double targetSec;
    int64_t requestNs;

    SeekCommand(double target, int64_t startNs) : targetSec(target), requestNs(startNs) {}
    void execute(Player& player) override;
};


/**
 * 暂停命令
 */
struct PauseCommand : PlayerCommand {
    void execute(Player& player) override;
};

/**
 * 恢复播放命令
 */
struct ResumeCommand : PlayerCommand {
    void execute(Player& player) override;
};

/**
 * 停止播放命令
 */
struct StopCommand : PlayerCommand {
    void execute(Player& player) override;
};

/**
 * 设置播放速度命令
 */
struct SetSpeedCommand : PlayerCommand {
    double speed;

    explicit SetSpeedCommand(double s) : speed(s) {}
    void execute(Player& player) override;
};

/**
 * 画质切换命令
 * 切换画质：重新提取流、重开 demuxer、重启 worker，保持播放位置
 */
struct SwitchQualityCommand : PlayerCommand {
    std::string formatId;
    double seekTime;
    uint64_t requestId;

    SwitchQualityCommand(const std::string& fid, double st, uint64_t id)
        : formatId(fid), seekTime(st), requestId(id) {}
    void execute(Player& player) override;
};

/**
 * 开始录制命令（视频或音频）
 * 录制器创建/销毁归 demux 线程串行
 */
struct StartRecordingCommand : PlayerCommand {
    bool video;  ///< true=录像，false=录音

    explicit StartRecordingCommand(bool v) : video(v) {}
    void execute(Player& player) override;
};

/**
 * 停止录制命令
 */
struct StopRecordingCommand : PlayerCommand {
    bool video;

    explicit StopRecordingCommand(bool v) : video(v) {}
    void execute(Player& player) override;
};

} // namespace FluxPlayer
