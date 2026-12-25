#include "TestHarness.h"
#include "../../src/ui/MediaEngines.h"
#include "FluxPlayer/ui/PlaybackMetrics.h"

using namespace FluxPlayer;

TEST(PlaybackMetrics_MeasuresDeltasAcrossStableInterfacesAndMediaInput) {
    PlaybackMetrics m;
    auto t = PlaybackMetrics::Clock::time_point{};
    PlaybackCounters c;
    c.source = std::make_shared<PlaybackTraffic>(true);
    c.links["wifi"] = {10, 30};
    c.links["usb"] = {100, 500};
    c.processSeconds = 1;
    m.update(c,t);
    CHECK(m.history.empty() && m.cpu < 0 && m.mediaRate < 0);
    c.links["wifi"] = {210, 130};
    c.links["usb"] = {300, 1000};
    c.links["new"] = {100000, 300000};
    c.processSeconds = 3.5;
    c.residentBytes = 900000;
    c.mediaBytes = 8000;
    m.update(c,t+std::chrono::seconds(2));
    CHECK(m.history.size() == 1);
    CHECK(m.history.back().up == 200 && m.history.back().down == 300);
    CHECK(m.cpu == 125 && m.residentBytes == 900000);
    CHECK(m.mediaRate == 4000 && m.estimated);
    c.source = std::make_shared<PlaybackTraffic>();
    c.mediaBytes = 100;
    c.links.clear();
    c.links["wifi"] = {0,0};
    m.update(c,t+std::chrono::seconds(3));
    CHECK(m.history.back().up < 0 && m.history.back().down < 0);
    CHECK(m.mediaRate < 0 && !m.estimated);
}

TEST(PlaybackMetrics_IdleHistoryIsBoundedAndSleepResetsBaseline) {
    PlaybackMetrics m;
    PlaybackCounters c;
    c.links["wifi"] = {0,0};
    c.source = std::make_shared<PlaybackTraffic>();
    auto t = PlaybackMetrics::Clock::time_point{};
    for (int i=0; i<80; ++i) {
        t += std::chrono::seconds(1);
        m.update(c,t);
    }
    CHECK(m.history.size() == PlaybackMetrics::historyLength);
    CHECK(m.history.back().down == 0 && m.mediaRate == 0);
    CHECK(m.cpu < 0 && m.residentBytes < 0);
    m.update(c,t+std::chrono::seconds(30));
    CHECK(m.history.empty() && m.mediaRate < 0);
}

TEST(MediaEngines_IndependentIdleTimeAndUnknownReadings) {
    EngineIdleSample first{1000, 800, 400};
    CHECK(first.since({}).decode < 0);
    EngineIdleSample next{2000, 1550, 400};
    auto active = next.since(first);
    CHECK_NEAR(active.decode, 25.0, 0.001);
    CHECK_NEAR(active.encode, 100.0, 0.001);
    next = {2000, 1800, -1};
    CHECK(next.since(first).decode == 0 && next.since(first).encode < 0);
    next = {2000, 100, 2000};
    CHECK(next.since(first).decode < 0 && next.since(first).encode < 0);
    CHECK(first.since(first).decode < 0);
}
