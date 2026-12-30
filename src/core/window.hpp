#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class DisplayMode { Windowed, Borderless, Fullscreen };

class Window {
public:
    bool create(int width, int height, const std::string& title, DisplayMode mode);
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

public:
    int w_ = 1280, h_ = 720;
private:
    bool close_ = false;
    bool captured_ = false;
    DisplayMode mode_ = DisplayMode::Windowed;
    Input input_;
    void* handle_ = nullptr;
    void* ctx_ = nullptr;
};

} // namespace enc
