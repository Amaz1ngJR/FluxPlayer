#include "FluxPlayer/decoder/TrackSelection.h"
#include "TestHarness.h"

using namespace FluxPlayer;

namespace {
const std::vector<TrackInfo> movie = {
    {1, TrackType::Audio, "eng", "Commentary", "aac", 2, true, false, true, true},
    {2, TrackType::Audio, "eng", "Original", "aac", 6, false, false, true},
    {4, TrackType::Audio, "cmn", "Mandarin", "aac", 2, true, false, true},
    {5, TrackType::Subtitle, "chi", "Bitmap", "pgs", 0, true, false, false},
    {7, TrackType::Subtitle, "eng", "English", "ass", 0, true, false, true},
    {8, TrackType::Subtitle, "zho", "Chinese", "ass", 0, false, false, true},
    {9, TrackType::Subtitle, "chi", "Forced", "subrip", 0, false, true, true},
};
} // namespace

TEST(TrackSelection_LanguageBeforeDefaultAndAvoidsCommentary) {
    const auto english = selectTracks(movie, {}, {}, "en_US");
    CHECK(english && english->audioIndex == 2 && english->subtitleIndex == 7);
    const auto chinese = selectTracks(movie, {}, {}, "ZH-CN");
    CHECK(chinese && chinese->audioIndex == 4 && chinese->subtitleIndex == 9);
    const auto fallback = selectTracks(movie, {}, {}, "ja");
    CHECK(fallback && fallback->audioIndex == 4 && fallback->subtitleIndex == 7);
}

TEST(TrackSelection_OverridesThenSavedThenAutomatic) {
    const auto saved = selectTracks(movie, {}, {1, kTrackOff}, "zh");
    CHECK(saved && saved->audioIndex == 1 && saved->subtitleIndex == kTrackOff);
    const auto switched = selectTracks(movie, {2, 8}, {1, kTrackOff}, "zh");
    CHECK(switched && switched->audioIndex == 2 && switched->subtitleIndex == 8);
    const auto off = selectTracks(movie, {kTrackAuto, kTrackOff}, {2, 8}, "zh");
    CHECK(off && off->audioIndex == 2 && off->subtitleIndex == kTrackOff);
    const auto stale = selectTracks(movie, {}, {42, 5}, "en");
    CHECK(stale && stale->audioIndex == 2 && stale->subtitleIndex == 7);
}

TEST(TrackSelection_InvalidCandidatesFailInsteadOfFallingBack) {
    CHECK(!selectTracks(movie, {2, 5}, {}, "en"));
    CHECK(!selectTracks(movie, {7, 2}, {}, "en"));
    CHECK(!selectTracks(movie, {42, 8}, {}, "en"));
    CHECK(!selectTracks(movie, {kTrackOff, 8}, {}, "en"));
    CHECK(!selectTracks(movie, {2, -3}, {}, "en"));
    const auto videoOnly = selectTracks({}, {kTrackOff, kTrackOff}, {}, "en");
    CHECK(videoOnly && videoOnly->audioIndex == -1 && videoOnly->subtitleIndex == -1);
}

TEST(TrackSelection_NetworkPreferencesAreNotStored) {
    const std::string url = "https://example.invalid/movie.mkv";
    CHECK(!saveTrackPreferences(url, 1, 2));
    const auto saved = loadTrackPreferences(url);
    CHECK(saved.audioIndex == kTrackAuto && saved.subtitleIndex == kTrackAuto);
}
