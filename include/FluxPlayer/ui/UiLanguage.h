#pragma once

#include <string>
#include <string_view>

namespace FluxPlayer {

bool isChineseUi();
std::string uiGlyphSample();
std::string_view translateUi(std::string_view text, bool chinese);
std::string translateUi(std::string_view text);

} // namespace FluxPlayer
