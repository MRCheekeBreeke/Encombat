#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class DisplayMode { Windowed, Borderless, Fullscreen };

class Window {
public:
    bool create(int width, int height, const std::string& title, DisplayMode mode, bool software = false,
                const std::string& iconPath = "");
    // Blit a top-down RGBA8 framebuffer produced by the software renderer into the window.
    void presentSoftware(int w, int h, const void* rgba);
    bool softwareMode() const { return software_; }
    // Mouse move in client coordinates: relative look while the cursor is captured.
    void onMouseMove(int x, int y);
    void destroy();
    bool pollEvents();
    void swapBuffers();
    // r_vsync: request a swap interval of 1 (on) / 0 (off) from the GL context when the
    // platform exposes it; the software presentation path uses the same flag to pace
    // itself to the monitor rate in the main loop.
    void setVSync(bool on);
    bool vsync() const { return vsync_; }
    void setTitle(const std::string& t);
    void setMouseCaptured(bool captured);
    bool mouseCaptured() const { return captured_; }
    // Shows/hides the OS pointer (menus need it, gameplay hides it while captured).
    void setCursorVisible(bool visible);

    int width() const { return w_; }
    int height() const { return h_; }
    float aspect() const { return h_ > 0 ? float(w_) / float(h_) : 1.0f; }
    Input& input() { return input_; }
    void* nativeHandle() const { return handle_; }
    bool shouldClose() const { return close_; }
    void requestClose() { close_ = true; }
    // Applies a display mode immediately (re-styles the window, may switch the monitor mode).
    void setDisplayMode(DisplayMode m);
    DisplayMode displayMode() const { return mode_; }
    void toggleFullscreen();
    // Loads a PNG as the window/taskbar icon (RGBA, any size).
    void setIcon(const std::string& pngPath);
    void setIconFromRGBA(const uint8_t* rgba, int iw, int ih);

    // System clipboard (UTF-8 in/out) for console copy/paste.
    std::string clipboardGet() const;
    void clipboardSet(const std::string& utf8) const;

    // Win32 raw-input callback (called from the window procedure).
    void onRawMouse(int dx, int dy);
    // Fired by the window procedure so the game loop can react to size changes.
    void onResize(int nw, int nh);

public:
    int w_ = 1280, h_ = 720;
private:
    bool software_ = false;
    bool vsync_ = true;
    bool cursorHidden_ = false;
    bool cursorWanted_ = true;
    std::vector<uint8_t> scratch_;   // BGRA staging buffer for GDI blits
    bool close_ = false;
    bool captured_ = false;
    DisplayMode mode_ = DisplayMode::Windowed;
    Input input_;
    void* handle_ = nullptr;
    void* ctx_ = nullptr;
    bool rawMouse_ = false;        // WM_INPUT mouse deltas active (Win32)
    bool hasSavedWindow_ = false;
    long long savedStyle_ = 0;
    int savedX_ = 0, savedY_ = 0, savedW_ = 0, savedH_ = 0;
    int winW_ = 1280, winH_ = 720;  // requested client size (windowed)
    void updateCursorClip();
    void applyDisplayModeWin32(DisplayMode m);
    void applyDisplayModeX11(DisplayMode m);
    void applyIcon();
    void* iconSmall_ = nullptr;   // HICON (Win32)
    void* iconBig_ = nullptr;
    bool rawMouseLoaded_ = false;  // rawMouse_ state last time capture changed
    bool displayModePending_ = false;

public:
    bool cursorVisibleWanted() const { return cursorWanted_; }
};

// Called by the window backend when the client area changes size (resize / fullscreen).
extern std::function<void(int, int)> g_onWindowResize;

} // namespace enc
