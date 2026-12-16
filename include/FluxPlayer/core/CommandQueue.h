#pragma once

#include "FluxPlayer/core/PlayerCommand.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace FluxPlayer {

/**
 * UI → 控制线程的命令队列。
 *
 * 只负责批量转移命令所有权，不依赖 Player 的具体实现，因此可单独编译与测试；
 * 各命令的 execute() 落在 PlayerCommand.cpp。
 */
class CommandQueue {
public:
    CommandQueue() = default;

    // 禁止拷贝
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    /** 投递命令（任意线程，非阻塞）。空指针被忽略。 */
    void post(std::unique_ptr<PlayerCommand> cmd);

    /** 取走全部待执行命令（仅控制线程调用），顺序与投递一致。 */
    std::vector<std::unique_ptr<PlayerCommand>> drain();

    /** 查询当前待执行命令数（调试用，结果可能立即过时）。 */
    size_t size() const;

private:
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<PlayerCommand>> pending_;
};

}  // namespace FluxPlayer
