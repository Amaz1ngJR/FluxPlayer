/**
 * @file UiContext.cpp
 * @brief 共享 UI 上下文：拥有 GLFW 窗口 + ImGui 上下文 + 字体 atlas
 *
 * 字体加载策略：UiContext::init() 中一次性注册全部字体，确保
 * ImGui_ImplOpenGL3_Init 上传 atlas 时所有 glyph 都已就位。
 */

#include "FluxPlayer/ui/UiContext.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/ui/SkinRenderer.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/Config.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>

// 定位可执行文件所在目录所需的平台头（仅 .cpp 引入，符合头文件最小暴露约定）
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <climits>
#else
#include <unistd.h>
#include <climits>
#endif

namespace FluxPlayer {

namespace {
// 返回可执行文件所在目录（不含末尾分隔符）。
// 标题字体随构建拷贝到 exe 同级 fonts/，从 Finder/快捷方式启动时工作目录
// 不一定是 exe 目录（macOS bundle 启动时为 "/"），故必须按 exe 路径解析而非 CWD。
// 与 GLRenderer 定位 shaders 的策略保持一致。
std::string getExeDir() {
#ifdef _WIN32
    wchar_t buf[32768];
    const DWORD length = GetModuleFileNameW(nullptr, buf, 32768);
    if (length == 0 || length >= 32768) return ".";
    const std::wstring path(buf, length);
    const auto end = path.find_last_of(L"\\/");
    if (end == std::wstring::npos) return ".";
    const auto dir = path.substr(0, end);
    const int size = WideCharToMultiByte(CP_UTF8, 0, dir.data(), static_cast<int>(dir.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return ".";
    std::string utf8(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, dir.data(), static_cast<int>(dir.size()),
                        &utf8[0], size, nullptr, nullptr);
    return utf8;
#elif defined(__APPLE__)
    char buf[PATH_MAX];
    uint32_t size = PATH_MAX;
    if (_NSGetExecutablePath(buf, &size) != 0) return ".";
    std::string p(buf);
    return p.substr(0, p.find_last_of('/'));
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, PATH_MAX);
    if (n <= 0) return ".";
    std::string p(buf, n);
    return p.substr(0, p.find_last_of('/'));
#endif
}

// Readability probe uses the same UTF-8 path handling as AddFontFromFileTTF.
bool fontFileExists(const std::string& path) {
    if (auto file = ImFileOpen(path.c_str(), "rb")) {
        ImFileClose(file);
        return true;
    }
    return false;
}

struct CjkFontSource {
    std::string path;
    int face = 0;
};

CjkFontSource findCjkFont(const std::string& fontDir) {
    const CjkFontSource candidates[] = {
        {fontDir + "/NotoSansCJKsc-Regular.otf"},
#if defined(__APPLE__)
        {"/System/Library/Fonts/PingFang.ttc"},
        {"/System/Library/Fonts/STHeiti Medium.ttc"},
        {"/System/Library/Fonts/Hiragino Sans GB.ttc"},
#elif defined(_WIN32)
        {"C:/Windows/Fonts/msyh.ttc"},
        {"C:/Windows/Fonts/msyh.ttf"},
        {"C:/Windows/Fonts/simhei.ttf"},
#else
        // The multi-region Noto collection orders its faces JP, KR, SC, TC, HK.
        {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 2},
        {"/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc", 2},
        {"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", 2},
        {"/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", 2},
        {"/usr/share/fonts/truetype/wqy/wqy-microhei.ttc"},
        {"/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"},
#endif
    };
    for (const auto& candidate : candidates) {
        if (fontFileExists(candidate.path)) return candidate;
    }
    return {};
}

// ImGui borrows glyph ranges for the lifetime of the atlas. Include the BMP
// unified ideographs, Extension A, compatibility ideographs and punctuation.
constexpr ImWchar kWideRanges[] = {
    0x0020, 0x024F, // Latin and extensions
    0x0370, 0x03FF, // Greek
    0x0600, 0x06FF, // Arabic
    0x2000, 0x206F, // General punctuation
    0x20A0, 0x22FF, // Currency, letterlike symbols, arrows and math
    0x25A0, 0x26FF, // Geometric and miscellaneous symbols
    0x2E80, 0x2FFF, // CJK radicals and ideographic description characters
    0x3000, 0x312F, // CJK punctuation, kana and bopomofo
    0x31A0, 0x33FF, // Bopomofo extensions, strokes and enclosed CJK forms
    0x3400, 0x4DBF, // CJK Unified Ideographs Extension A
    0x4E00, 0x9FFF, // CJK Unified Ideographs
    0xF900, 0xFAFF, // CJK Compatibility Ideographs
    0xFE10, 0xFE1F, // Vertical punctuation
    0xFE30, 0xFE4F, // CJK compatibility forms
    0xFF00, 0xFFEF, // Halfwidth and fullwidth forms
    0x20000, 0x2FA1F, // Supplementary CJK glyphs provided by the font
    0,
};

ImFont* addCjkFont(ImFontAtlas& atlas, const CjkFontSource& source, float size,
                   const ImWchar* ranges, ImFont* destination = nullptr,
                   float rasterizerMultiply = 1.0f) {
    if (source.path.empty()) return nullptr;
    ImFontConfig config;
    config.FontNo = source.face;
    config.OversampleH = config.OversampleV = 1;
    config.PixelSnapH = true;
    config.MergeMode = destination != nullptr;
    config.DstFont = destination;
    config.RasterizerMultiply = rasterizerMultiply;
    return atlas.AddFontFromFileTTF(source.path.c_str(), size, &config, ranges);
}
} // anonymous namespace

UiContext::UiContext() = default;

UiContext::~UiContext() { destroy(); }

bool UiContext::init(int width, int height, const std::string& title) {
    if (initialized_) {
        LOG_WARN("UiContext already initialized");
        return true;
    }

    // 创建窗口（拥有所有权）
    window_ = std::make_unique<Window>(width, height, title);
    if (!window_->init(true)) {
        LOG_ERROR("UiContext: failed to create window");
        window_.reset();
        return false;
    }

    // ImGui 上下文
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // imgui.ini 落盘到平台缓存目录，避免污染安装目录
    static std::string imguiIniPath = Config::getAppDataDir() + "/imgui.ini";
    io.IniFilename = imguiIniPath.c_str();

    // 默认 dark 兜底（皮肤再覆盖一次）
    ImGui::StyleColorsDark();

    // 字体必须在 OpenGL3 后端 init 之前加载
    const auto fonts = loadFontRoles();
    defaultFont_ = fonts.body;
    titleFont_ = fonts.title;
    monoFont_ = fonts.mono;
    subtitleFont_ = fonts.subtitle;

    // GLFW 后端
    if (!ImGui_ImplGlfw_InitForOpenGL(window_->getGLFWWindow(), true)) {
        LOG_ERROR("UiContext: ImGui_ImplGlfw_InitForOpenGL failed");
        ImGui::DestroyContext();
        window_.reset();
        return false;
    }

    // OpenGL3 后端
    const char* glsl_version = "#version 330";
    if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
        LOG_ERROR("UiContext: ImGui_ImplOpenGL3_Init failed");
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        window_.reset();
        return false;
    }
    backendsInited_ = true;

    // 应用当前皮肤样式
    if (auto snap = SkinManager::instance().current()) {
        ApplyImGuiStyle(*snap);
    }

    initialized_ = true;
    LOG_INFO("UiContext initialized: " + std::to_string(width) + "x" + std::to_string(height));
    return true;
}

void UiContext::beginFrame() {
    // GLFW supplies logical display/mouse coordinates and the matching framebuffer scale.
    ImGui_ImplGlfw_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    const float density = (std::max)(1.0f, (std::max)(io.DisplayFramebufferScale.x,
                                                   io.DisplayFramebufferScale.y));
    bool rebuild = false;
    for (auto& config : io.Fonts->ConfigData) {
        // The wide sources contain tens of thousands of glyphs. Doubling their
        // rasterization density would quadruple atlas memory.
        const float fontDensity = config.GlyphRanges == kWideRanges ? 1.0f : density;
        if (std::fabs(config.RasterizerDensity - fontDensity) > 0.01f) {
            config.RasterizerDensity = fontDensity;
            rebuild = true;
        }
    }
    if (rebuild) {
        // Build in place: Clear() would delete fonts still borrowed by Lua backends/screens.
        // RasterizerDensity improves pixel resolution WITHOUT changing logical font metrics.
        ImGui_ImplOpenGL3_DestroyFontsTexture();
        io.Fonts->Build();
        ImGui_ImplOpenGL3_CreateFontsTexture();
        LOG_INFO("UI font rasterization density: " + std::to_string(density));
    }
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
}

void UiContext::destroy() {
    if (!initialized_) {
        // 容许部分初始化时清理：window_ 可能已创建
        if (window_) window_->destroy();
        window_.reset();
        return;
    }

    LOG_INFO("UiContext destroying...");
    if (backendsInited_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        backendsInited_ = false;
    }
    ImGui::DestroyContext();
    titleFont_ = defaultFont_ = subtitleFont_ = monoFont_ = nullptr;

    if (window_) window_->destroy();
    window_.reset();
    initialized_ = false;
}

bool UiContext::shouldClose() const {
    return !window_ || window_->shouldClose();
}

namespace {
ImFont* addMonoFont(ImFontAtlas& atlas, const std::string& fontDir, const CjkFontSource& cjk) {
    // Consolas is optional/licensed; never substitute the decorative title font.
    const std::string candidates[] = {
        fontDir + "/consola.ttf",
#if defined(_WIN32)
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/cour.ttf",
#elif defined(__APPLE__)
        "/Library/Fonts/Consolas.ttf",
        "/Library/Fonts/consola.ttf",
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
#else
        "/usr/share/fonts/truetype/msttcorefonts/Consolas.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation2/LiberationMono-Regular.ttf",
#endif
    };
    ImFont* font = nullptr;
    ImFontConfig monoConfig;
    monoConfig.RasterizerMultiply = 1.5f;
    monoConfig.PixelSnapH = true;
    for (const auto& path : candidates) {
        if (!fontFileExists(path)) continue;
        font = atlas.AddFontFromFileTTF(path.c_str(), 12.0f, &monoConfig);
        if (font) {
            LOG_INFO("UI mono font (Consolas preferred): " + path);
            break;
        }
    }
    if (!font) {
        monoConfig.SizePixels = 12.0f;
        font = atlas.AddFontDefault(&monoConfig);
        LOG_WARN("UI mono font: Consolas/system monospace unavailable; using built-in monospace");
    }
    // Preserve the Latin advances without rasterizing the full ideograph set a
    // third time. The body role provides the complete CJK set for text fallback.
    addCjkFont(atlas, cjk, 12.0f, atlas.GetGlyphRangesChineseSimplifiedCommon(),
               font, monoConfig.RasterizerMultiply);
    return font;
}
} // anonymous namespace

ImFont* UiContext::loadMonoFont() {
    const auto fontDir = getExeDir() + "/fonts";
    return addMonoFont(*ImGui::GetIO().Fonts, fontDir, findCjkFont(fontDir));
}

FontRoles UiContext::loadFontRoles() {
    ImGuiIO& io = ImGui::GetIO();
    ImFontAtlas& atlas = *io.Fonts;
    const auto fontDir = getExeDir() + "/fonts";
    const auto cjk = findCjkFont(fontDir);
    FontRoles roles;

    // Avoid rounding a large atlas up to the next power of two. On older GL
    // implementations prefer keeping one wide atlas copy (the body role).
    atlas.Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
    GLint maxTextureSize = 0;
    if (glGetIntegerv && glfwGetCurrentContext()) {
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    }
    if (maxTextureSize > 0 && maxTextureSize <= 4096) {
        atlas.TexDesiredWidth = maxTextureSize;
    }
    const auto* compactRanges = atlas.GetGlyphRangesChineseSimplifiedCommon();
    const auto* bodyRanges = maxTextureSize > 0 && maxTextureSize < 4096
        ? compactRanges : kWideRanges;
    const auto* subtitleRanges = maxTextureSize > 0 && maxTextureSize < 8192
        ? compactRanges : kWideRanges;
    if (bodyRanges != kWideRanges || subtitleRanges != kWideRanges) {
        LOG_WARN("UiContext: limiting CJK glyph ranges for GL texture size "
                 + std::to_string(maxTextureSize));
    }

    // Rasterize common UI glyphs at display density. The wide fallback keeps
    // the same logical metrics without duplicating the full CJK atlas at 2x.
    static ImVector<ImWchar> uiRanges;
    if (uiRanges.empty()) {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(compactRanges);
        builder.AddText(uiGlyphSample().c_str());
        builder.BuildRanges(&uiRanges);
    }
    roles.body = addCjkFont(atlas, cjk, 16.0f, uiRanges.Data, nullptr, 1.16f);
    if (roles.body && bodyRanges == kWideRanges) {
        addCjkFont(atlas, cjk, 16.0f, kWideRanges, roles.body);
    }
    if (roles.body) {
        LOG_INFO("UiContext CJK font: " + cjk.path);
    } else {
        roles.body = atlas.AddFontDefault();
        LOG_WARN("UiContext: no bundled or system CJK font; using built-in (CJK glyphs may be missing)");
    }
    io.FontDefault = roles.body;

    const auto titlePath = fontDir + "/ShareTechMono-Regular.ttf";
    if (fontFileExists(titlePath)) {
        roles.title = atlas.AddFontFromFileTTF(titlePath.c_str(), 36.0f);
    }
    if (!roles.title) {
        ImFontConfig cfg;
        cfg.SizePixels = 36.0f;
        roles.title = atlas.AddFontDefault(&cfg);
        LOG_WARN("UiContext: ShareTechMono missing (" + titlePath
                 + "); falling back to default for title");
    }

    const auto customSubtitlePath = Config::getInstance().get().subtitleFontPath;
    if (!customSubtitlePath.empty()) {
        if (fontFileExists(customSubtitlePath)) {
            roles.subtitle = addCjkFont(atlas, {customSubtitlePath}, 22.0f, subtitleRanges);
        } else {
            LOG_WARN("UiContext: custom subtitle font unavailable: " + customSubtitlePath);
        }
    }
    if (roles.subtitle) {
        // ImGui's merge leaves glyphs from the custom face intact, including Latin.
        if (customSubtitlePath != cjk.path || cjk.face != 0) {
            addCjkFont(atlas, cjk, 22.0f, subtitleRanges, roles.subtitle);
        }
    } else if (subtitleRanges != kWideRanges && bodyRanges == kWideRanges) {
        // Keep the full coverage without a second wide copy on small atlases.
        roles.subtitle = roles.body;
    } else {
        roles.subtitle = addCjkFont(atlas, cjk, 22.0f, subtitleRanges);
    }
#if defined(__APPLE__)
    if (roles.subtitle && roles.subtitle != roles.body) {
        const CjkFontSource arialUnicode = {"/Library/Fonts/Arial Unicode.ttf"};
        static constexpr ImWchar extraRanges[] = {
            0x0370, 0x03FF, 0x0600, 0x06FF, 0x2000, 0x22FF, 0x25A0, 0x26FF, 0,
        };
        if (fontFileExists(arialUnicode.path)) {
            addCjkFont(atlas, arialUnicode, 22.0f, extraRanges, roles.subtitle);
        }
    }
#endif
    if (!roles.subtitle) roles.subtitle = roles.body;
    roles.mono = addMonoFont(atlas, fontDir, cjk);
    return roles;
}

} // namespace FluxPlayer
