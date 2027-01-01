#include "window.hpp"
#include "log.hpp"
#include <cstdio>
#include <cstring>

namespace enc {
std::function<void(int, int)> g_onWindowResize;
}

// Minimal Win32/X11 window + OpenGL context. No external windowing library.
#include "GL/gl_api.h"
#if defined(_WIN32)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <windowsx.h>
  // wglCreateContext / wglMakeCurrent / wglGetProcAddress are declared in wingdi.h.
  #if defined(_MSC_VER)
    #pragma comment(lib, "opengl32.lib")
    #pragma comment(lib, "gdi32.lib")
    #pragma comment(lib, "user32.lib")
  #endif
#elif defined(ENCOMBAT_X11)
  #include <X11/Xlib.h>
  #include <X11/Xutil.h>
  #include <GL/glx.h>
  #include <unistd.h>
  #include <fcntl.h>
#endif

namespace enc {

#if defined(_WIN32)
// Window procedure state shared across messages: which key produced the current WM_CHAR
// (so held backspace/enter stay edge-triggered) and whether a Ctrl key is held.
static int g_suppressCharFor = 0;
static bool g_ctrlDown = false;

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = (Window*)GetWindowLongPtr(h, GWLP_USERDATA);
    if (!w) return DefWindowProc(h, msg, wp, lp);
    switch (msg) {
        case WM_CLOSE: w->requestClose(); return 0;
        case WM_SYSKEYDOWN:
            // Alt+Enter toggles fullscreen (standard Windows game behaviour). Alt+F4 still
            // goes through DefWindowProc below so it closes the window.
            if (wp == VK_RETURN) { w->toggleFullscreen(); return 0; }
            break;
        case WM_KEYDOWN: {
            Key k = Key::Unknown;
            switch (wp) {
                case VK_ESCAPE: k = Key::Escape; break;
                case VK_RETURN: k = Key::Enter; break;
                case VK_TAB: k = Key::Tab; break;
                case VK_BACK: k = Key::Backspace; break;
                case VK_SPACE: k = Key::Space; break;
                case VK_RIGHT: k = Key::Right; break;
                case VK_LEFT: k = Key::Left; break;
                case VK_DOWN: k = Key::Down; break;
                case VK_UP: k = Key::Up; break;
                case VK_HOME: k = Key::Home; break;
                case VK_END: k = Key::End; break;
                case VK_DELETE: k = Key::Delete; break;
                case VK_PRIOR: k = Key::PageUp; break;
                case VK_NEXT: k = Key::PageDown; break;
                case VK_F1: k = Key::F1; break; case VK_F2: k = Key::F2; break;
                case VK_F3: k = Key::F3; break; case VK_F4: k = Key::F4; break;
                case VK_F5: k = Key::F5; break; case VK_F6: k = Key::F6; break;
                case VK_F7: k = Key::F7; break; case VK_F8: k = Key::F8; break;
                case VK_F9: k = Key::F9; break; case VK_F10: k = Key::F10; break;
                case VK_F11: k = Key::F11; break; case VK_F12: k = Key::F12; break;
                case VK_SHIFT: k = Key::Shift; break;
                case VK_LCONTROL: k = Key::CtrlLeft; break;
                case VK_RCONTROL: k = Key::CtrlRight; break;
                case VK_CONTROL: k = Key::Ctrl; break;
                case VK_MENU: k = Key::Alt; break;
                case VK_OEM_3: k = Key::Grave; break;
                case VK_OEM_MINUS: k = Key::Minus; break;
                case VK_OEM_PLUS: k = Key::Equal; break;
                case VK_OEM_4: k = Key::BracketLeft; break;
                case VK_OEM_6: k = Key::BracketRight; break;
                case VK_OEM_5: k = Key::Backslash; break;
                case VK_OEM_1: k = Key::Semicolon; break;
                case VK_OEM_7: k = Key::Apostrophe; break;
                case VK_OEM_COMMA: k = Key::Comma; break;
                case VK_OEM_PERIOD: k = Key::Period; break;
                case VK_OEM_2: k = Key::Slash; break;
                case VK_CAPITAL: k = Key::CapsLock; break;
                case '1': k = Key::Num1; break; case '2': k = Key::Num2; break;
                case '3': k = Key::Num3; break; case '4': k = Key::Num4; break;
                case '5': k = Key::Num5; break; case '6': k = Key::Num6; break;
                case '7': k = Key::Num7; break; case '8': k = Key::Num8; break;
                case '9': k = Key::Num9; break; case '0': k = Key::Num0; break;
                default: if (wp >= 'A' && wp <= 'Z') k = (Key)((int)Key::A + (wp - 'A')); break;
            }
            if (k != Key::Unknown) {
                // Characters handled by key bindings (backspace, enter, tab, space, arrows,
                // escape) must not also reach WM_CHAR as text input.
                if (k == Key::Backspace || k == Key::Enter) g_suppressCharFor = (int)wp;
                w->input().pressKey(k);
                if (k == Key::Ctrl || k == Key::CtrlLeft || k == Key::CtrlRight) g_ctrlDown = true;
            }
            return 0;
        }
        case WM_KEYUP: {
            // Every key mapped on WM_KEYDOWN must also be released here.  The old table
            // only knew letters, Shift, Ctrl and Alt, so Space (jump / noclip rise), Enter,
            // Tab, the arrows, F-keys and the console punctuation stayed "held down" forever
            // once pressed: after opening the console with ` and typing a command with a
            // space, the player rose to the ceiling in noclip, could not stop jumping, and
            // Esc/Enter kept re-triggering menu actions.
            Key k = Key::Unknown;
            switch (wp) {
                case VK_ESCAPE: k = Key::Escape; break;
                case VK_RETURN: k = Key::Enter; break;
                case VK_TAB: k = Key::Tab; break;
                case VK_BACK: k = Key::Backspace; break;
                case VK_SPACE: k = Key::Space; break;
                case VK_RIGHT: k = Key::Right; break;
                case VK_LEFT: k = Key::Left; break;
                case VK_DOWN: k = Key::Down; break;
                case VK_UP: k = Key::Up; break;
                case VK_HOME: k = Key::Home; break;
                case VK_END: k = Key::End; break;
                case VK_DELETE: k = Key::Delete; break;
                case VK_PRIOR: k = Key::PageUp; break;
                case VK_NEXT: k = Key::PageDown; break;
                case VK_F1: k = Key::F1; break; case VK_F2: k = Key::F2; break;
                case VK_F3: k = Key::F3; break; case VK_F4: k = Key::F4; break;
                case VK_F5: k = Key::F5; break; case VK_F6: k = Key::F6; break;
                case VK_F7: k = Key::F7; break; case VK_F8: k = Key::F8; break;
                case VK_F9: k = Key::F9; break; case VK_F10: k = Key::F10; break;
                case VK_F11: k = Key::F11; break; case VK_F12: k = Key::F12; break;
                case VK_SHIFT: k = Key::Shift; break;
                case VK_LCONTROL: k = Key::CtrlLeft; break;
                case VK_RCONTROL: k = Key::CtrlRight; break;
                case VK_CONTROL: k = Key::Ctrl; break;
                case VK_MENU: k = Key::Alt; break;
                case VK_OEM_3: k = Key::Grave; break;
                case VK_OEM_MINUS: k = Key::Minus; break;
                case VK_OEM_PLUS: k = Key::Equal; break;
                case VK_OEM_4: k = Key::BracketLeft; break;
                case VK_OEM_6: k = Key::BracketRight; break;
                case VK_OEM_5: k = Key::Backslash; break;
                case VK_OEM_1: k = Key::Semicolon; break;
                case VK_OEM_7: k = Key::Apostrophe; break;
                case VK_OEM_COMMA: k = Key::Comma; break;
                case VK_OEM_PERIOD: k = Key::Period; break;
                case VK_OEM_2: k = Key::Slash; break;
                case VK_CAPITAL: k = Key::CapsLock; break;
                case '1': k = Key::Num1; break; case '2': k = Key::Num2; break;
                case '3': k = Key::Num3; break; case '4': k = Key::Num4; break;
                case '5': k = Key::Num5; break; case '6': k = Key::Num6; break;
                case '7': k = Key::Num7; break; case '8': k = Key::Num8; break;
                case '9': k = Key::Num9; break; case '0': k = Key::Num0; break;
                default: if (wp >= 'A' && wp <= 'Z') k = (Key)((int)Key::A + (wp - 'A')); break;
            }
            if (k != Key::Unknown) {
                w->input().releaseKey(k);
                if (k == Key::Ctrl || k == Key::CtrlLeft || k == Key::CtrlRight) g_ctrlDown = false;
            }
            return 0;
        }
        case WM_CHAR: {
            // WM_CHAR repeats while a key is held; backspace/enter must stay edge triggered.
            if (wp == '\b' && g_suppressCharFor == VK_BACK) return 0;
            if ((wp == '\r' || wp == '\n') && g_suppressCharFor == VK_RETURN) return 0;
            if (wp >= 32 && wp != 127) {
                // Encode as UTF-8 so Cyrillic/typing works in the console.
                if (wp < 128) w->input().pushText(std::string(1, char(wp)));
                else if (wp < 0x800) {
                    char b[2] = { char(0xC0 | (wp >> 6)), char(0x80 | (wp & 0x3F)) };
                    w->input().pushText(std::string(b, 2));
                } else {
                    char b[3] = { char(0xE0 | (wp >> 12)), char(0x80 | ((wp >> 6) & 0x3F)), char(0x80 | (wp & 0x3F)) };
                    w->input().pushText(std::string(b, 3));
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            w->onMouseMove(x, y);
            return 0;
        }
        case WM_INPUT: {
            // Raw mouse input: device counts, independent of pointer acceleration, screen
            // edges and DPI scaling. Only used while the cursor is captured.
            if (!w->mouseCaptured()) break;
            UINT size = 0;
            if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 && size == 0)
                break;
            BYTE buf[sizeof(RAWINPUT) + 32];
            if (size > sizeof(buf)) break;
            if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) break;
            const RAWINPUT* ri = (const RAWINPUT*)buf;
            if (ri->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE& m = ri->data.mouse;
                if (m.usFlags & MOUSE_MOVE_ABSOLUTE) break;      // tablets / RDP: ignore
                if (m.lLastX != 0 || m.lLastY != 0) w->onRawMouse(m.lLastX, m.lLastY);
            }
            return 0;
        }
        case WM_KILLFOCUS:
        case WM_CANCELMODE:
            // Alt-tab / UAC / other window: drop capture so the cursor is usable again;
            // the game loop re-captures on the next click inside the viewport.  Also release
            // every held key: the system does not deliver the matching WM_KEYUPs to a window
            // that lost focus, so a key held at the moment of the switch stayed "down"
            // forever (Space held -> the player kept rising in noclip and could not stop).
            if (w->mouseCaptured()) w->setMouseCaptured(false);
            w->input().clear();
            break;
        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                if (w->mouseCaptured() || !w->cursorVisibleWanted()) { SetCursor(nullptr); return TRUE; }
                SetCursor(LoadCursor(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;
        }
        case WM_ERASEBKGND:
            return 1;   // we redraw the whole client area with GDI in software mode
        case WM_MOUSEWHEEL: {
            // Wheel notches for the console scrollback (one notch = WHEEL_DELTA = 120).
            float notches = float(GET_WHEEL_DELTA_WPARAM(wp)) / float(WHEEL_DELTA);
            w->input().addWheel(notches);
            return 0;
        }
        case WM_LBUTTONDOWN: w->input().pressMouse(MouseBtn::Left); return 0;
        case WM_LBUTTONUP: w->input().releaseMouse(MouseBtn::Left); return 0;
        case WM_RBUTTONDOWN: w->input().pressMouse(MouseBtn::Right); return 0;
        case WM_RBUTTONUP: w->input().releaseMouse(MouseBtn::Right); return 0;
        case WM_MBUTTONDOWN: w->input().pressMouse(MouseBtn::Middle); return 0;
        case WM_MBUTTONUP: w->input().releaseMouse(MouseBtn::Middle); return 0;
        case WM_SIZE: {
            int nw = LOWORD(lp), nh = HIWORD(lp);
            if (nw > 0 && nh > 0) w->onResize(nw, nh);
            return 0;
        }
    }
    return DefWindowProc(h, msg, wp, lp);
}
#endif

#if defined(_WIN32)
// PNG decoding for the window icon: stb_image declarations only, the implementation lives
// in texture.cpp (same binary).
#include "stb_image.h"
namespace {
bool decodePngIcon(const std::string& path, std::vector<uint8_t>& rgba, int& iw, int& ih) {
    int c = 4;
    unsigned char* p = stbi_load(path.c_str(), &iw, &ih, &c, 4);
    if (!p) return false;
    rgba.assign(p, p + size_t(iw) * ih * 4);
    stbi_image_free(p);
    return true;
}
} // namespace
#endif

bool Window::create(int width, int height, const std::string& title, DisplayMode mode, bool software,
                    const std::string& iconPath) {
    w_ = width; h_ = height; mode_ = mode; software_ = software;
    winW_ = width; winH_ = height;
#if !defined(_WIN32) && !defined(ENCOMBAT_X11)
    LOGC_I("video", "headless window backend (no display server)");
    return true;
#elif defined(_WIN32)
    // High-DPI aware so the client area is really 1280x720 and cursor/framebuffer agree.
    SetProcessDPIAware();
    if (!iconPath.empty()) setIcon(iconPath);
    HINSTANCE inst = GetModuleHandle(nullptr);
    const char* cls = "EncombatWindow";
    WNDCLASSEXA wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)iconBig_;
    wc.hIconSm = (HICON)iconSmall_;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = cls;
    RegisterClassExA(&wc);
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (mode == DisplayMode::Borderless || mode == DisplayMode::Fullscreen) style = WS_POPUP;
    RECT rc = { 0, 0, width, height };
    AdjustWindowRect(&rc, style, FALSE);
    HWND h = CreateWindowExA(0, cls, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    if (!h) { LOGC_E("video", "CreateWindow failed"); return false; }
    SetWindowLongPtr(h, GWLP_USERDATA, (LONG_PTR)this);
    handle_ = h;
    applyIcon();
    HDC dc = GetDC(h);
    // Raw mouse input for relative look; WM_INPUT arrives for this window while it has focus.
    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01;   // HID_USAGE_PAGE_GENERIC
    rid.usUsage = 0x02;       // HID_USAGE_GENERIC_MOUSE
    rid.dwFlags = 0;          // foreground only
    rid.hwndTarget = h;
    rawMouse_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) == TRUE;
    if (software_) {
        // Software framebuffer path: GDI blits, no WGL pixel format / GL context needed.
        ReleaseDC(h, dc);
        ShowWindow(h, SW_SHOW);
        UpdateWindow(h);
        applyDisplayModeWin32(mode);
        LOGC_I("video", "window created (software presentation via GDI) " + std::to_string(width) + "x" + std::to_string(height) +
             (mode == DisplayMode::Windowed ? " windowed" : (mode == DisplayMode::Borderless ? " borderless" : " fullscreen")));
        return true;
    }
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32; pfd.cDepthBits = 24; pfd.cStencilBits = 8;
    int fmt = ChoosePixelFormat(dc, &pfd);
    if (!fmt) { LOGC_E("video", "ChoosePixelFormat failed"); ReleaseDC(h, dc); return false; }
    if (!SetPixelFormat(dc, fmt, &pfd)) { LOGC_E("video", "SetPixelFormat failed"); ReleaseDC(h, dc); return false; }
    HGLRC rc2 = wglCreateContext(dc);
    if (!rc2) { LOGC_E("video", "wglCreateContext failed"); ReleaseDC(h, dc); return false; }
    if (!wglMakeCurrent(dc, rc2)) { LOGC_E("video", "wglMakeCurrent failed"); wglDeleteContext(rc2); ReleaseDC(h, dc); return false; }
    ctx_ = rc2;
    ReleaseDC(h, dc);
    // opengl32.dll only exports GL 1.1; shaders/VBOs/VAOs live in the driver and have to be
    // fetched through wglGetProcAddress with the context current (previously the exe linked
    // no-op stubs instead, which is why --gl showed a black screen).
    bool allLoaded = glApiLoad();
    const char* ver = (const char*)glGetString(GL_VERSION);
    const char* rend = (const char*)glGetString(GL_RENDERER);
    std::string v = ver ? ver : "unknown";
    LOGC_I("video", "OpenGL context: " + v + (rend ? (" / " + std::string(rend)) : std::string()));
    // Hard requirements: the shader pipeline. Everything else is optional.
    static const char* required[] = {
        "glCreateShader", "glShaderSource", "glCompileShader", "glGetShaderiv", "glGetShaderInfoLog",
        "glCreateProgram", "glAttachShader", "glLinkProgram", "glGetProgramiv", "glGetProgramInfoLog",
        "glDeleteShader", "glUseProgram", "glGetUniformLocation", "glUniformMatrix4fv",
        "glUniform1i", "glUniform1f", "glUniform2f", "glUniform3f", "glUniform4f",
    };
    if (!glApiReady(required, int(sizeof(required) / sizeof(required[0])))) {
        LOGC_E("video", "OpenGL entry points unavailable (driver older than OpenGL 2.0 or GDI Generic fallback)");
        return false;
    }
    if (!allLoaded) {
        LOGC_W("video", "some optional OpenGL entry points are missing; the hardware path will stay disabled");
        return false;
    }
    int major = 0, minor = 0;
    if (ver) std::sscanf(ver, "%d.%d", &major, &minor);
    if (major < 3 || (major == 3 && minor < 3)) {
        LOGC_E("video", "OpenGL 3.3 required for --gl, driver reports " + v);
        return false;
    }
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    applyDisplayModeWin32(mode);
    return true;
#else
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) { LOGC_E("video", "XOpenDisplay failed (no X server)"); return false; }
    int screen = DefaultScreen(dpy);
    XWindow root = RootWindow(dpy, screen);
    XSetWindowAttributes attrs = {};
    attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | StructureNotifyMask | FocusChangeMask;
    ::Window win = XCreateSimpleWindow(dpy, root, 0, 0, width, height, 1, BlackPixel(dpy, screen), WhitePixel(dpy, screen));
    XSelectInput(dpy, win, attrs.event_mask);
    XMapWindow(dpy, win);
    handle_ = (void*)(intptr_t)win;
    ctx_ = dpy;
    static int visualAttribs[] = { GLX_RGBA, GLX_DEPTH_SIZE, 24, GLX_DOUBLEBUFFER, None };
    XVisualInfo* vi = glXChooseVisual(dpy, screen, visualAttribs);
    if (!vi) { LOGC_E("video", "glXChooseVisual failed"); return false; }
    GLXContext glctx = glXCreateContext(dpy, vi, nullptr, GL_TRUE);
    if (!glctx) { LOGC_E("video", "glXCreateContext failed"); return false; }
    glXMakeCurrent(dpy, win, glctx);
    XStoreName(dpy, win, title.c_str());
    applyDisplayModeX11(mode);
    return true;
#endif
}

void Window::applyDisplayModeWin32(DisplayMode m) {
#if defined(_WIN32)
    if (!handle_) return;
    HWND h = (HWND)handle_;
    if (m == DisplayMode::Windowed) {
        if (hasSavedWindow_) {
            SetWindowLongPtr(h, GWL_STYLE, savedStyle_);
            SetWindowPos(h, nullptr, savedX_, savedY_, savedW_, savedH_, SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            hasSavedWindow_ = false;
        }
        mode_ = m;
        return;
    }
    // Remember the windowed geometry once, so toggling back restores it.
    if (!hasSavedWindow_) {
        RECT r; GetWindowRect(h, &r);
        savedStyle_ = GetWindowLongPtr(h, GWL_STYLE);
        savedX_ = r.left; savedY_ = r.top; savedW_ = r.right - r.left; savedH_ = r.bottom - r.top;
        hasSavedWindow_ = true;
    }
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (m == DisplayMode::Fullscreen) {
        // Exclusive fullscreen at the desktop resolution if the display supports it.
        DEVMODEA dm = {};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmPelsWidth != (DWORD)sw || dm.dmPelsHeight != (DWORD)sh) {
                dm.dmPelsWidth = sw; dm.dmPelsHeight = sh; dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
                if (ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN) != DISP_CHANGE_SUCCESSFUL)
                    LOGC_W("video", "exclusive fullscreen mode switch was refused, using the desktop mode");
            }
        }
    }
    SetWindowLongPtr(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(h, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    mode_ = m;
    LOGC_I("video", std::string("display mode -> ") + (m == DisplayMode::Fullscreen ? "fullscreen" : "borderless") +
         " " + std::to_string(sw) + "x" + std::to_string(sh));
#endif
}

#if defined(ENCOMBAT_X11)
// X11 KeySym -> engine Key.  Shared by KeyPress and KeyRelease so both directions of a
// key map identically (a key that is pressed can always be released).
static Key mapX11Key(KeySym ks) {
    if (ks == XK_Escape) return Key::Escape;
    if (ks == XK_Return) return Key::Enter;
    if (ks == XK_Tab) return Key::Tab;
    if (ks == XK_BackSpace) return Key::Backspace;
    if (ks == XK_space) return Key::Space;
    if (ks == XK_Right) return Key::Right;
    if (ks == XK_Left) return Key::Left;
    if (ks == XK_Down) return Key::Down;
    if (ks == XK_Up) return Key::Up;
    if (ks == XK_Shift_L || ks == XK_Shift_R) return Key::Shift;
    if (ks == XK_Control_L || ks == XK_Control_R) return Key::CtrlLeft;
    if (ks == XK_Alt_L || ks == XK_Alt_R) return Key::Alt;
    if (ks == XK_grave) return Key::Grave;
    if (ks == XK_Delete) return Key::Delete;
    if (ks == XK_Home) return Key::Home;
    if (ks == XK_End) return Key::End;
    if (ks == XK_Insert) return Key::Insert;
    if (ks == XK_Page_Up) return Key::PageUp;
    if (ks == XK_Page_Down) return Key::PageDown;
    if (ks >= XK_0 && ks <= XK_9) return (Key)((int)Key::Num0 + (ks - XK_0));
    if (ks >= XK_a && ks <= XK_z) return (Key)((int)Key::A + (ks - XK_a));
    if (ks >= XK_A && ks <= XK_Z) return (Key)((int)Key::A + (ks - XK_A));
    return Key::Unknown;
}
#endif

void Window::applyDisplayModeX11(DisplayMode m) {
#if defined(ENCOMBAT_X11)
    if (!handle_ || !ctx_) return;
    Display* dpy = (Display*)ctx_;
    ::Window win = (::Window)(intptr_t)handle_;
    int scr = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, scr), sh = DisplayHeight(dpy, scr);
    if (m == DisplayMode::Windowed) {
        XMoveResizeWindow(dpy, win, 0, 0, winW_, winH_);
        XSetWindowBorderWidth(dpy, win, 1);
    } else {
        XMoveResizeWindow(dpy, win, 0, 0, sw, sh);
        XSetWindowBorderWidth(dpy, win, 0);
    }
    XFlush(dpy);
    mode_ = m;
#else
    mode_ = m;
#endif
}

void Window::setDisplayMode(DisplayMode m) {
#if defined(_WIN32)
    applyDisplayModeWin32(m);
#elif defined(ENCOMBAT_X11)
    applyDisplayModeX11(m);
#else
    mode_ = m;
#endif
}

void Window::toggleFullscreen() {
    if (mode_ == DisplayMode::Windowed) setDisplayMode(DisplayMode::Borderless);
    else setDisplayMode(DisplayMode::Windowed);
}

void Window::onResize(int nw, int nh) {
    if (nw <= 0 || nh <= 0) return;
    w_ = nw; h_ = nh;
    if (mode_ == DisplayMode::Windowed) { winW_ = nw; winH_ = nh; }
    if (g_onWindowResize) g_onWindowResize(nw, nh);
}

void Window::destroy() {
#if defined(_WIN32)
    ClipCursor(nullptr);   // never leave the cursor trapped in a dead window's rect
    if (ctx_) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext((HGLRC)ctx_);
        ctx_ = nullptr;
    }
    if (handle_) {
        if (cursorHidden_) { ShowCursor(TRUE); cursorHidden_ = false; }
        DestroyWindow((HWND)handle_); handle_ = nullptr;
    }
    if (iconSmall_) { DestroyIcon((HICON)iconSmall_); iconSmall_ = nullptr; }
    if (iconBig_) { DestroyIcon((HICON)iconBig_); iconBig_ = nullptr; }
#elif defined(ENCOMBAT_X11)
    if (handle_ && ctx_) { XCloseDisplay((Display*)ctx_); handle_ = nullptr; ctx_ = nullptr; }
#endif
}

bool Window::pollEvents() {
#if defined(_WIN32)
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { close_ = true; return false; }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return !close_;
#elif defined(ENCOMBAT_X11)
    if (mode_ == DisplayMode::Fullscreen && displayModePending_) {
        displayModePending_ = false;
        Display* d = (Display*)ctx_;
        if (d && handle_) XRaiseWindow(d, (::Window)(intptr_t)handle_);
    }
    Display* dpy = (Display*)ctx_;
    if (!dpy) return false;
    while (XPending(dpy)) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == ClientMessage) { close_ = true; }
        else if (ev.type == KeyPress) {
            char ch[8] = {};
            int nch = XLookupString(&ev.xkey, ch, sizeof(ch), nullptr, nullptr);
            if (nch > 0 && (unsigned char)ch[0] >= 32 && (unsigned char)ch[0] < 127)
                input_.pushText(std::string(ch, nch));
            Key k = mapX11Key(XLookupKeysym(&ev.xkey, 0));
            if (k != Key::Unknown) input_.pressKey(k);
        } else if (ev.type == KeyRelease) {
            // The release table must cover everything the press table maps: previously
            // only letters/Shift/Ctrl were released, so Space stayed held forever after
            // a console command (noclip then rose on its own) and Enter/Esc/Tab re-fired.
            Key k = mapX11Key(XLookupKeysym(&ev.xkey, 0));
            if (k != Key::Unknown) input_.releaseKey(k);
        } else if (ev.type == ButtonPress) {
            if (ev.xbutton.button == 1) input_.pressMouse(MouseBtn::Left);
            else if (ev.xbutton.button == 3) input_.pressMouse(MouseBtn::Right);
            else if (ev.xbutton.button == 2) input_.pressMouse(MouseBtn::Middle);
            else if (ev.xbutton.button == 4) input_.addWheel(1.0f);    // wheel up
            else if (ev.xbutton.button == 5) input_.addWheel(-1.0f);   // wheel down
        } else if (ev.type == ButtonRelease) {
            if (ev.xbutton.button == 1) input_.releaseMouse(MouseBtn::Left);
            else if (ev.xbutton.button == 3) input_.releaseMouse(MouseBtn::Right);
            else if (ev.xbutton.button == 2) input_.releaseMouse(MouseBtn::Middle);
        } else if (ev.type == MotionNotify) {
            input_.setMouse((float)ev.xmotion.x, (float)ev.xmotion.y);
        } else if (ev.type == ConfigureNotify) {
            onResize(ev.xconfigure.width, ev.xconfigure.height);
        } else if (ev.type == FocusOut) {
            // Losing focus (alt-tab, another window): the matching KeyRelease never arrives,
            // so a key held at that moment would stay down forever.  Drop all held keys -
            // this is the X11 counterpart of the WM_KILLFOCUS handler above (Space stuck
            // down kept the player rising in noclip).
            input_.clear();
        }
    }
    return !close_;
#endif
}

void Window::setVSync(bool on) {
    vsync_ = on;
#if defined(_WIN32)
    // WGL_EXT_swap_control: wglSwapIntervalEXT(1) enables, 0 disables. The entry point is
    // optional (not every driver exports it), so a missing pointer just leaves the flag
    // for the frame pacer in the main loop.
    if (ctx_) {
        typedef BOOL (WINAPI *SwapIntervalFn)(int);
        SwapIntervalFn fn = (SwapIntervalFn)wglGetProcAddress("wglSwapIntervalEXT");
        if (fn) fn(on ? 1 : 0);
    }
#elif defined(ENCOMBAT_X11)
    if (ctx_) {
        typedef void (*SwapIntervalFn)(unsigned int);
        SwapIntervalFn fn = (SwapIntervalFn)glXGetProcAddressARB((const GLubyte*)"glXSwapIntervalMESA");
        if (!fn) fn = (SwapIntervalFn)glXGetProcAddressARB((const GLubyte*)"glXSwapIntervalSGI");
        if (fn) fn(on ? 1u : 0u);
    }
#endif
}

void Window::swapBuffers() {
#if defined(_WIN32)
    if (handle_) {
        HDC dc = GetDC((HWND)handle_);
        if (dc) { SwapBuffers(dc); ReleaseDC((HWND)handle_, dc); }
    }
#elif defined(ENCOMBAT_X11)
    if (handle_ && ctx_) glXSwapBuffers((Display*)ctx_, (::Window)(intptr_t)handle_);
#endif
}

void Window::setTitle(const std::string& t) {
#if defined(_WIN32)
    if (handle_) SetWindowTextA((HWND)handle_, t.c_str());
#elif defined(ENCOMBAT_X11)
    if (handle_ && ctx_) XStoreName((Display*)ctx_, (::Window)(intptr_t)handle_, t.c_str());
#endif
}

void Window::presentSoftware(int w, int h, const void* rgba) {
#if defined(_WIN32)
    if (!handle_ || !rgba || w <= 0 || h <= 0) return;
    const uint8_t* src = (const uint8_t*)rgba;
    static HDC memdc = nullptr;
    static HBITMAP bmp = nullptr;
    static uint8_t* bits = nullptr;
    static int bw = 0, bh = 0;
    static HWND bmpFor = nullptr;
    HDC dc = GetDC((HWND)handle_);
    if (!dc) return;
    if (!memdc || bmpFor != (HWND)handle_) {
        if (bmp) { DeleteObject(bmp); bmp = nullptr; bits = nullptr; }
        if (memdc) DeleteDC(memdc);
        memdc = CreateCompatibleDC(dc);
        bw = bh = 0;
        bmpFor = (HWND)handle_;
    }
    if (bw != w || bh != h || !bmp) {
        if (bmp) { DeleteObject(bmp); bmp = nullptr; bits = nullptr; }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;             // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        bmp = CreateDIBSection(memdc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        bw = w; bh = h;
    }
    if (bmp && bits) {
        // RGBA (source) -> BGRA (DIB), 32 bits at a time. Alpha is unused by GDI blits.
        const size_t n = size_t(w) * h;
        const uint32_t* s32 = reinterpret_cast<const uint32_t*>(src);
        uint32_t* d32 = reinterpret_cast<uint32_t*>(bits);
        for (size_t i = 0; i < n; ++i) {
            uint32_t v = s32[i];
            d32[i] = 0xFF000000u | ((v & 0x000000FFu) << 16) | (v & 0x0000FF00u) | ((v >> 16) & 0x000000FFu);
        }
        // Stretch to the real client area (window may be resized or borderless-scaled).
        RECT cr; GetClientRect((HWND)handle_, &cr);
        int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
        if (cw <= 0 || ch <= 0) { cw = w; ch = h; }
        HGDIOBJ old = SelectObject(memdc, bmp);
        if (cw == w && ch == h) {
            BitBlt(dc, 0, 0, w, h, memdc, 0, 0, SRCCOPY);
        } else {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, 0, 0, cw, ch, memdc, 0, 0, w, h, SRCCOPY);
        }
        SelectObject(memdc, old);
    }
    ReleaseDC((HWND)handle_, dc);
#else
    (void)w; (void)h; (void)rgba;
#endif
}

void Window::onMouseMove(int x, int y) {
    // With raw input the pointer position is irrelevant while captured; the old code
    // re-centred the cursor from inside WM_MOUSEMOVE, which shrank or doubled the
    // reported delta every time a mouse event arrived late (hence the erratic turning).
    if (captured_ && rawMouse_) return;
    if (captured_) {
#if defined(_WIN32)
        // Fallback when raw input is unavailable: report the delta from the window centre
        // and re-centre the pointer.
        int cw = w_ / 2, ch = h_ / 2;
        input_.addMouseDelta(float(x - cw), float(y - ch));
        POINT p = { cw, ch };
        ClientToScreen((HWND)handle_, &p);
        SetCursorPos(p.x, p.y);
#else
        input_.setMouse((float)x, (float)y);
#endif
        return;
    }
    input_.setMouse((float)x, (float)y);
}

void Window::onRawMouse(int dx, int dy) {
    if (!captured_) return;
#if defined(_WIN32)
    // A single WM_INPUT can carry a burst bigger than any human flick (RDP, driver
    // coalescing); clamp so one packet cannot spin the camera around.
    if (dx > 400) dx = 400; else if (dx < -400) dx = -400;
    if (dy > 400) dy = 400; else if (dy < -400) dy = -400;
#endif
    input_.addMouseDelta((float)dx, (float)dy);
}

void Window::updateCursorClip() {
#if defined(_WIN32)
    if (!handle_) return;
    if (captured_) {
        RECT rc; GetClientRect((HWND)handle_, &rc);
        POINT tl = { rc.left, rc.top }, br = { rc.right, rc.bottom };
        ClientToScreen((HWND)handle_, &tl);
        ClientToScreen((HWND)handle_, &br);
        RECT clip = { tl.x, tl.y, br.x, br.y };
        ClipCursor(&clip);
    } else {
        ClipCursor(nullptr);
    }
#endif
}

void Window::setCursorVisible(bool visible) {
    cursorWanted_ = visible;
#if defined(_WIN32)
    if (!handle_) return;
    // The Win32 ShowCursor counter is per-thread; drive it towards the requested state.
    if (visible && cursorHidden_) {
        ShowCursor(TRUE); cursorHidden_ = false;
        input_.setMouse(-100000.0f, -100000.0f);   // force a real WM_MOUSEMOVE to refresh position
    } else if (!visible && !cursorHidden_) {
        ShowCursor(FALSE); cursorHidden_ = true;
    }
#else
    (void)visible;
#endif
}

void Window::setMouseCaptured(bool captured) {
    bool changed = captured_ != captured;
    captured_ = captured;
    if (!captured_) input_.clearMouseDelta();
    if (!changed) { updateCursorClip(); return; }
#if defined(_WIN32)
    if (handle_) {
        if (captured) {
            if (!rawMouse_) {
                RAWINPUTDEVICE rid = {};
                rid.usUsagePage = 0x01; rid.usUsage = 0x02; rid.dwFlags = 0; rid.hwndTarget = (HWND)handle_;
                rawMouse_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) == TRUE;
            }
            if (!rawMouse_) {
                RECT rc; GetClientRect((HWND)handle_, &rc);
                POINT p = { (rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2 };
                ClientToScreen((HWND)handle_, &p);
                SetCursorPos(p.x, p.y);
            }
            setCursorVisible(false);
        } else {
            setCursorVisible(true);
        }
        updateCursorClip();
        // Refresh the cursor position so menu hover starts from the current pointer spot.
        if (!captured) {
            POINT p; GetCursorPos(&p);
            ScreenToClient((HWND)handle_, &p);
            input_.setMouse((float)p.x, (float)p.y);
        }
    }
#endif
}

#if defined(_WIN32)
namespace {
bool makeIconFromRgba(const uint8_t* rgba, int iw, int ih, bool isSmall, void*& out) {
    int target = isSmall ? GetSystemMetrics(SM_CXSMICON) : GetSystemMetrics(SM_CXICON);
    if (target <= 0) target = isSmall ? 16 : 32;
    // CreateIcon builds an arbitrary RGBA bitmap directly, no resource file needed.
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = iw;
    bi.bV5Height = -ih;                 // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    HDC hdc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(hdc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!color || !bits) return false;
    uint8_t* d = (uint8_t*)bits;
    for (int i = 0; i < iw * ih; ++i) {
        d[i*4+0] = rgba[i*4+2];
        d[i*4+1] = rgba[i*4+1];
        d[i*4+2] = rgba[i*4+0];
        d[i*4+3] = rgba[i*4+3];
    }
    // Mask bitmap: alpha 0 pixels are transparent.
    int mw = (iw + 15) / 16 * 2;
    std::vector<uint8_t> mask(size_t(mw) * ih, 0);
    for (int y = 0; y < ih; ++y)
        for (int x = 0; x < iw; ++x)
            if (rgba[(y * iw + x) * 4 + 3] < 128) mask[size_t(y) * mw + x / 8] |= uint8_t(0x80 >> (x % 8));
    HBITMAP m = CreateBitmap(iw, ih, 1, 1, mask.data());
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = m;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(m);
    (void)target;
    out = icon;
    return icon != nullptr;
}
} // namespace

void Window::setIconFromRGBA(const uint8_t* rgba, int iw, int ih) {
    if (!rgba || iw <= 0 || ih <= 0) return;
    auto resize = [&](int n) {
        std::vector<uint8_t> o(size_t(n) * n * 4);
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            int sx = int((x + 0.5f) * iw / n), sy = int((y + 0.5f) * ih / n);
            sx = std::min(iw - 1, std::max(0, sx)); sy = std::min(ih - 1, std::max(0, sy));
            const uint8_t* s = rgba + (size_t(sy) * iw + sx) * 4;
            uint8_t* d = o.data() + (size_t(y) * n + x) * 4;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        }
        return o;
    };
    std::vector<uint8_t> big = resize(64), small = resize(32);
    void* hb = nullptr; void* hs = nullptr;
    if (makeIconFromRgba(big.data(), 64, 64, false, hb)) {
        if (iconBig_) DestroyIcon((HICON)iconBig_);
        iconBig_ = hb;
    }
    if (makeIconFromRgba(small.data(), 32, 32, true, hs)) {
        if (iconSmall_) DestroyIcon((HICON)iconSmall_);
        iconSmall_ = hs;
    }
    applyIcon();
}

void Window::applyIcon() {
    if (!handle_) return;
    HWND h = (HWND)handle_;
    if (iconBig_) SendMessage(h, WM_SETICON, ICON_BIG, (LPARAM)iconBig_);
    if (iconSmall_) SendMessage(h, WM_SETICON, ICON_SMALL, (LPARAM)iconSmall_);
}

void Window::setIcon(const std::string& pngPath) {
    std::vector<uint8_t> rgba; int iw = 0, ih = 0;
    if (!decodePngIcon(pngPath, rgba, iw, ih)) { LOGC_W("video", "icon not loaded: " + pngPath); return; }
    setIconFromRGBA(rgba.data(), iw, ih);
}

std::string Window::clipboardGet() const {
    std::string out;
    if (!OpenClipboard(handle_ ? (HWND)handle_ : nullptr)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* w = (const wchar_t*)GlobalLock(h);
        if (w) {
            // UTF-16 -> UTF-8
            for (const wchar_t* p = w; *p; ++p) {
                unsigned cp = unsigned(*p);
                if (cp >= 0xD800 && cp <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (unsigned(p[1]) - 0xDC00);
                    ++p;
                }
                if (cp < 0x80) out += char(cp);
                else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
                else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
                else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

void Window::clipboardSet(const std::string& utf8) const {
    if (!OpenClipboard(handle_ ? (HWND)handle_ : nullptr)) return;
    EmptyClipboard();
    std::wstring w;
    for (size_t i = 0; i < utf8.size(); ) {
        unsigned char c = (unsigned char)utf8[i];
        unsigned cp = c; size_t len = 1;
        if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) { cp = ((c & 0x1F) << 6) | (utf8[i+1] & 0x3F); len = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) { cp = ((c & 0x0F) << 12) | ((utf8[i+1] & 0x3F) << 6) | (utf8[i+2] & 0x3F); len = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) { cp = ((c & 0x07) << 18) | ((utf8[i+1] & 0x3F) << 12) | ((utf8[i+2] & 0x3F) << 6) | (utf8[i+3] & 0x3F); len = 4; }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            w += wchar_t(0xD800 + (cp >> 10));
            w += wchar_t(0xDC00 + (cp & 0x3FF));
        } else w += wchar_t(cp);
        i += len;
    }
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (mem) {
        wchar_t* dst = (wchar_t*)GlobalLock(mem);
        if (dst) { memcpy(dst, w.c_str(), (w.size() + 1) * sizeof(wchar_t)); GlobalUnlock(mem); }
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
}
#else
void Window::setIconFromRGBA(const uint8_t*, int, int) {}
void Window::setIcon(const std::string&) {}
void Window::applyIcon() {}
std::string Window::clipboardGet() const { return std::string(); }
void Window::clipboardSet(const std::string&) const {}
#endif

} // namespace enc
