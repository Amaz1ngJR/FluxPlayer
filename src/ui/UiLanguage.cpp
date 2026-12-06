#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/utils/Config.h"

#include <unordered_map>

namespace FluxPlayer {

bool isChineseUi() {
    return Config::getInstance().read(&Config::Settings::uiLanguage) == "zh-CN";
}

std::string_view translateUi(std::string_view text, bool chinese) {
    if (!chinese || text.empty()) return text;
    static const std::unordered_map<std::string_view, std::string_view> dictionary = {
#include "UiSkinTranslations.inc"
#include "UiSettingsTranslations.inc"
    };
    const auto it = dictionary.find(text);
    return it == dictionary.end() ? text : it->second;
}

std::string translateUi(std::string_view text) {
    return std::string(translateUi(text, isChineseUi()));
}

} // namespace FluxPlayer
