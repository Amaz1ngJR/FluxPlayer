// CommandQueue：批次隔离与所有权。
#include "FluxPlayer/core/CommandQueue.h"
#include "TestHarness.h"

#include <thread>

namespace {

struct FakeCommand : FluxPlayer::PlayerCommand {
    explicit FakeCommand(int tag) : tag(tag) {}
    void execute(FluxPlayer::Player&) override {}
    int tag;
};

}  // namespace

TEST(CommandQueue_PostAndDrainInOrder) {
    FluxPlayer::CommandQueue q;
    auto a = std::make_unique<FakeCommand>(1);
    auto* rawA = a.get();
    q.post(std::move(a));
    q.post(std::make_unique<FakeCommand>(2));
    CHECK(q.size() == 2);

    auto batch = q.drain();
    CHECK(batch.size() == 2);
    CHECK(static_cast<FakeCommand*>(batch[0].get()) == rawA);
    CHECK(q.size() == 0);
}

TEST(CommandQueue_PostNullIsIgnored) {
    FluxPlayer::CommandQueue q;
    q.post(nullptr);
    CHECK(q.size() == 0);
}

TEST(CommandQueue_EmptyDrainIsRepeatable) {
    FluxPlayer::CommandQueue q;
    CHECK(q.drain().empty());
    CHECK(q.drain().empty());
}

TEST(CommandQueue_PostAfterDrainBelongsToNextBatch) {
    FluxPlayer::CommandQueue q;
    q.post(std::make_unique<FakeCommand>(1));
    auto first = q.drain();
    q.post(std::make_unique<FakeCommand>(2));
    auto second = q.drain();
    CHECK(first.size() == 1 && second.size() == 1);
    CHECK(static_cast<FakeCommand*>(first.front().get())->tag == 1);
    CHECK(static_cast<FakeCommand*>(second.front().get())->tag == 2);
}

TEST(CommandQueue_DrainedBatchOutlivesQueue) {
    auto batch = [] {
        FluxPlayer::CommandQueue q;
        q.post(std::make_unique<FakeCommand>(3));
        return q.drain();
    }();
    CHECK(batch.size() == 1);
    CHECK(static_cast<FakeCommand*>(batch.front().get())->tag == 3);
}

TEST(CommandQueue_ConcurrentPostAndDrainKeepsAll) {
    FluxPlayer::CommandQueue q;
    std::thread producer([&] {
        for (int i = 0; i < 500; ++i) q.post(std::make_unique<FakeCommand>(i));
    });
    size_t taken = 0;
    while (taken < 500) {
        auto batch = q.drain();
        taken += batch.size();
    }
    producer.join();
    CHECK(taken >= 500);
}
