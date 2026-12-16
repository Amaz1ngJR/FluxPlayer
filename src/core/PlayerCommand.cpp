#include "FluxPlayer/core/PlayerCommand.h"
#include "FluxPlayer/core/Player.h"
#include "FluxPlayer/core/CommandQueue.h"

namespace FluxPlayer {

// 具体命令 execute()
//
// 命令 execute() 委托给 Player 的内部执行方法（*Internal）。
// UI 侧仍走 Player 公开方法（seek/pause/...）；公开方法在后续阶段会改为「投递命令」，
// 命令 execute() 调用内部方法真正落地，从而消除「公开方法 → 投递 → execute → 公开方法」
// 的递归（公开方法投递命令、命令 execute 调用 *Internal 真正落地）。

void SeekCommand::execute(Player& player) {
    player.seekInternal(targetSec, requestNs);
}

void PauseCommand::execute(Player& player) {
    player.pauseInternal();
}

void ResumeCommand::execute(Player& player) {
    player.resumeInternal();
}

void StopCommand::execute(Player& player) {
    player.stopInternal();
}

void SetSpeedCommand::execute(Player& player) {
    player.setPlaybackSpeedInternal(speed);
}

void SwitchQualityCommand::execute(Player& player) {
    player.switchQualityInternal(formatId, seekTime, requestId);
}

void StartRecordingCommand::execute(Player& player) {
    if (video) {
        player.startVideoRecordingInternal();
    } else {
        player.startAudioRecordingInternal();
    }
}

void StopRecordingCommand::execute(Player& player) {
    if (video) {
        player.stopVideoRecordingInternal();
    } else {
        player.stopAudioRecordingInternal();
    }
}

} // namespace FluxPlayer
