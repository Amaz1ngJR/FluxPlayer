#include "FluxPlayer/ui/FluxUI/ImGuiBackend.h"
#include "FluxPlayer/ui/SkinManager.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

// For image loading
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"
#include <glad/glad.h>
#include <GLFW/glfw3.h>

namespace FluxPlayer::FluxUI {

namespace {
/// 命令里只带角色名（如 "textMuted"），取色统一走当前皮肤快照，
/// 这样 Lua 皮肤换配色时控件文字跟着变，不需要后端记一份调色板。
const SkinSnapshot& skinForCommands() {
    static const SkinSnapshot fallback{};
    auto snapshot = SkinManager::instance().current();
    return snapshot ? *snapshot : fallback;
}

// Keep the display/mono font when it covers the label. Otherwise measure and
// draw with the same CJK-capable font, including for wrapped text.
ImFont* fontForText(ImFont* preferred, ImFont* fallback, const std::string& text) {
    if (!fallback || preferred == fallback) return preferred;
    const char* current = text.data();
    const char* end = current + text.size();
    while (current < end) {
        unsigned int codepoint = 0;
        const int consumed = ImTextCharFromUtf8(&codepoint, current, end);
        if (consumed <= 0) break;
        current += consumed;
        if (codepoint >= 0x20 && codepoint <= IM_UNICODE_CODEPOINT_MAX &&
            !preferred->FindGlyphNoFallback(static_cast<ImWchar>(codepoint)) &&
            fallback->FindGlyphNoFallback(static_cast<ImWchar>(codepoint))) return fallback;
    }
    return preferred;
}

// 原生控件必须消费皮肤提交的字号和高度；仅改变 bounds 不会改变 ImGui 的命中尺寸。
class ScopedWidgetMetrics {
public:
    explicit ScopedWidgetMetrics(const DrawCommand& cmd, bool checkbox = false) {
        const float baseSize = ImGui::GetFontSize();
        const ImFont* font = ImGui::GetFont();
        originalScale_ = baseSize / (font->FontSize * font->Scale * ImGui::GetIO().FontGlobalScale);
        const ImVec2 padding = ImGui::GetStyle().FramePadding;
        const float ratio = checkbox && cmd.bounds.height > 0.0f
            ? cmd.bounds.height / ImGui::GetFrameHeight()
            : (cmd.fontSize > 0.0f ? cmd.fontSize / baseSize : 1.0f);
        const float fontSize = baseSize * ratio;
        ImGui::SetWindowFontScale(originalScale_ * ratio);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
            {padding.x * ratio, cmd.bounds.height > 0.0f
                ? std::max(0.0f, (cmd.bounds.height - fontSize) * 0.5f) : padding.y * ratio});
        const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x * ratio, spacing.y * ratio});
    }
    ~ScopedWidgetMetrics() {
        ImGui::PopStyleVar(2);
        ImGui::SetWindowFontScale(originalScale_);
    }
private:
    float originalScale_;
};

ImU32 colorOf(const SkinColor& c) { return static_cast<ImU32>(c.imu32); }

// Keep the lower-right corner of the TV open for the state mark. Coordinates
// are in a 36-unit square, independent of the skin's larger button hit area.
void drawDanmakuIcon(ImDrawList& draw, const DrawCommand& cmd, ImFont* font) {
    const auto& b = cmd.bounds;
    const float scale = std::min(b.width, b.height) / 36.f;
    if (scale <= 0) return;
    const auto point = [&](float x, float y) {
        return ImVec2{b.x + b.width * .5f + (x - 18) * scale,
                      b.y + b.height * .5f + (y - 18) * scale};
    };
    const auto ink = colorOf(cmd.color);
    const float stroke = 2.55f * scale;
    auto segment = [&](ImVec2 a, ImVec2 z, ImU32 color) {
        const ImVec2 ends[] = {a, z};
        draw.AddPolyline(ends, 2, color, 0, stroke);
        draw.AddCircleFilled(a, stroke * .5f, color);
        draw.AddCircleFilled(z, stroke * .5f, color);
    };
    segment(point(11, 3), point(14, 7.5f), ink);
    segment(point(22, 3), point(19, 7.5f), ink);
    draw.PathLineTo(point(14.5f, 28.5f));
    draw.PathArcTo(point(9, 23), 5.5f * scale, IM_PI * .5f, IM_PI);
    draw.PathArcTo(point(9, 13), 5.5f * scale, IM_PI, IM_PI * 1.5f);
    draw.PathArcTo(point(24, 13), 5.5f * scale, IM_PI * 1.5f, IM_PI * 2);
    draw.PathLineTo(point(29.5f, 18));
    draw.PathStroke(ink, 0, stroke);
    draw.AddCircleFilled(point(14.5f, 28.5f), stroke * .5f, ink);
    draw.AddCircleFilled(point(29.5f, 18), stroke * .5f, ink);

    // Center the glyph's visible ink, excluding CJK font bearings.
    constexpr ImWchar character = 0x5F39; // 弹
    if (const auto* glyph = font->FindGlyph(character)) {
        const float ratio = 14.f * scale / std::max(1.f, glyph->Y1 - glyph->Y0);
        const auto center = point(16.5f, 17.5f);
        const ImVec2 pos{std::round(center.x - (glyph->X0 + glyph->X1) * .5f * ratio),
                         std::round(center.y - (glyph->Y0 + glyph->Y1) * .5f * ratio)};
        font->RenderChar(&draw, font->FontSize * ratio, pos, ink, character);
    }
    if (cmd.checked) {
        segment(point(19.5f, 27), point(24, 31.5f), colorOf(cmd.color2));
        segment(point(24, 31.5f), point(33, 21.5f), colorOf(cmd.color2));
    } else {
        draw.AddCircle(point(27, 27), 5.35f * scale, ink, 24, 2.f * scale);
        segment(point(23.6f, 23.6f), point(30.4f, 30.4f), ink);
    }
}

// Player glyphs share a 36-unit grid and round line caps.
void drawPlaybackTool(ImDrawList& draw, const DrawCommand& cmd) {
    const auto& b = cmd.bounds;
    const float scale = std::min(b.width, b.height) / 36.f;
    if (scale <= 0) return;
    const ImVec2 center{b.x + b.width * .5f, b.y + b.height * .5f};
    const float stroke = 2.6f * scale;
    const auto ink = colorOf(cmd.color);
    auto polar = [&](float angle, float radius) {
        return ImVec2{center.x + std::cos(angle) * radius * scale,
                      center.y + std::sin(angle) * radius * scale};
    };
    auto point = [&](float x, float y) {
        return ImVec2{center.x + x * scale, center.y + y * scale};
    };
    auto line = [&](float x, float y, float x2, float y2) {
        const ImVec2 ends[] = {point(x, y), point(x2, y2)};
        draw.AddPolyline(ends, 2, ink, 0, stroke);
        for (const auto& p : ends) draw.AddCircleFilled(p, stroke * .5f, ink, 10);
    };
    auto bar = [&](float left, float top, float right, float bottom, float rounding) {
        draw.AddRectFilled(point(left, top), point(right, bottom), ink, rounding * scale);
    };
    switch (cmd.icon) {
    case PlaybackIcon::Play:
        draw.PathLineTo(point(-9, -11));
        draw.PathBezierQuadraticCurveTo(point(-9, -15), point(-5.5f, -13), 6);
        draw.PathLineTo(point(12, -2));
        draw.PathBezierQuadraticCurveTo(point(15, 0), point(12, 2), 6);
        draw.PathLineTo(point(-5.5f, 13));
        draw.PathBezierQuadraticCurveTo(point(-9, 15), point(-9, 11), 6);
        draw.PathFillConvex(ink);
        return;
    case PlaybackIcon::Pause:
        bar(-10, -13, -3, 13, 2);
        bar(3, -13, 10, 13, 2);
        return;
    case PlaybackIcon::Stop:
        bar(-10, -10, 10, 10, 3);
        return;
    case PlaybackIcon::Volume:
    case PlaybackIcon::Muted:
        draw.PathLineTo(point(-5, -5));
        draw.PathLineTo(point(2, -11));
        draw.PathLineTo(point(2, 11));
        draw.PathLineTo(point(-5, 5));
        draw.PathLineTo(point(-12, 5));
        draw.PathLineTo(point(-12, -5));
        draw.PathStroke(ink, ImDrawFlags_Closed, stroke);
        if (cmd.icon == PlaybackIcon::Muted) {
            line(7, -4, 14, 4);
            line(7, 4, 14, -4);
        } else {
            const int waves = cmd.value <= 0 ? 0 : cmd.value < .5 ? 1 : 2;
            for (int i = 0; i < waves; ++i) {
                draw.PathArcTo(center, (8.5f + i * 5.5f) * scale, -.72f, .72f, 16);
                draw.PathStroke(ink, 0, stroke);
            }
        }
        return;
    case PlaybackIcon::Fullscreen:
    case PlaybackIcon::Restore:
        for (int x : {-1, 1}) for (int y : {-1, 1}) {
            const float a = cmd.icon == PlaybackIcon::Fullscreen ? 12.f : 5.f;
            const float b = 17.f - a;
            line(a*x, a*y, b*x, a*y);
            line(a*x, a*y, a*x, b*y);
        }
        return;
    case PlaybackIcon::Tracks:
        for (int i = -1; i <= 1; ++i) {
            const float y = i * 9.f, x = i == 0 ? 5.f : -5.f;
            line(-12, y, x - 4, y);
            line(x + 4, y, 12, y);
            draw.AddCircle(point(x, y), 3.1f * scale, ink, 16, stroke);
        }
        return;
    case PlaybackIcon::Video:
        draw.AddRect(point(-13,-9), point(5,9), ink, 4*scale, 0, stroke);
        line(5,-3,13,-8); line(13,-8,13,8); line(13,8,5,3);
        if (cmd.checked) draw.AddCircleFilled(point(-4,0), 3.5f*scale, ink);
        return;
    case PlaybackIcon::Audio:
        draw.AddRect(point(-5,-14), point(5,3), ink, 5*scale, 0, stroke);
        draw.PathArcTo(point(0,-2), 10*scale, 0, IM_PI, 24);
        draw.PathStroke(ink, 0, stroke);
        line(0,8,0,13); line(-5,13,5,13);
        if (cmd.checked) draw.AddCircleFilled(point(0,-5), 2.5f*scale, ink);
        return;
    case PlaybackIcon::Info:
        draw.AddCircle(center, 12.5f * scale, ink, 36, stroke);
        draw.AddCircleFilled(point(0,-6), 1.8f * scale, ink);
        line(0,-1,0,6);
        return;
    case PlaybackIcon::Stats:
        bar(-12, -2, -7, 11, 1.8f);
        bar(-2.5f, -12, 2.5f, 11, 1.8f);
        bar(7, -7, 12, 11, 1.8f);
        return;
    case PlaybackIcon::Download:
        line(0,-13,0,4); line(-7,-3,0,4); line(0,4,7,-3);
        line(-12,6,-12,11); line(-12,11,12,11); line(12,11,12,6);
        return;
    case PlaybackIcon::Cancel:
        line(-8,-8,8,8); line(-8,8,8,-8);
        return;
    case PlaybackIcon::More:
        for (int i = -1; i <= 1; ++i) draw.AddCircleFilled(point(9.f*i,0), 2.2f*scale, ink);
        return;
    case PlaybackIcon::None:
    case PlaybackIcon::Danmaku:
        return;
    case PlaybackIcon::Settings:
        break;
    case PlaybackIcon::Brightness:
        draw.AddCircle(center, 7.f * scale, ink, 32, stroke);
        for (int i = 0; i < 8; ++i) {
            const float angle = i * IM_PI / 4;
            const ImVec2 ray[] = {polar(angle, 11.2f), polar(angle, 14.8f)};
            draw.AddPolyline(ray, 2, ink, 0, stroke);
            for (const auto& end : ray) draw.AddCircleFilled(end, stroke * .5f, ink, 8);
        }
        return;
    }

    // Six rounded teeth with a continuous outline and a hollow hub.
    for (int i = 0; i < 6; ++i) {
        const float a = i * IM_PI / 3 - IM_PI * .5f;
        draw.PathLineTo(polar(a - .36f, 11.1f));
        draw.PathLineTo(polar(a - .26f, 11.9f));
        draw.PathLineTo(polar(a - .21f, 14.3f));
        draw.PathBezierQuadraticCurveTo(polar(a - .20f, 15.4f), polar(a - .11f, 15.4f), 3);
        draw.PathLineTo(polar(a + .11f, 15.4f));
        draw.PathBezierQuadraticCurveTo(polar(a + .20f, 15.4f), polar(a + .21f, 14.3f), 3);
        draw.PathLineTo(polar(a + .26f, 11.9f));
        draw.PathLineTo(polar(a + .36f, 11.1f));
    }
    draw.PathStroke(ink, ImDrawFlags_Closed, stroke);
    draw.AddCircle(center, 5.4f * scale, ink, 28, stroke);
}

SkinColor mixColor(const SkinColor& a, const SkinColor& b, float t) {
    SkinColor out;
    out.r = a.r + (b.r - a.r) * t;
    out.g = a.g + (b.g - a.g) * t;
    out.b = a.b + (b.b - a.b) * t;
    out.a = a.a + (b.a - a.a) * t;
    out.imu32 = ImGui::ColorConvertFloat4ToU32({out.r, out.g, out.b, out.a});
    return out;
}

SkinColor sampleGradient(const SkinGradient& gradient, float t, float phase = 0.0f) {
    if (gradient.stops.empty()) return {};
    if (gradient.stops.size() == 1) return gradient.stops.front();
    const float shifted = t + phase;
    if (phase == 0.0f) t = std::clamp(shifted, 0.0f, 1.0f);
    else {
        t = std::fmod(shifted, 1.0f);
        if (t < 0.0f) t += 1.0f;
    }
    const std::vector<float>* positions = gradient.positions.size() == gradient.stops.size()
        ? &gradient.positions : nullptr;
    size_t index = 0;
    float local = 0.0f;
    if (positions) {
        if (t <= positions->front()) return gradient.stops.front();
        if (t >= positions->back()) return gradient.stops.back();
        while (index + 1 < positions->size() && t > (*positions)[index + 1]) ++index;
        const float span = std::max(0.0001f, (*positions)[index + 1] - (*positions)[index]);
        local = (t - (*positions)[index]) / span;
    } else {
        const float scaled = t * static_cast<float>(gradient.stops.size() - 1);
        index = std::min(static_cast<size_t>(scaled), gradient.stops.size() - 2);
        local = scaled - static_cast<float>(index);
    }
    return mixColor(gradient.stops[index], gradient.stops[index + 1], local);
}

ImU32 scaledAlpha(SkinColor color, float scale) {
    color.a = std::clamp(color.a * scale, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32({color.r, color.g, color.b, color.a});
}

void drawGradientSegment(ImDrawList* drawList, ImVec2 start, ImVec2 end,
                         const SkinGradient& gradient, float thickness,
                         float glow, float phase, float startT = 0.0f, float endT = 1.0f) {
    if (gradient.stops.empty()) return;
    const float length = std::hypot(end.x - start.x, end.y - start.y);
    const int segments = std::clamp(static_cast<int>(length / 6.0f), 8, 256);
    for (int i = 0; i < segments; ++i) {
        const float a = static_cast<float>(i) / segments;
        const float b = static_cast<float>(i + 1) / segments;
        const ImVec2 p0(start.x + (end.x - start.x) * a, start.y + (end.y - start.y) * a);
        const ImVec2 p1(start.x + (end.x - start.x) * b, start.y + (end.y - start.y) * b);
        const SkinColor color = sampleGradient(gradient, startT + (endT - startT) * (a + b) * 0.5f, phase);
        if (glow > 0.0f) {
            drawList->AddLine(p0, p1, scaledAlpha(color, 0.10f * glow), thickness + 8.0f * glow);
            drawList->AddLine(p0, p1, scaledAlpha(color, 0.22f * glow), thickness + 4.0f * glow);
        }
        drawList->AddLine(p0, p1, colorOf(color), thickness);
    }
}
}

ImGuiBackend::ImGuiBackend(ImFont* bodyFont, ImFont* displayFont, ImFont* monoFont, ImFont* subtitleFont)
    : bodyFont_(bodyFont), displayFont_(displayFont), monoFont_(monoFont), subtitleFont_(subtitleFont) {}

void ImGuiBackend::beginSurface(const std::string& name, const Rect& bounds) {
    surface_ = bounds;
    currentSurface_ = name;
    // 输入是否可用 = 全局开关 && 该 surface 没有被单独禁用。
    // 设置面板这类「叠在播放界面之上的浮层」必须保持可交互，否则点不动。
    const auto disabled = disabledSurfaces_.find(name);
    const bool surfaceInput = inputEnabled_ &&
        (disabled == disabledSurfaces_.end() || !disabled->second);
    currentSurfaceInputEnabled_ = surfaceInput;
    // subtitle / toast 是纯展示叠层：皮肤在这两个 surface 里只提交 rect / text，没有任何
    // 可点控件，因此它们不需要鼠标输入。但它们的宿主窗口是【全屏】的，一旦带上
    // 接收鼠标的资格，就会和真正需要输入的 surface 争抢 g.HoveredWindow。
    //
    // 而 ImGui 的悬停判定（FindHoveredWindow）从 g.Windows 末尾倒序扫描，只认第一个命中；
    // 又因为这里的宿主窗口都带 NoBringToFrontOnFocus，ImGui 走 push_front 入栈
    //（imgui.cpp），窗口排位由【创建顺序】决定、创建后不再变化。于是 toast 这种
    // 早期创建的全屏窗口会长期霸占悬停名额，导致后创建的 settings 明明画在最上层
    //（g.Windows 索引 0），却永远拿不到 IsWindowHovered()，表现为「设置面板点不动」。
    // 加 NoInputs 让它们退出悬停竞争：FindHoveredWindow 会跳过带 NoMouseInputs 的窗口。
    const bool interactive = (name != "subtitle" && name != "toast");
    // ImGui interactive widgets need a host window; the abstract draw commands still use
    // screen-space coordinates, so the host is transparent and has no visible layout role.
    ImGui::SetNextWindowPos({bounds.x, bounds.y}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({bounds.width, bounds.height}, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, {0, 0, 0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::Begin(("##FluxLuaSurface_" + name).c_str(), nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing |
        (surfaceInput && interactive ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoInputs));
    // The settings host is created after the player, which uses NoBringToFrontOnFocus.
    // Keep the modal above its dock, including after a window resize.
    if (name == "settings" && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    hostWindowBegun_ = true;
    // Use the host window draw list so interactive ImGui controls and FluxUI primitives share
    // one ordered layer. A foreground draw list would cover InputText regardless of submit order.
    drawList_ = ImGui::GetWindowDrawList();
    drawList_->PushClipRect({bounds.x, bounds.y}, {bounds.x + bounds.width, bounds.y + bounds.height}, true);
}

void ImGuiBackend::submit(const DrawCommand& cmd) {
    if (!drawList_) return;
    const ImVec2 min(cmd.bounds.x, cmd.bounds.y);
    const ImVec2 max(cmd.bounds.x + cmd.bounds.width, cmd.bounds.y + cmd.bounds.height);
    if (currentSurfaceInputEnabled_ && !cmd.tooltip.empty() && ImGui::IsWindowHovered() &&
        !ImGui::IsMouseDown(0) && GImGui->MouseStationaryTimer >= ImGui::GetStyle().HoverDelayShort) {
        const float tipWidth = ImGui::CalcTextSize(cmd.tooltip.c_str()).x + 20.f;
        const float x = std::max(4.f, std::min(min.x + (cmd.bounds.width - tipWidth) * .5f,
                                              ImGui::GetIO().DisplaySize.x - tipWidth - 4.f));
        ImGui::SetNextWindowPos({x, min.y - 6.f}, ImGuiCond_Always, {0, 1});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {9.f, 5.f});
        ImGui::SetTooltip("%s", cmd.tooltip.c_str());
        ImGui::PopStyleVar();
    }
    switch (cmd.type) {
        case DrawType::RectFilled:
            drawList_->AddRectFilled(min, max, colorOf(cmd.color), cmd.radius);
            break;
        case DrawType::RectOutline:
            drawList_->AddRect(min, max, colorOf(cmd.color), cmd.radius, 0, cmd.thickness);
            break;
        case DrawType::Panel: {
            const float cutLeft = std::min({cmd.cutLeft > 0.0f ? cmd.cutLeft : static_cast<float>(cmd.value),
                                             cmd.bounds.width * 0.5f});
            const float cutRight = std::min({cmd.cutRight > 0.0f ? cmd.cutRight : static_cast<float>(cmd.value),
                                              cmd.bounds.width * 0.5f});
            const float cutY = std::min({cmd.cutY > 0.0f ? cmd.cutY : static_cast<float>(cmd.value),
                                          cmd.bounds.height * 0.5f});
            const ImVec2 points[8] = {
                {min.x + cutLeft, min.y}, {max.x - cutRight, min.y},
                {max.x, min.y + cutY}, {max.x, max.y - cutY},
                {max.x - cutRight, max.y}, {min.x + cutLeft, max.y},
                {min.x, max.y - cutY}, {min.x, min.y + cutY}
            };
            if (cmd.fill) drawList_->AddConvexPolyFilled(points, 8, colorOf(cmd.color2));
            for (int i = 0; i < 8; ++i) {
                drawList_->AddLine(points[i], points[(i + 1) % 8], colorOf(cmd.color), cmd.thickness);
            }
            break;
        }
        case DrawType::GradientPanel: {
            const float cutLeft = std::min({cmd.cutLeft > 0.0f ? cmd.cutLeft : static_cast<float>(cmd.value),
                                             cmd.bounds.width * 0.5f});
            const float cutRight = std::min({cmd.cutRight > 0.0f ? cmd.cutRight : static_cast<float>(cmd.value),
                                              cmd.bounds.width * 0.5f});
            const float cutY = std::min({cmd.cutY > 0.0f ? cmd.cutY : static_cast<float>(cmd.value),
                                          cmd.bounds.height * 0.5f});
            const ImVec2 points[8] = {
                {min.x + cutLeft, min.y}, {max.x - cutRight, min.y},
                {max.x, min.y + cutY}, {max.x, max.y - cutY},
                {max.x - cutRight, max.y}, {min.x + cutLeft, max.y},
                {min.x, max.y - cutY}, {min.x, min.y + cutY}
            };
            if (cmd.fill) drawList_->AddConvexPolyFilled(points, 8, colorOf(cmd.color2));
            const float width = std::max(1.0f, cmd.bounds.width);
            for (int i = 0; i < 8; ++i) {
                const ImVec2 p0 = points[i];
                const ImVec2 p1 = points[(i + 1) % 8];
                drawGradientSegment(drawList_, p0, p1, cmd.gradient, cmd.thickness,
                                    cmd.glow, cmd.phase,
                                    (p0.x - min.x) / width, (p1.x - min.x) / width);
            }
            break;
        }
        case DrawType::Line:
            drawList_->AddLine(min, {cmd.lineEnd.x, cmd.lineEnd.y}, colorOf(cmd.color), cmd.thickness);
            break;
        case DrawType::GradientLine:
            drawGradientSegment(drawList_, min, {cmd.lineEnd.x, cmd.lineEnd.y}, cmd.gradient,
                                cmd.thickness, cmd.glow, cmd.phase,
                                cmd.gradientStart, cmd.gradientEnd);
            break;
        case DrawType::Text: {
            ImFont* font = cmd.fontRole == "mono" && monoFont_ ? monoFont_ :
                           (cmd.fontRole == "display" && displayFont_ ? displayFont_ : bodyFont_);
            if (subtitleFont_ && (cmd.fontRole == "subtitle" ||
                (currentSurface_ == "subtitle" && cmd.fontRole == "body")))
                font = subtitleFont_;
            if (!font) font = ImGui::GetFont();
            const float size = cmd.fontSize > 0.0f ? cmd.fontSize : font->FontSize;
            font = fontForText(font, bodyFont_, cmd.text);
            const ImVec2 textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, cmd.text.c_str());
            const float textX = cmd.textAlign == "left" ? cmd.bounds.x :
                                (cmd.textAlign == "right" ? cmd.bounds.x + cmd.bounds.width - textSize.x :
                                 cmd.bounds.x + std::max(0.0f, (cmd.bounds.width - textSize.x) * 0.5f));
            const float textY = cmd.baseline
                ? cmd.bounds.y + *cmd.baseline - font->Ascent * size / font->FontSize
                : cmd.bounds.y + std::max(0.0f, (cmd.bounds.height - textSize.y) * 0.5f);
            const ImVec2 pos(textX, textY);
            if (cmd.wrap) {
                drawList_->PushClipRect(min, max, true);
                drawList_->AddText(font, size, {min.x, min.y}, colorOf(cmd.color),
                    cmd.text.c_str(), nullptr, std::max(1.0f, cmd.bounds.width));
                drawList_->PopClipRect();
            } else if (cmd.ellipsis && textSize.x > cmd.bounds.width) {
                const float ellipsisWidth = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "...").x;
                const float textWidth = std::max(1.0f, cmd.bounds.width - ellipsisWidth);
                const char* textEnd = nullptr;
                font->CalcTextSizeA(size, textWidth, 0.0f,
                                    cmd.text.c_str(), nullptr, &textEnd);
                if (textEnd && *textEnd != '\0') {
                    const ImVec2 clipMax(cmd.bounds.x + cmd.bounds.width,
                                         cmd.bounds.y + cmd.bounds.height);
                    drawList_->PushClipRect(min, clipMax, true);
                    drawList_->AddText(font, size, pos, colorOf(cmd.color), cmd.text.c_str(), textEnd);
                    const float ellipsisX = cmd.bounds.x + cmd.bounds.width - ellipsisWidth;
                    drawList_->AddText(font, size, {ellipsisX, pos.y}, colorOf(cmd.color), "...");
                    drawList_->PopClipRect();
                } else {
                    drawList_->AddText(font, size, pos, colorOf(cmd.color), cmd.text.c_str());
                }
            } else {
                drawList_->AddText(font, size, pos, colorOf(cmd.color), cmd.text.c_str());
            }
            // Do not register an input widget over the label: that would steal
            // normal button clicks. Right click opens a selectable read-only copy.
            const auto clipMin = drawList_->GetClipRectMin();
            const auto clipMax = drawList_->GetClipRectMax();
            const ImVec2 hitMin(std::max(min.x, clipMin.x), std::max(min.y, clipMin.y));
            const ImVec2 hitMax(std::min(max.x, clipMax.x), std::min(max.y, clipMax.y));
            if (currentSurfaceInputEnabled_ && !cmd.text.empty() &&
                (ImGui::IsWindowHovered() || currentSurface_ == "subtitle") &&
                ImGui::IsMouseHoveringRect(hitMin, hitMax, false) &&
                ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                copyBuffer_.assign(cmd.text.begin(), cmd.text.end());
                copyBuffer_.push_back('\0');
                copySurface_ = currentSurface_;
                openCopyPopup_ = true;
            }
            break;
        }
        case DrawType::Input: {
            ScopedWidgetMetrics metrics(cmd);
            ImGui::SetCursorScreenPos(min);
            ImGui::SetNextItemWidth(cmd.bounds.width);
            const ImU32 frameColor = colorOf(cmd.color2);
            const ImU32 borderColor = colorOf(cmd.borderColor);
            drawList_->AddRectFilled(min, max, frameColor, cmd.radius);
            drawList_->AddRect(min, max, borderColor, cmd.radius, 0, 1.5f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, cmd.radius);
            const ImVec2 inputPos = {min.x, min.y};
            ImGui::SetCursorScreenPos(inputPos);
            // 缓冲区由后端持有，但值可能被别处改写（如 Browse 目录选择框直接写 Config，
            // 皮肤下帧下发新值）。仅当「该输入框没有被聚焦编辑」且外部值确实变了时才同步，
            // 否则会打断正在输入的用户并把光标顶到末尾。
            // 用 setInputBuffer 在绘制前后更新 editingInputId_（ImGui 的 ActiveID 属内部 API）。
            std::string& buffer = inputBuffers_[cmd.id];
            if (editingInputId_ != cmd.id) {
                const auto synced = lastSyncedBuffers_.find(cmd.id);
                const bool externalChanged = (synced == lastSyncedBuffers_.end())
                                             ? (buffer != cmd.text)
                                             : (synced->second != cmd.text);
                if (externalChanged) {
                    buffer = cmd.text;                       // 允许清空（用户清掉了路径）
                    lastSyncedBuffers_[cmd.id] = cmd.text;
                }
            }
            buffer.resize(1024, '\0');
            if (ImGui::InputTextWithHint(("##flux_input_" + cmd.id).c_str(), cmd.placeholder.c_str(),
                                         buffer.data(), buffer.size())) {
                buffer.resize(std::strlen(buffer.c_str()));
                lastSyncedBuffers_[cmd.id] = buffer;   // 用户输入即新的基线
                BackendEvent event;
                event.type = BackendEvent::Type::InputChanged;
                event.id = cmd.id;
                event.action = cmd.action;
                event.text = buffer;
                events_.push_back(std::move(event));
            } else {
                buffer.resize(std::strlen(buffer.c_str()));
            }
            // 记录本帧哪个输入框处于编辑态，供下一帧判断是否接受外部新值
            editingInputId_ = ImGui::IsItemActive() ? cmd.id : std::string();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            break;
        }
        case DrawType::Slider: {
            ImGui::SetCursorScreenPos(min);
            ImGui::SetNextItemWidth(cmd.bounds.width);
            const bool seek = currentSurface_ == "player" && cmd.id == "playerSeek" && cmd.action.empty();
            bool edited = false;
            float value = static_cast<float>(cmd.value);
            if (cmd.invisible) {
                ImGui::InvisibleButton(("##flux_slider_" + cmd.id).c_str(),
                                       {std::max(1.0f, cmd.bounds.width), std::max(1.0f, cmd.bounds.height)});
            } else {
                edited = ImGui::SliderFloat(("##flux_slider_" + cmd.id).c_str(), &value,
                    static_cast<float>(cmd.minimum), static_cast<float>(cmd.maximum), "%.3f",
                    seek ? ImGuiSliderFlags_NoInput : ImGuiSliderFlags_None);
            }
            const bool held = ImGui::IsItemActive() && ImGui::IsMouseDown(0);
            const bool released = seek && ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(0);
            const bool hover = currentSurfaceInputEnabled_ && seek && !held && !released && !ImGui::IsMouseDown(0) && ImGui::IsItemHovered();
            if (hover || edited || ((seek || cmd.invisible) && held) || released) {
                BackendEvent event;
                event.type = BackendEvent::Type::SliderChanged;
                event.id = cmd.id;
                event.action = hover ? "hoverSeek" : (seek && held ? "previewSeek" : cmd.action);
                event.number = value;
                if ((cmd.invisible || seek) && (held || released || hover)) {
                    const auto mouse = ImGui::GetIO().MousePos;
                    const double ratio = cmd.vertical
                        ? 1.0 - (mouse.y - min.y) / std::max(1.0f, cmd.bounds.height)
                        : (mouse.x - min.x) / std::max(1.0f, cmd.bounds.width);
                    event.number = cmd.minimum + std::clamp(ratio, 0.0, 1.0) * (cmd.maximum - cmd.minimum);
                }
                events_.push_back(std::move(event));
            }
            break;
        }
        case DrawType::Checkbox: {
            ScopedWidgetMetrics metrics(cmd, true);
            ImGui::SetCursorScreenPos(min);
            bool checked = cmd.checked;
            if (ImGui::Checkbox((cmd.text + "##flux_checkbox_" + cmd.id).c_str(), &checked)) {
                BackendEvent event;
                event.type = BackendEvent::Type::CheckboxChanged;
                event.id = cmd.id;
                event.action = cmd.action;
                event.checked = checked;
                events_.push_back(std::move(event));
            }
            break;
        }
        case DrawType::Combo: {
            ScopedWidgetMetrics metrics(cmd);
            ImGui::SetCursorScreenPos(min);
            ImGui::SetNextItemWidth(std::max(1.0f, cmd.bounds.width));
            // 预览字符串取自 options 里与 value 匹配的那一项，找不到就用 value 原文
            std::string preview = cmd.text;
            for (size_t i = 0; i < cmd.comboValues.size(); ++i) {
                if (cmd.comboValues[i] == cmd.text && i < cmd.comboLabels.size()) {
                    preview = cmd.comboLabels[i];
                    break;
                }
            }
            const ImU32 frameColor = colorOf(cmd.color2);
            const ImU32 borderColor = colorOf(cmd.borderColor);
            drawList_->AddRectFilled(min, max, frameColor, cmd.radius);
            drawList_->AddRect(min, max, borderColor, cmd.radius, 0, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(resolveColor(skinForCommands(), cmd.textRole)));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, cmd.radius);
            const std::string id = "##flux_combo_" + cmd.id;
            if (cmd.chevron) {
                ImGui::PushStyleColor(ImGuiCol_PopupBg, frameColor);
                ImGui::PushStyleColor(ImGuiCol_Header, scaledAlpha(cmd.color, 0.24f));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, scaledAlpha(cmd.color, 0.16f));
                ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, scaledAlpha(cmd.color, 0.08f));
                ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, cmd.radius);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9, 7));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 10));
            }
            const bool opened = ImGui::BeginCombo(id.c_str(), cmd.chevron ? "" : preview.c_str(),
                cmd.chevron ? ImGuiComboFlags_NoArrowButton : 0);
            if (opened) {
                for (size_t i = 0; i < cmd.comboValues.size(); ++i) {
                    const bool selected = (cmd.comboValues[i] == cmd.text);
                    const std::string& label = i < cmd.comboLabels.size() ? cmd.comboLabels[i]
                                                                          : cmd.comboValues[i];
                    if (ImGui::Selectable((label + "##" + std::to_string(i)).c_str(), selected)) {
                        BackendEvent event;
                        event.type = BackendEvent::Type::ComboChanged;
                        event.id = cmd.id;
                        event.action = cmd.action;
                        event.text = cmd.comboValues[i];
                        event.number = static_cast<double>(i);
                        events_.push_back(std::move(event));
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (cmd.chevron) {
                ImGui::PopStyleVar(3);
                ImGui::PopStyleColor(4);
                const float mid = (min.y + max.y) * .5f;
                drawList_->PushClipRect(min, {max.x-30, max.y}, true);
                drawList_->AddText({min.x+10, mid-ImGui::GetFontSize()*.5f}, ImGui::GetColorU32(ImGuiCol_Text),
                                   preview.c_str());
                drawList_->PopClipRect();
                const float dy = opened ? -2.f : 2.f;
                const ImVec2 chevron[] = {{max.x-22,mid-dy}, {max.x-17,mid+dy}, {max.x-12,mid-dy}};
                drawList_->AddPolyline(chevron, 3, colorOf(cmd.color), 0, 1.8f);
                if (opened || ImGui::IsItemHovered())
                    drawList_->AddRect(min, max, colorOf(cmd.color), cmd.radius, 0, 1.2f);
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            break;
        }
        case DrawType::NumberInput: {
            ScopedWidgetMetrics metrics(cmd);
            ImGui::SetCursorScreenPos(min);
            ImGui::SetNextItemWidth(std::max(1.0f, cmd.bounds.width));
            const ImU32 frameColor = colorOf(cmd.color2);
            const ImU32 borderColor = colorOf(cmd.borderColor);
            drawList_->AddRectFilled(min, max, frameColor, cmd.radius);
            drawList_->AddRect(min, max, borderColor, cmd.radius, 0, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(resolveColor(skinForCommands(), cmd.textRole)));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, cmd.radius);
            int value = static_cast<int>(std::llround(cmd.number));
            const int lo = static_cast<int>(cmd.numberMin);
            const int hi = static_cast<int>(cmd.numberMax);
            // step 传 0：InputScalar 走 p_step == NULL 的分支，只画一个输入框，
            // 不生成 -/+ 步进按钮（按钮是 ImGui 在 step > 0 时自己加的）。
            // 提交时机取「失焦 / 回车」而非「值变了」：InputText 在编辑期间每敲一个键
            // 都返回 true，若照它提交，输入 9999 会把 9 / 99 / 999 逐个写进配置并落盘，
            // 中断在半途就永久留下一个残值（tcpLogPort 里那个 1 就是这么来的）。
            ImGui::InputInt(("##flux_number_" + cmd.id).c_str(), &value, 0, 0);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                value = std::clamp(value, lo, hi);
                BackendEvent event;
                event.type = BackendEvent::Type::NumberChanged;
                event.id = cmd.id;
                event.action = cmd.action;
                event.number = static_cast<double>(value);
                events_.push_back(std::move(event));
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            break;
        }
        case DrawType::SelectableList: {
            // 列表背景 + 逐项命中由 Lua 侧的 activateAt 完成，这里只负责外观
            drawList_->AddRectFilled(min, max, colorOf(cmd.color2), cmd.radius);
            drawList_->AddRect(min, max, colorOf(cmd.color), cmd.radius, 0, 1.0f);
            const float itemH = std::max(1.0f, cmd.itemHeight);
            for (size_t i = 0; i < cmd.comboValues.size(); ++i) {
                const float top = min.y + itemH * static_cast<float>(i);
                if (top > max.y) break;
                const bool active = (cmd.comboValues[i] == cmd.text);
                if (active) {
                    const ImU32 bg = scaledAlpha(resolveColor(skinForCommands(), cmd.selectedRole), 0.22f);
                    drawList_->AddRectFilled({min.x + 2.0f, top + 1.0f},
                                             {max.x - 2.0f, top + itemH - 1.0f}, bg, cmd.radius * 0.6f);
                }
                const float fontSize = cmd.fontSize > 0.0f ? cmd.fontSize : ImGui::GetFontSize();
                const std::string& label = i < cmd.comboLabels.size() ? cmd.comboLabels[i]
                                                                      : cmd.comboValues[i];
                const ImU32 textColor = colorOf(resolveColor(
                    skinForCommands(), active ? cmd.selectedTextRole : cmd.textRole));
                const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
                drawList_->AddText(nullptr, fontSize,
                                   {min.x + 10.0f, top + (itemH - textSize.y) * 0.5f},
                                   textColor, label.c_str());
            }
            break;
        }
        case DrawType::Scroll: {
            // ImGui clipping applies to native widget hit tests as well as drawing.
            // 偏移量由 Lua 侧持有（皮肤知道自己的内容高，backend 不该猜），
            // 子控件坐标提交前已减掉偏移，所以这里只需裁剪。
            scrollNesting_++;
            scrollRectMin_ = {min.x, min.y};
            scrollRectMax_ = {max.x, max.y};
            ImGui::PushClipRect(min, max, true);
            clipDepth_++;
            break;
        }
        case DrawType::ScrollEnd: {
            if (clipDepth_ > 0) {
                ImGui::PopClipRect();
                --clipDepth_;
                --scrollNesting_;
            }
            break;
        }
        case DrawType::CircleDashed: {
            // Draw dashed circle using line segments (SVG stroke-dasharray="2 8" means 2px dash, 8px gap)
            const float radius = cmd.radius;
            const ImVec2 center(cmd.centerX, cmd.centerY);
            const float circumference = 2.0f * 3.14159265f * radius;
            const float dashPattern = cmd.dashOn + cmd.dashOff;
            const int numDashes = static_cast<int>(std::ceil(circumference / dashPattern));
            const float anglePerDash = 2.0f * 3.14159265f / numDashes;
            const float dashAngle = anglePerDash * (cmd.dashOn / dashPattern);

            for (int i = 0; i < numDashes; ++i) {
                const float startAngle = i * anglePerDash + cmd.phase;
                const float endAngle = startAngle + dashAngle;

                // Draw arc segment for this dash
                const int segmentsPerDash = std::max(2, static_cast<int>(dashAngle * radius / 2.0f));
                for (int j = 0; j < segmentsPerDash; ++j) {
                    const float a1 = startAngle + j * dashAngle / segmentsPerDash;
                    const float a2 = startAngle + (j + 1) * dashAngle / segmentsPerDash;
                    const ImVec2 p1(center.x + std::cos(a1) * radius,
                                    center.y + std::sin(a1) * radius);
                    const ImVec2 p2(center.x + std::cos(a2) * radius,
                                    center.y + std::sin(a2) * radius);
                    if (cmd.glow > 0.0f) {
                        drawList_->AddLine(p1, p2, scaledAlpha(cmd.color, 0.12f * cmd.glow),
                                           cmd.thickness + 6.0f * cmd.glow);
                    }
                    drawList_->AddLine(p1, p2, colorOf(cmd.color), cmd.thickness);
                }
            }
            break;
        }
        case DrawType::PlaybackTool:
            if (cmd.icon == PlaybackIcon::Danmaku)
                drawDanmakuIcon(*drawList_, cmd, bodyFont_ ? bodyFont_ : ImGui::GetFont());
            else
                drawPlaybackTool(*drawList_, cmd);
            break;
        case DrawType::GearIcon: {
            // Draw gear icon matching SVG path from mockup_home.svg line 153
            // The SVG path creates a 12-tooth gear centered at (425, 560.5)
            const ImVec2 center(cmd.centerX, cmd.centerY);
            const float size = cmd.radius * 2.0f;

            // Analyze the SVG: it's a 12-pointed star with alternating inner/outer points
            // Outer radius ~16px, inner radius ~8px at size=38
            const int numTeeth = 12;
            const float outerRadius = size * 0.42f;  // 16/38 = 0.42
            const float innerRadius = size * 0.26f;  // 10/38 = 0.26
            const float angleStep = 2.0f * 3.14159265f / numTeeth;

            // Build gear shape as alternating outer/inner points
            std::vector<ImVec2> gearPoints;
            gearPoints.reserve(numTeeth * 2);

            for (int i = 0; i < numTeeth; ++i) {
                const float angle = i * angleStep - 3.14159265f / 2.0f;  // Start from top

                // Outer point (tooth tip)
                gearPoints.push_back(ImVec2(
                    center.x + std::cos(angle) * outerRadius,
                    center.y + std::sin(angle) * outerRadius
                ));

                // Inner point (valley between teeth)
                const float innerAngle = angle + angleStep * 0.5f;
                gearPoints.push_back(ImVec2(
                    center.x + std::cos(innerAngle) * innerRadius,
                    center.y + std::sin(innerAngle) * innerRadius
                ));
            }

            // Draw filled gear shape
            drawList_->AddPolyline(gearPoints.data(), static_cast<int>(gearPoints.size()),
                                  colorOf(cmd.color), ImDrawFlags_Closed, 0.0f);
            drawList_->AddConvexPolyFilled(gearPoints.data(), static_cast<int>(gearPoints.size()),
                                          colorOf(cmd.color));

            // Draw center hole (r=8 in SVG)
            const float holeRadius = size * 0.21f;
            drawList_->AddCircleFilled(center, holeRadius, colorOf(cmd.color2), 32);

            // Draw inner dot (r=3.4 in SVG)
            const float innerDotRadius = size * 0.089f;
            drawList_->AddCircleFilled(center, innerDotRadius, colorOf(cmd.color), 16);
            break;
        }
        case DrawType::Image: {
            // Load and draw image
            void* textureId = loadTexture(cmd.imagePath);
            if (textureId) {
                const ImVec2 pMin(cmd.bounds.x, cmd.bounds.y);
                const ImVec2 pMax(cmd.bounds.x + cmd.bounds.width, cmd.bounds.y + cmd.bounds.height);
                const ImVec4 tintCol(cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a);
                drawList_->AddImageRounded(textureId, pMin, pMax, ImVec2(0, 0), ImVec2(1, 1),
                                           ImGui::GetColorU32(tintCol), cmd.radius);
            }
            break;
        }
        case DrawType::RectGradient: {
            // Draw gradient rectangle (top to bottom)
            const ImVec2 pMin(cmd.bounds.x, cmd.bounds.y);
            const ImVec2 pMax(cmd.bounds.x + cmd.bounds.width, cmd.bounds.y + cmd.bounds.height);
            const ImU32 colTop = colorOf(cmd.colorTop);
            const ImU32 colBottom = colorOf(cmd.colorBottom);

            if (cmd.radius > 0.0f) {
                // Shade a single rounded mesh. Separate bands lose corner radii and leave seams.
                const int first = drawList_->VtxBuffer.Size;
                drawList_->AddRectFilled(pMin, pMax, IM_COL32_WHITE, cmd.radius);
                const float span = std::max(.01f, cmd.horizontal ? pMax.x - pMin.x : pMax.y - pMin.y);
                for (int i = first; i < drawList_->VtxBuffer.Size; ++i) {
                    auto& v = drawList_->VtxBuffer[i];
                    const float d = cmd.horizontal ? v.pos.x - pMin.x : v.pos.y - pMin.y;
                    auto color = mixColor(cmd.colorTop, cmd.colorBottom, std::clamp(d / span, 0.f, 1.f));
                    color.a *= (v.col >> IM_COL32_A_SHIFT) / 255.f;
                    v.col = ImGui::GetColorU32({color.r, color.g, color.b, color.a});
                }
            } else if (cmd.horizontal) {
                drawList_->AddRectFilledMultiColor(pMin, pMax, colTop, colBottom, colBottom, colTop);
            } else {
                drawList_->AddRectFilledMultiColor(pMin, pMax, colTop, colTop, colBottom, colBottom);
            }
            break;
        }
        case DrawType::RadialGradient: {
            // Draw radial gradient using multiple circles (matching dev branch implementation)
            const float w = cmd.bounds.width;
            const float h = cmd.bounds.height;
            const ImVec2 center(cmd.bounds.x + w * cmd.cx, cmd.bounds.y + h * cmd.cy);
            const float maxR = std::sqrt(w * w + h * h) * cmd.radiusRatio;

            // Multi-layer circle fill to simulate radial gradient (outer to inner, dark to light)
            const int layers = 16;
            for (int i = layers; i > 0; --i) {
                float t = static_cast<float>(i) / static_cast<float>(layers);
                float r = maxR * t;

                // Three-stop gradient: outer -> middle -> center
                ImU32 col;
                if (t > cmd.middleStop) {
                    // outer to middle
                    float local = (t - cmd.middleStop) / (1.0f - cmd.middleStop);
                    col = ImGui::GetColorU32(ImVec4(
                        cmd.colorMiddle.r * (1.0f - local) + cmd.colorOuter.r * local,
                        cmd.colorMiddle.g * (1.0f - local) + cmd.colorOuter.g * local,
                        cmd.colorMiddle.b * (1.0f - local) + cmd.colorOuter.b * local,
                        cmd.colorMiddle.a * (1.0f - local) + cmd.colorOuter.a * local
                    ));
                } else {
                    // center to middle
                    float local = t / cmd.middleStop;
                    col = ImGui::GetColorU32(ImVec4(
                        cmd.colorCenter.r * (1.0f - local) + cmd.colorMiddle.r * local,
                        cmd.colorCenter.g * (1.0f - local) + cmd.colorMiddle.g * local,
                        cmd.colorCenter.b * (1.0f - local) + cmd.colorMiddle.b * local,
                        cmd.colorCenter.a * (1.0f - local) + cmd.colorMiddle.a * local
                    ));
                }
                drawList_->AddCircleFilled(center, r, col, 64);
            }
            break;
        }
    }
}

InputSnapshot ImGuiBackend::input(const std::string& surface) const {
    const ImGuiIO& io = ImGui::GetIO();
    // 与 beginSurface 用同一条判据：目标 surface 未被禁用，且指针确实落在宿主窗口内。
    // surface 显式传入时按它判断——调用方可能在 beginSurface() 之前就要取输入。
    const std::string& which = surface.empty() ? currentSurface_ : surface;
    const auto disabled = disabledSurfaces_.find(which);
    const bool surfaceInput = inputEnabled_ &&
        (disabled == disabledSurfaces_.end() || !disabled->second);
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const bool acceptsMouse = surfaceInput && !popupOpen && (!hostWindowBegun_ || ImGui::IsWindowHovered());
    return {{io.MousePos.x, io.MousePos.y}, acceptsMouse && io.MouseDown[0],
            acceptsMouse && ImGui::IsMouseClicked(0), acceptsMouse ? io.MouseWheel : 0.0f};
}

std::vector<BackendEvent> ImGuiBackend::takeEvents() {
    std::vector<BackendEvent> out;
    out.swap(events_);
    return out;
}

void ImGuiBackend::endSurface() {
    if (copySurface_ == currentSurface_) {
        if (openCopyPopup_) {
            ImGui::OpenPopup("Select / copy text");
            openCopyPopup_ = false;
        }
        if (ImGui::BeginPopup("Select / copy text")) {
            ImGui::TextUnformatted("Select text, then Ctrl+C / Cmd+C");
            const float width = std::min(640.0f, ImGui::GetIO().DisplaySize.x * .8f);
            ImGui::InputTextMultiline("##copy_text", copyBuffer_.data(), copyBuffer_.size(),
                {width, 150}, ImGuiInputTextFlags_ReadOnly);
            if (ImGui::Button("Copy all")) {
                ImGui::SetClipboardText(copyBuffer_.data());
                ImGui::CloseCurrentPopup();
            }
            const std::string value(copyBuffer_.data());
            auto url = value.find("https://");
            if (url == std::string::npos) url = value.find("http://");
            if (url != std::string::npos) {
                ImGui::SameLine();
                if (ImGui::Button("Copy link")) {
                    const auto end = value.find_first_of(" \r\n\t<>\"", url);
                    ImGui::SetClipboardText(value.substr(url, end == std::string::npos ? end : end - url).c_str());
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    }
    // 弹出 Scroll 压入的裁剪矩形（Lua 侧可能在一次渲染里开多个滚动区）
    while (clipDepth_ > 0) {
        ImGui::PopClipRect();
        --clipDepth_;
    }
    scrollNesting_ = 0;
    if (drawList_) drawList_->PopClipRect();
    drawList_ = nullptr;
    if (hostWindowBegun_) ImGui::End();
    hostWindowBegun_ = false;
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

ImGuiBackend::~ImGuiBackend() {
    // HomeScreen is recreated after each playback. Borrowed video textures are owned elsewhere.
    for (const auto& item : textureCache_) {
        const GLuint texture = static_cast<GLuint>(reinterpret_cast<uintptr_t>(item.second));
        if (texture) glDeleteTextures(1, &texture);
    }
}

void* ImGuiBackend::loadTexture(const std::string& path) {
    auto borrowed = borrowedTextures_.find(path);
    if (borrowed != borrowedTextures_.end()) return borrowed->second;
    if (path.compare(0, 8, "texture:") == 0) return nullptr;
    // Check cache first
    auto it = textureCache_.find(path);
    if (it != textureCache_.end()) {
        return it->second;
    }

    // Load image using stb_image
    int width, height, channels;
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &channels, 4);  // Force RGBA
    if (!data) {
        return nullptr;
    }

    // Create OpenGL texture
    GLuint textureId;
    glGenTextures(1, &textureId);
    glBindTexture(GL_TEXTURE_2D, textureId);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);

    stbi_image_free(data);

    // Cache and return
    void* texturePtr = reinterpret_cast<void*>(static_cast<intptr_t>(textureId));
    textureCache_[path] = texturePtr;
    return texturePtr;
}

} // namespace FluxPlayer::FluxUI
