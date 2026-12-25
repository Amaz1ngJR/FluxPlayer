#include "TestHarness.h"
#include "FluxPlayer/subtitle/Danmaku.h"

using namespace FluxPlayer::Danmaku;

TEST(Danmaku_OnlyBilibiliVideoPagesAndSelectedPart) {
    auto source = identify("https://www.bilibili.com/video/BV1114y1k7MC/?spm_id_from=test&p=3&vd_source=value#t=4", false);
    CHECK(source.videoId == "BV1114y1k7MC");
    CHECK(source.part == 3);
    CHECK(identify("https://m.bilibili.com/video/av123", false).part == 1);
    CHECK(!identify("https://www.bilibili.com.example/video/BV1114y1k7MC/", false));
    CHECK(!identify("https://www.bilibili.com/video/BV1114y1k7MC/?p=0", false));
    CHECK(!identify("https://live.bilibili.com/123", false));
    CHECK(!identify("https://cdn.example/movie.mp4", false));
}

TEST(Danmaku_ParseSortedPlainTextAndEmptyTrack) {
    const auto empty = parseXml("<?xml version=\"1.0\"?><i><chatid>1256297679</chatid></i>");
    CHECK(empty && empty->empty());
    CHECK(!parseXml("<html>forbidden</html>"));
    CHECK(!parseXml("<!DOCTYPE i><i></i>"));
    CHECK(!parseXml("<i><d p=\"0,1,25,0\">bad</i>"));
    const auto track = parseXml(R"(<i>
        <d p="29.85700,1,25,16777215,1591373174,0,hash,33,10">滚动</d>
        <d p="0,5,18,16711680">A &amp; &lt;B&gt; &quot;C&quot;</d>
        <d p="-1,4,25,1">early</d>
        <d p="nan,4,25,1">invalid</d>
        <d p="1,8,25,1">script</d>
        <d p="2,1,25,16777216">invalid color</d>
    </i>)");
    CHECK(track && track->size() == 2);
    if (!track || track->size() != 2) return;
    CHECK(track->front().text == "A & <B> \"C\"");
    CHECK(track->front().mode == 5 && track->front().rgb == 0xff0000);
    CHECK_NEAR(track->back().start, 29.857, 1e-6);
    CHECK(track->back().text == "滚动");
}

TEST(Danmaku_SeekPauseAndCrowdedLanes) {
    const Comments comments{{1,1,0,"first"}, {1,1,0,"second"}, {1,4,0,"bottom"},
                            {1,5,0,"top"}, {1,6,0,"reverse"}};
    Layout layout;
    layout.arrange(comments, 800, 500, 20, [](const auto&) { return 100.f; });
    const auto frame = layout.at(2);
    CHECK(frame.size() == 5);
    if (frame.size() != 5) return;
    CHECK(frame[0].y != frame[1].y);
    CHECK(frame[2].y > frame[3].y);
    CHECK(frame[2].x == 350 && frame[3].x == 350);
    CHECK(layout.at(2)[0].x == frame[0].x);
    CHECK(layout.at(3)[0].x < frame[0].x);
    CHECK(layout.at(3)[4].x > frame[4].x);
    CHECK(layout.at(5).size() == 3);
    CHECK(layout.at(8).empty());
    CHECK(layout.at(0).empty());
    CHECK(layout.at(2)[0].x == frame[0].x);
    layout.arrange(comments, 400, 50, 20, [](const auto&) { return 100.f; });
    CHECK(layout.at(2).size() == 1);
}

TEST(Danmaku_SettingsSnapAndClamp) {
    Settings s;
    CHECK(s.area == 100 && s.density == 0 && s.opacity == 80 && s.fontScale == 100 && s.speed == 3);
    CHECK(area.assign(s, "55.12") && s.area == 60);
    CHECK(density.assign(s, "2") && s.density == 2);
    CHECK(opacity.assign(s, "0") && s.opacity == 10);
    CHECK(fontScale.assign(s, "190") && s.fontScale == 175);
    CHECK(speed.assign(s, "3.57") && s.speed == 4);
    CHECK(!speed.assign(s, "NaN") && s.speed == 4);
    CHECK(!area.assign(s, "80%") && s.area == 60);
}

TEST(Danmaku_DisplayAreaDensityAndSpeed) {
    const Comments comments(100, Comment{0, 1, 0xffffff, "crowd"});
    Layout layout;
    Settings settings;
    auto arrange = [&](float size) {
        layout.arrange(comments, 800, 600, size, [](const auto&) { return 50.f; }, settings);
        return layout.at(1.);
    };
    const auto normal = arrange(20);
    settings.area = 40;
    const auto partial = arrange(20);
    CHECK(partial.size() < normal.size() && !partial.empty());
    for (const auto& item : partial) CHECK(item.y + 20 <= 240);
    CHECK(arrange(30).size() < partial.size());
    settings.density = 1;
    const auto compact = arrange(20);
    settings.density = 2;
    const auto overlap = arrange(20);
    CHECK(partial.size() < compact.size() && compact.size() < overlap.size());
    settings.speed = 5;
    const auto fast = arrange(20);
    CHECK(!fast.empty() && !normal.empty() && fast.front().x < normal.front().x);
    CHECK(layout.at(6).empty());
    settings.speed = 1;
    arrange(20);
    CHECK(!layout.at(8).empty());
}
