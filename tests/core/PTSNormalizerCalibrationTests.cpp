// PTSNormalizer 直播基准校准：对端迟迟不到时的兜底，避免一路被永久丢弃。
#include "FluxPlayer/core/PTSNormalizer.h"
#include "TestHarness.h"

using FluxPlayer::PTSNormalizer;

namespace {
constexpr double kVideoPTS = 91235.0;
constexpr double kAudioPTS = 91233.0;
}  // namespace

// 正常路径：两路首帧都到，基准取较晚者（既有行为不变）。
TEST(PTS_BothStreamsCalibrateToLaterFirstFrame) {
    PTSNormalizer n;
    n.setHasVideoStream(true);
    n.setHasAudioStream(true);
    n.reset();
    // 先到视频：只有视频首帧时还不能校准，该帧被丢弃（既有行为）。
    CHECK(n.normalizeVideo(kVideoPTS, 1.0 / 25).drop);
    // 音频首帧到达即校准基准（取较晚的视频首帧）。该帧本身仍可能因“早于基准”被丢，
    // 这属于既有的起播裁剪规则，不能据此判断校准是否完成。
    n.normalizeAudio(kAudioPTS, 0.02);
    // 校准完成后，视频侧在基准之后应正常放行。
    auto v = n.normalizeVideo(kVideoPTS + 0.04, 1.0 / 25);
    CHECK(!v.drop);
}

// 关键回归：视频轨始终不给帧时，音频必须在有限帧数内自行校准，而不是永久丢弃。
TEST(PTS_AudioCalibratesAloneWhenVideoNeverArrives) {
    PTSNormalizer n;
    n.setHasVideoStream(true);
    n.setHasAudioStream(true);
    n.reset();

    bool everDelivered = false;
    for (int i = 0; i < PTSNormalizer::kMaxFramesWaitingForPeer + 5; ++i) {
        auto r = n.normalizeAudio(kAudioPTS + i * 0.02, 0.02);
        if (!r.drop) { everDelivered = true; break; }
    }
    CHECK(everDelivered);
}

// 反向：音频轨始终不给帧时，视频也必须能自行校准。
TEST(PTS_VideoCalibratesAloneWhenAudioNeverArrives) {
    PTSNormalizer n;
    n.setHasVideoStream(true);
    n.setHasAudioStream(true);
    n.reset();

    bool everDelivered = false;
    for (int i = 0; i < PTSNormalizer::kMaxFramesWaitingForPeer + 5; ++i) {
        auto r = n.normalizeVideo(kVideoPTS + i * 0.04, 0.04);
        if (!r.drop) { everDelivered = true; break; }
    }
    CHECK(everDelivered);
}

// 兜底不能无限推迟：在阈值之前必须仍然丢弃（保持“先等对端”的原有语义）。
TEST(PTS_WaitsBeforeFallingBack) {
    PTSNormalizer n;
    n.setHasVideoStream(true);
    n.setHasAudioStream(true);
    n.reset();

    auto first = n.normalizeAudio(kAudioPTS, 0.02);
    CHECK(first.drop);
    auto early = n.normalizeAudio(kAudioPTS + 0.02, 0.02);
    CHECK(early.drop);
}

// 纯音频流不应等待视频（既有行为）。
TEST(PTS_AudioOnlyDoesNotWaitForVideo) {
    PTSNormalizer n;
    n.setHasVideoStream(false);
    n.setHasAudioStream(true);
    n.reset();
    CHECK(!n.normalizeAudio(kAudioPTS, 0.02).drop);
}
