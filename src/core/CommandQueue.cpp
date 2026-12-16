#include "FluxPlayer/core/CommandQueue.h"

namespace FluxPlayer {

void CommandQueue::post(std::unique_ptr<PlayerCommand> cmd) {
    if (!cmd) return;
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(std::move(cmd));
}

std::vector<std::unique_ptr<PlayerCommand>> CommandQueue::drain() {
    std::vector<std::unique_ptr<PlayerCommand>> out;
    std::lock_guard<std::mutex> lock(mutex_);
    // swap 取走全部，锁外执行，避免持锁跑重活
    out.swap(pending_);
    return out;
}

size_t CommandQueue::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

}  // namespace FluxPlayer
