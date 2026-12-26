#include "TestHarness.h"
#include "FluxPlayer/ui/OpeningSource.h"

using namespace FluxPlayer;

TEST(OpeningSource_LocalFile) {
    const auto source = describeOpeningSource("/tmp/视频/海边.mp4");
    CHECK(!source.network && !source.bilibili);
    CHECK(source.label == "海边.mp4");
    CHECK(describeOpeningSource("C:\\Movies\\clip.mkv").label == "clip.mkv");
    CHECK(describeOpeningSource("file:///tmp/clip.mov?key=secret").label == "clip.mov");
}

TEST(OpeningSource_WebVideo) {
    // Display-only fixture. No network request and no real video identifier.
    const auto source = describeOpeningSource("https://user:pass@WWW.BILIBILI.COM/video/BV_DEMO_ONLY/?token=test#frag");
    CHECK(source.network && source.bilibili);
    CHECK(source.label == "bilibili.com/video/BV_DEMO_ONLY");
    CHECK(describeOpeningSource("https://bilibili.com/private/key").label == "bilibili.com");
    CHECK(!describeOpeningSource("https://notbilibili.com/video/BV_DEMO_ONLY").bilibili);
    CHECK(!describeOpeningSource("https://bilibili.com@host.invalid/watch").bilibili);
}

TEST(OpeningSource_StreamRedactsCredentials) {
    const auto source = describeOpeningSource("rtsp://user:pass@[::1]:8554/private/stream?key=test");
    CHECK(source.network && !source.bilibili);
    CHECK(source.label == "rtsp://[::1]:8554");
    CHECK(describeOpeningSource("https://cdn.invalid?key=value").label == "https://cdn.invalid");
}
