#pragma once

#include "FluxPlayer/ui/Controller.h"
#include "../../src/utils/WebPreviewSource.h"
#include "FluxPlayer/utils/BrowserCapture.h"

namespace FluxPlayer {

// Loopback-only, three two-second red/green/blue sections. Exercise the real
// decoder, controller and GL upload without moving the user's mouse.
struct PreviewRegressionAccess {
    static int run(const std::string& video, const std::string& audio) {
        const std::string loopback = "http://127.0.0.1:";
        if (video.rfind(loopback, 0) || (!audio.empty() && audio.rfind(loopback, 0))) return 64;
        if (!glfwInit()) return 3;
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        Window window(640, 360, "Web preview probe");
        if (!window.init()) return 3;
        Config::getInstance().set(&Config::Settings::proxyEnabled, false);
        const bool software = video.find("/software") != std::string::npos;
        const bool fallback = video.find("/fallback.mkv") != std::string::npos;
        Config::getInstance().set(&Config::Settings::hwaccel, !software);
        Player player;
        ExtractedStream source;
        source.videoUrl = video;
        source.audioUrl = audio;
        source.isDash = !audio.empty();
        source.duration = 6;
        source.originalUrl = "https://example.invalid/watch/fixture";
        source.headers = "Referer: " + source.originalUrl + "\r\nOrigin: https://example.invalid\r\n";
        source.httpCookies = browserCaptureCookies({{"127.0.0.1", false, "/", false, 0, "fixture", "ok"}}, video);
        player.setPreExtractedInfo(source.originalUrl, source);
        if (!player.open(source.originalUrl, &window)) return 2;
        glfwHideWindow(window.getGLFWWindow());
        player.setMute(true);
        Controller ui(player, window);
        int step = 0;
        const int order[] = {2, 0, 1, 2};
        const auto start = glfwGetTime();
        const bool slow = video.find("?delay") != std::string::npos;
        double requested = -1;
        bool interrupted = false;
        player.setRenderCallback([&] {
            if (step >= 4 || glfwGetTime() - start > 5.5) { player.quit(); return; }
            if (!player.getStats().videoFramePresented) return;
            if (slow && step == 0) {
                if (requested < 0 && ui.seekPreviewId_) requested = glfwGetTime();
                if (requested < 0 || glfwGetTime() - requested < 0.25) {
                    ui.seekDisplayProgress_ = 0.1;
                    ui.updateSeekPreview();
                    return;
                }
                interrupted = true;
                if (glfwGetTime() - requested > 1.75) { player.quit(); return; }
            }
            const int color = order[step];
            ui.seekDisplayProgress_ = (color * 2 + .5) / player.getDuration();
            ui.updateSeekPreview();
            if (ui.seekPreviewId_ || ui.seekPreviewTime_ < 0 || !ui.seekTexture_ || ui.seekPreviewRatio_ <= 0) return;
            std::vector<uint8_t> rgba(ui.seekTextureWidth_ * ui.seekTextureHeight_ * 4);
            GLint previous;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
            glBindTexture(GL_TEXTURE_2D, ui.seekTexture_);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            glBindTexture(GL_TEXTURE_2D, previous);
            const auto web = player.webPreviewSource();
            std::printf("WEB step=%d rgb=%d,%d,%d cache=%d index=%d fallback=%d\n", step,
                rgba[0], rgba[1], rgba[2], int(web && web->blocks), int(web && web->index), ui.seekPreviewFallback_);
            if ((software || fallback) && ui.seekPreviewFallback_ != fallback) { player.quit(); return; }
            if (!web || web->key != ui.seekPreviewSource_ || rgba[color] < 100 ||
                rgba[(color+1)%3] > 60 || rgba[(color+2)%3] > 60) { player.quit(); return; }
            if (++step == 4) player.quit();
        });
        if (!player.play()) return 4;
        player.run();
        ui.destroy();
        std::printf("PROBE web-preview steps=%d seeks=%u current=%.3f\n", step, Probe::used, player.getCurrentTime());
        return step == 4 && !Probe::used && (!slow || interrupted) ? 0 : 5;
    }
};
} // namespace FluxPlayer
