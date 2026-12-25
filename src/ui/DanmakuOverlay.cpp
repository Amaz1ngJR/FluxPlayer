#include "DanmakuOverlay.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/utils/Config.h"

#include <algorithm>
#include <chrono>
#include <imgui.h>

namespace FluxPlayer {

const char* DanmakuOverlay::label() const {
    if (failed_) return "Retry DM";
    if (comments_ && comments_->empty()) return "No danmaku";
    if (!enabled_) return "Danmaku off";
    return pending_.valid() ? "Loading DM" : "Danmaku on";
}

void DanmakuOverlay::toggle() {
    enabled_ = !enabled_;
    noticeUntil_ = ImGui::GetTime() + 1.5;
    if (!enabled_ || pending_.valid() || (comments_ && !comments_->empty())) return;
    failed_ = false;
    comments_.reset();
    try {
        pending_ = std::async(std::launch::async, Danmaku::load, source_, std::ref(cancel_));
    } catch (const std::exception&) {
        failed_ = true;
        enabled_ = false;
    }
}

void DanmakuOverlay::render(double seconds, bool showNotice) {
    if (pending_.valid() && pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            comments_ = pending_.get();
        } catch (const std::exception&) {
            comments_.reset();
        }
        failed_ = !comments_;
        if (enabled_) {
            enabled_ = comments_ && !comments_->empty();
            noticeUntil_ = ImGui::GetTime() + (enabled_ ? 1.5 : 3.0);
        }
    }

    const auto size = ImGui::GetIO().DisplaySize;
    if (size.x <= 0 || size.y <= 0) return;
    if (showNotice && (ImGui::GetTime() < noticeUntil_ || (enabled_ && pending_.valid()))) {
        ImGui::SetNextWindowPos({size.x * .5f, size.y * .13f}, ImGuiCond_Always, {.5f, 0});
        if (ImGui::Begin("##DanmakuStatus", nullptr, ImGuiWindowFlags_NoDecoration |
                ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImGui::TextUnformatted(translateUi(failed_ ? "Could not load danmaku. Press D to retry." : label()).c_str());
        }
        ImGui::End();
    }
    if (!enabled_ || !comments_) return;
    const auto settings = Config::getInstance().read(&Config::Settings::danmaku);
    const float fontSize = std::clamp(size.y / 36.f, 15.f, 32.f) * settings.fontScale / 100.f;
    auto* font = ImGui::GetFont();
    if (width_ != size.x || height_ != size.y || settings.area != layoutSettings_.area ||
        settings.density != layoutSettings_.density || settings.speed != layoutSettings_.speed ||
        settings.fontScale != layoutSettings_.fontScale) {
        layoutSettings_ = settings;
        width_ = size.x;
        height_ = size.y;
        layout_.arrange(*comments_, width_, height_, fontSize, [&](const std::string& text) {
            return font->CalcTextSizeA(fontSize, FLT_MAX, 0, text.c_str()).x;
        }, settings);
    }
    const int alpha = settings.opacity * 255 / 100;
    auto* draw = ImGui::GetBackgroundDrawList();
    for (const auto& item : layout_.at(seconds)) {
        const auto rgb = item.comment->rgb;
        const auto color = IM_COL32(rgb >> 16, (rgb >> 8) & 255, rgb & 255, alpha);
        const auto* text = item.comment->text.c_str();
        draw->AddText(font, fontSize, {item.x + 1, item.y + 1}, IM_COL32(0, 0, 0, alpha * 9 / 10), text);
        draw->AddText(font, fontSize, {item.x, item.y}, color, text);
    }
}
} // namespace FluxPlayer
