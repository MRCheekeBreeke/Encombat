#pragma once
#include "common.hpp"

namespace enc {

enum class Key : int {
    Unknown = 0,
    Escape = 256, Enter, Tab, Backspace, Space,
    Right, Left, Down, Up,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Shift, Ctrl, Alt, CapsLock, Insert, Delete, Home, End, PageUp, PageDown,
    EnterKeypad, CtrlLeft, CtrlRight,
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
    // Clear edge-triggered flags without touching held state (used when a modal menu or the
    // console swallows the frame so a click on a menu item cannot also fire the weapon).
    void consumePresses() { pressed_.fill(false); mousePressed_.fill(false); }
    bool mouseDown(MouseBtn b) const { return mouse_[(int)b]; }
    bool mousePressed(MouseBtn b) { bool p = mousePressed_[(int)b]; mousePressed_[(int)b] = false; return p; }
    bool peekMousePressed(MouseBtn b) const { return mousePressed_[(int)b]; }

    float mouseX() const { return mouseX_; }
    float mouseY() const { return mouseY_; }
    float mouseDX() { float v = mouseDX_; mouseDX_ = 0; return v; }
    float mouseDY() { float v = mouseDY_; mouseDY_ = 0; return v; }
    // Non-consuming read (in_developer input diagnostics): the real delta is still
    // available to the player look code afterwards.
    float peekMouseDX() const { return mouseDX_; }
    float peekMouseDY() const { return mouseDY_; }

    // Mouse wheel: accumulated notches (positive = wheel up / scrollback).
    void addWheel(float delta) { wheel_ += delta; }
    float wheel() const { return wheel_; }
    float takeWheel() { float v = wheel_; wheel_ = 0; return v; }

    void pushText(const std::string& s) { text_ += s; }
    std::string takeText() { std::string s = text_; text_.clear(); return s; }

    // Clipboard bridge (console copy/paste). The game requests a paste; the window backend
    // answers by calling pasteText() with the system clipboard contents before the frame
    // ends. Copy requests travel the other way: takeCopyRequest() hands the string to the
    // window, which puts it on the system clipboard.
    void requestPaste() { wantPaste_ = true; }
    bool wantPaste() const { return wantPaste_; }
    void clearPasteRequest() { wantPaste_ = false; }
    void pasteText(const std::string& s) { wantPaste_ = false; pushText(s); }
    void requestCopy(const std::string& s) { copyBuf_ = s; wantCopy_ = true; }
    bool wantCopy() const { return wantCopy_; }
    bool takeCopyRequest(std::string& out) { if (!wantCopy_) return false; out = copyBuf_; wantCopy_ = false; copyBuf_.clear(); return true; }

    void clearMouseDelta() { mouseDX_ = 0; mouseDY_ = 0; }
    void endFrame() {
        for (auto& p : pressed_) p = false;
        for (auto& p : mousePressed_) p = false;
        mouseDX_ = 0; mouseDY_ = 0;   // never carry stale look deltas into the next frame
        wheel_ = 0;
        text_.clear();
        wantPaste_ = false;
        wantCopy_ = false;
        copyBuf_.clear();
    }
    void clear() { keys_.fill(false); mouse_.fill(false); text_.clear(); wheel_ = 0; }

private:
    std::array<bool, 512> keys_{};
    std::array<bool, 512> pressed_{};
    std::array<bool, 3> mouse_{};
    std::array<bool, 3> mousePressed_{};
    float mouseX_ = 0, mouseY_ = 0, mouseDX_ = 0, mouseDY_ = 0, wheel_ = 0;
    std::string text_;
    bool wantPaste_ = false, wantCopy_ = false;
    std::string copyBuf_;
};

} // namespace enc
