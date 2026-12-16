#include "FluxPlayer/core/RecordingPolicy.h"
#include "TestHarness.h"

using namespace FluxPlayer;

TEST(RecordingBudget_RejectsWithoutChangingCounters) {
    RecordingBudget budget;
    CHECK(budget.reserve(10, 16000000, true));
    CHECK(!budget.reserve(1, 1, true));
    CHECK(budget.reserve(5, 1000, false));
    budget.release(10, 16000000, true);
    CHECK(!budget.reserve(RecordingBudget::maxBytes, 0, true));
    CHECK(budget.reserve(RecordingBudget::maxBytes - 5, 0, true));
    CHECK(!budget.reserve(1, 0, false));
}

TEST(RecordingBudget_MissingTimestampsStillBounded) {
    RecordingBudget budget;
    for (unsigned i = 0; i < RecordingBudget::maxPackets; ++i)
        CHECK(budget.reserve(0, 0, false));
    CHECK(!budget.reserve(0, 0, false));
    budget.release(0, 0, false);
    CHECK(budget.reserve(1, 0, true));
}

TEST(RecordingBudget_HighWaterLeavesPlaybackHeadroom) {
    RecordingBudget budget;
    CHECK(!budget.highWater());
    CHECK(budget.reserve(1, 8000000, false));
    CHECK(budget.highWater());
    budget.release(1, 8000000, false);
    CHECK(!budget.highWater());
    CHECK(budget.reserve(RecordingBudget::maxBytes / 2, 0, true));
    CHECK(budget.highWater());
}

TEST(RecordingPause_PreserveSeekAndLiveWithoutRecording) {
    CHECK(recordingPause(false, true, true, false) == PauseRoute::Play);
    CHECK(recordingPause(true, false, true, false) == PauseRoute::Park);
    CHECK(recordingPause(true, false, true, true) == PauseRoute::Play);
    CHECK(recordingPause(true, true, true, false) == PauseRoute::RecordOnly);
    CHECK(recordingPause(true, true, false, false) == PauseRoute::Play);
}
