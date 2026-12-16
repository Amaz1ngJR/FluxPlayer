#pragma once

#include <cstdint>
#include <memory>

namespace FluxPlayer {
class Player;
struct PlayerStats;
class Window;
class GLRenderer;
class Controller;
class ToastManager;
class ScreenshotEffect;

// Main-thread adapter. A GUI window is borrowed; only the CLI window is owned.
class PlaybackHost {
public:
    explicit PlaybackHost(Player& player);
    ~PlaybackHost();
    static void run(Player& player);

private:
    friend class Player;
    void drive();
    bool initialize();
    bool initRenderer();
    void resetRenderer();
    bool ready() const { return renderer_ && window_; }
    void populateStats(PlayerStats& stats) const;
    void uploadCover(const uint8_t* pixels, int width, int height);
    void releaseWindow();
    void requestClose();
    void publishQualities();
    void takeScreenshot();
    int64_t renderVideoFrame(double& lastFrameTime);
    void notifyAudioUnavailable();
    void notifyRecordingStopped();
    void notifyRecordingOverload(const char* message);
    void notifyRecordingFailure(bool video);

    Player& player_;
    std::unique_ptr<Window> ownedWindow_;
    Window* window_ = nullptr;
    std::unique_ptr<GLRenderer> renderer_;
    Controller* controller_ = nullptr;
    std::unique_ptr<ToastManager> toastManager_;
    std::unique_ptr<ScreenshotEffect> screenshotEffect_;
};
} // namespace FluxPlayer
