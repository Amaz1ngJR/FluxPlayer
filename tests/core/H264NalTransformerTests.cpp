#include "FluxPlayer/utils/H264NalTransformer.h"
#include "TestHarness.h"
#include "cctv_h5e/cctv_h5e_decrypt.hpp"

extern "C" {
#include <libavcodec/packet.h>
}

#include <algorithm>
#include <vector>

namespace {
using Bytes = std::vector<uint8_t>;

void checkLiveNal(const Bytes& input, const Bytes& expected) {
    auto* packet = av_packet_alloc();
    CHECK(packet != nullptr);
    if (!packet) return;
    const int result = av_new_packet(packet, static_cast<int>(input.size()) + 4);
    CHECK(result == 0);
    if (result == 0) {
        std::fill_n(packet->data, 3, 0);
        packet->data[3] = 1;
        std::copy(input.begin(), input.end(), packet->data + 4);
        packet->pts = 123;
        FluxPlayer::H264NalTransformer transformer(FluxPlayer::CctvProtectionMode::ClassicLive);
        std::string error;
        CHECK(transformer.process(packet, error));
        CHECK(packet->pts == 123);
        CHECK(packet->size == static_cast<int>(expected.size()) + 4);
        CHECK(std::equal(expected.begin(), expected.end(), packet->data + 4, packet->data + packet->size));
    }
    av_packet_free(&packet);
}
}  // namespace

TEST(CctvLive_IdrUsesPerSliceStrideAndTailGuard) {
    // Little-endian word 0x0101017c % 160 = 92. The third cell has only 16 bytes left.
    Bytes expected(232, 0x55);
    expected[0] = 0x65;
    expected[5] = 0x7c;
    expected[6] = expected[7] = expected[8] = 1;
    expected[60] = expected[61] = 0;
    expected[62] = 2;
    Bytes input = expected;
    for (int pos : {32, 124})
        cctv_h5e::tea_encrypt_block(input.data() + pos, input.data() + pos, input.data() + 5);
    input.insert(input.begin() + 62, 3);  // EPB must not shift the second cell.
    checkLiveNal(input, expected);
}

TEST(CctvLive_NonIdrUsesFourByteCellsAndSkipsShortSlices) {
    Bytes input(330, 0x55);
    input[0] = 0x41;
    input[1] = 0x9a;
    input[2] = 0x08;
    input[3] = 0xcd;
    input[4] = 0x88;
    input[5] = 0x8f;
    input[6] = 0xfe;
    Bytes expected = input;
    for (int pos : {32, 173})
        cctv_h5e::type1_decrypt_block_nal(expected.data() + pos, expected.data());
    checkLiveNal(input, expected);
    input.resize(128);
    checkLiveNal(input, input);
}
