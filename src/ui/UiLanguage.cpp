#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/utils/Config.h"

#include <unordered_map>

namespace FluxPlayer {

bool isChineseUi() {
    return Config::getInstance().read(&Config::Settings::uiLanguage) == "zh-CN";
}

static const auto& translations() {
    static const std::unordered_map<std::string_view, std::string_view> dictionary = {
#include "UiSkinTranslations.inc"
#include "UiSettingsTranslations.inc"
    };
    return dictionary;
}

std::string uiGlyphSample() {
    std::string text;
    for (const auto& pair : translations()) text.append(pair.second);
    return text;
}

std::string_view translateUi(std::string_view text, bool chinese) {
    if (!chinese || text.empty()) return text;
    const auto& dictionary = translations();
    const auto it = dictionary.find(text);
    return it == dictionary.end() ? text : it->second;
}

std::string translateUi(std::string_view text) {
    return std::string(translateUi(text, isChineseUi()));
}

} // namespace FluxPlayer
