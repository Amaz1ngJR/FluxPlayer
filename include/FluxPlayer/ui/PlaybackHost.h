#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include "FluxPlayer/ui/PlaybackShortcuts.h"

namespace FluxPlayer {
class Player;
struct PlayerStats;
class Window;
class GLRenderer;
class Controller;
class ToastManager;
class ScreenshotEffect;
class HistoryThumbnail;

// Main-thread adapter. A GUI window is borrowed; only the CLI window is owned.
class PlaybackHost {
public:
    explicit PlaybackHost(Player& player);
    ~PlaybackHost();
    static void run(Player& player, const std::string& historyPath = {});
    static bool renderShortcutHelp(Player& player);

private:
    friend class Player;
    void drive(const std::string& historyPath);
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
    void showSeekWarning();
    bool isLiveSource() const;
    bool canSeekByKey() const;
    int64_t renderVideoFrame(double& lastFrameTime, HistoryThumbnail& thumbnail);
    void notifyAudioUnavailable();
    void notifyRecordingStopped();
    void notifyRecordingOverload(const char* message);
    void notifyRecordingFailure(bool video);

    Player& player_;
    std::unique_ptr<Window> ownedWindow_;
    Window* window_ = nullptr;
    std::unique_ptr<GLRenderer> renderer_;
    bool videoFramePresented_ = false;
    bool decodeFallback_ = false;
    Controller* controller_ = nullptr;
    KeyMap::SeekBatch seekBatch_;
    int shortcutStep_ = KeyMap::kDefaultStep;
    bool shortcutHelp_ = false;
    bool shortcutSaveFailed_ = false;
    double seekWarningUntil_ = 0.0;
    std::unique_ptr<ToastManager> toastManager_;
    std::unique_ptr<ScreenshotEffect> screenshotEffect_;
};
} // namespace FluxPlayer
