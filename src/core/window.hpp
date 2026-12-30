#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class DisplayMode { Windowed, Borderless, Fullscreen };

class Window {
public:
    bool create(int width, int height, const std::string& title, DisplayMode mode, bool software = false);
    // Blit a top-down RGBA8 framebuffer produced by the software renderer into the window.
    void presentSoftware(int w, int h, const void* rgba);
    bool softwareMode() const { return software_; }
    // Mouse move in client coordinates: relative look while the cursor is captured.
    void onMouseMove(int x, int y);
    void destroy();
    bool pollEvents();
    void swapBuffers();
    void setTitle(const std::string& t);
    void setMouseCaptured(bool captured);
    bool mouseCaptured() const { return captured_; }

    int width() const { return w_; }
    int height() const { return h_; }
    float aspect() const { return h_ > 0 ? float(w_) / float(h_) : 1.0f; }
    Input& input() { return input_; }
    void* nativeHandle() const { return handle_; }
    bool shouldClose() const { return close_; }
    void requestClose() { close_ = true; }
    void setDisplayMode(DisplayMode m);
    DisplayMode displayMode() const { return mode_; }

    // Win32 raw-input callback (called from the window procedure).
    void onRawMouse(int dx, int dy);

public:
    int w_ = 1280, h_ = 720;
private:
    bool software_ = false;
    bool cursorHidden_ = false;
    std::vector<uint8_t> scratch_;   // BGRA staging buffer for GDI blits
    bool close_ = false;
    bool captured_ = false;
    DisplayMode mode_ = DisplayMode::Windowed;
    Input input_;
    void* handle_ = nullptr;
    void* ctx_ = nullptr;
    bool rawMouse_ = false;        // WM_INPUT mouse deltas active (Win32)
    void updateCursorClip();
};

} // namespace enc
