#include "FluxPlayer/utils/ResumePolicy.h"
#include "TestHarness.h"

using namespace FluxPlayer;

namespace {
HistoryEntry savedMedia() {
    HistoryEntry entry;
    entry.path = "sample.flac";
    entry.fileStamp = "100:200";
    entry.duration = 6300;
    entry.lastPosition = 1938;
    entry.lastPlayedAt = 1000;
    return entry;
}
}

TEST(Resume_LocalMediaAndTimeLabels) {
    const auto saved = savedMedia();
    CHECK(ResumePolicy::target(saved, saved, 900) == 1938);
    CHECK(ResumePolicy::formatTime(saved.lastPosition) == "32:18");
    CHECK(ResumePolicy::formatTime(saved.duration) == "01:45:00");
}

TEST(Resume_RejectStartEndLiveAndInvalidTimes) {
    auto entry = savedMedia();
    entry.duration = 100;
    entry.lastPosition = 10;
    CHECK(!ResumePolicy::eligible(entry));
    entry.lastPosition = 95;
    CHECK(ResumePolicy::eligible(entry));
    entry.lastPosition = 95.01;
    CHECK(!ResumePolicy::eligible(entry));
    entry.lastPosition = std::numeric_limits<double>::quiet_NaN();
    CHECK(!ResumePolicy::eligible(entry));
    entry.lastPosition = 50;
    entry.duration = 0;
    CHECK(!ResumePolicy::eligible(entry));
    entry.duration = std::numeric_limits<double>::infinity();
    CHECK(!ResumePolicy::eligible(entry));
    entry.duration = 100;
    entry.sourceType = HistorySourceType::NetworkUrl;
    CHECK(!ResumePolicy::eligible(entry));
    entry.sourceType = HistorySourceType::WebVideo;
    CHECK(!ResumePolicy::eligible(entry));
}

TEST(Resume_RejectReplacementAndCheckLegacyModificationTime) {
    auto saved = savedMedia();
    auto current = saved;
    current.fileStamp = "100:201";
    CHECK(ResumePolicy::target(saved, current, 900) == 0);
    saved.fileStamp.clear();
    CHECK(ResumePolicy::target(saved, current, 900) == 1938);
    CHECK(ResumePolicy::target(saved, current, 1001) == 0);
    current.duration += 5;
    CHECK(ResumePolicy::target(saved, current, 900) == 0);
    current.duration = saved.duration;
    current.fileStamp.clear();
    CHECK(ResumePolicy::target(saved, current, 900) == 0);
}

TEST(Resume_VodRequiresMatchingSourceAndEpisode) {
    auto saved = savedMedia();
    saved.sourceType = HistorySourceType::NetworkUrl;
    saved.fileStamp = "vod";
    CHECK(ResumePolicy::target(saved, saved, 0) == 1938);
    saved.sourceType = HistorySourceType::WebVideo;
    CHECK(ResumePolicy::target(saved, saved, 0) == 0);
    saved.title = "Episode 1";
    auto next = saved;
    CHECK(ResumePolicy::target(saved, next, 0) == 1938);
    next.title = "Episode 2";
    CHECK(ResumePolicy::target(saved, next, 0) == 0);
    next = saved;
    next.fileStamp.clear();
    CHECK(ResumePolicy::target(saved, next, 0) == 0);
}
