#pragma once

#include <cstdint>
#include <vector>
extern "C" {
#include <libavformat/avio.h>
}

namespace FluxPlayer {
// head and optional tail are disjoint ranges of one file, not a concatenation.
struct PreviewBytes {
    std::vector<uint8_t> head, tail;
    int64_t size = 0;
};
struct PreviewInfo {
    int width = 0, height = 0;
    double duration = 0;
    bool hardwareDecoded = false;
};
std::vector<uint8_t> decodeBrowserPreview(const PreviewBytes& input, AVIOInterruptCB interrupt,
                                         PreviewInfo* info = nullptr);
}
