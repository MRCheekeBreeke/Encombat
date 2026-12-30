#pragma once
#include "common.hpp"

namespace enc {

enum class Key : int {
    Unknown = 0,
    Escape = 256, Enter, Tab, Backspace, Space,
    Right, Left, Down, Up,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Shift, Ctrl, Alt, CapsLock, Insert, Delete, Home, End, PageUp, PageDown,
    Grave, Minus, Equal, BracketLeft, BracketRight, Backslash, Semicolon, Apostrophe, Comma, Period, Slash,
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9
};

enum class MouseBtn { Left = 0, Right = 1, Middle = 2 };

class Input {
public:
    void pressKey(Key k) { keys_[(int)k] = true; pressed_[(int)k] = true; }
    void releaseKey(Key k) { keys_[(int)k] = false; }
    bool down(Key k) const { return keys_[(int)k]; }
    bool pressed(Key k) { bool p = pressed_[(int)k]; pressed_[(int)k] = false; return p; }
    bool peekPressed(Key k) const { return pressed_[(int)k]; }

    void setMouse(float x, float y) { mouseX_ = x; mouseY_ = y; }
    void addMouseDelta(float dx, float dy) { mouseDX_ += dx; mouseDY_ += dy; }
    void pressMouse(MouseBtn b) { mouse_[(int)b] = true; mousePressed_[(int)b] = true; }
    void releaseMouse(MouseBtn b) { mouse_[(int)b] = false; }
    bool mouseDown(MouseBtn b) const { return mouse_[(int)b]; }
    bool mousePressed(MouseBtn b) { bool p = mousePressed_[(int)b]; mousePressed_[(int)b] = false; return p; }
    bool peekMousePressed(MouseBtn b) const { return mousePressed_[(int)b]; }

    float mouseX() const { return mouseX_; }
    float mouseY() const { return mouseY_; }
    float mouseDX() { float v = mouseDX_; mouseDX_ = 0; return v; }
    float mouseDY() { float v = mouseDY_; mouseDY_ = 0; return v; }

    void pushText(const std::string& s) { text_ += s; }
    std::string takeText() { std::string s = text_; text_.clear(); return s; }

    void clearMouseDelta() { mouseDX_ = 0; mouseDY_ = 0; }
    void endFrame() {
        for (auto& p : pressed_) p = false;
        for (auto& p : mousePressed_) p = false;
        mouseDX_ = 0; mouseDY_ = 0;   // never carry stale look deltas into the next frame
    }
    void clear() { keys_.fill(false); mouse_.fill(false); text_.clear(); }

private:
    std::array<bool, 512> keys_{};
    std::array<bool, 512> pressed_{};
    std::array<bool, 3> mouse_{};
    std::array<bool, 3> mousePressed_{};
    float mouseX_ = 0, mouseY_ = 0, mouseDX_ = 0, mouseDY_ = 0;
    std::string text_;
};

} // namespace enc
