#include "window.hpp"
#include "log.hpp"
#include <cstdio>
#include <cstring>

// Minimal Win32/X11 window + OpenGL context. No external windowing library.
#include "GL/gl_api.h"
#if defined(_WIN32)
  #include <windows.h>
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
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = (Window*)GetWindowLongPtr(h, GWLP_USERDATA);
    if (!w) return DefWindowProc(h, msg, wp, lp);
    switch (msg) {
        case WM_CLOSE: w->requestClose(); return 0;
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
                case VK_SHIFT: k = Key::Shift; break;
                case VK_CONTROL: k = Key::Ctrl; break;
                case VK_MENU: k = Key::Alt; break;
                case VK_OEM_3: k = Key::Grave; break;
                case '1': k = Key::Num1; break; case '2': k = Key::Num2; break;
                case '3': k = Key::Num3; break; case '4': k = Key::Num4; break;
                case '5': k = Key::Num5; break; case '6': k = Key::Num6; break;
                case '7': k = Key::Num7; break; case '8': k = Key::Num8; break;
                case '9': k = Key::Num9; break; case '0': k = Key::Num0; break;
                default: if (wp >= 'A' && wp <= 'Z') k = (Key)((int)Key::A + (wp - 'A')); break;
            }
            if (k != Key::Unknown) w->input().pressKey(k);
            return 0;
        }
        case WM_KEYUP: {
            Key k = Key::Unknown;
            switch (wp) {
                case VK_SHIFT: k = Key::Shift; break;
                case VK_CONTROL: k = Key::Ctrl; break;
                case VK_MENU: k = Key::Alt; break;
                default: if (wp >= 'A' && wp <= 'Z') k = (Key)((int)Key::A + (wp - 'A')); break;
            }
            if (k != Key::Unknown) w->input().releaseKey(k);
            return 0;
        }
        case WM_CHAR: {
            if (wp >= 32 && wp < 127) w->input().pushText(std::string(1, char(wp)));
            return 0;
        }
        case WM_MOUSEMOVE: {
            int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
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
            // the game loop re-captures on the next click inside the viewport.
            if (w->mouseCaptured()) w->setMouseCaptured(false);
            break;
        case WM_SETCURSOR: {
            if (w->mouseCaptured() && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
            break;
        }
        case WM_ERASEBKGND:
            return 1;   // we redraw the whole client area with GDI in software mode
        case WM_LBUTTONDOWN: w->input().pressMouse(MouseBtn::Left); return 0;
        case WM_LBUTTONUP: w->input().releaseMouse(MouseBtn::Left); return 0;
        case WM_RBUTTONDOWN: w->input().pressMouse(MouseBtn::Right); return 0;
        case WM_RBUTTONUP: w->input().releaseMouse(MouseBtn::Right); return 0;
        case WM_SIZE: {
            int nw = LOWORD(lp), nh = HIWORD(lp);
            if (nw > 0 && nh > 0) { w->w_ = nw; w->h_ = nh; }
            return 0;
        }
    }
    return DefWindowProc(h, msg, wp, lp);
}
#endif

bool Window::create(int width, int height, const std::string& title, DisplayMode mode, bool software) {
    w_ = width; h_ = height; mode_ = mode; software_ = software;
#if !defined(_WIN32) && !defined(ENCOMBAT_X11)
    LOGI("headless window backend (no display server)");
    return true;
#elif defined(_WIN32)
    // High-DPI aware so the client area is really 1280x720 and cursor/framebuffer agree.
    SetProcessDPIAware();
    HINSTANCE inst = GetModuleHandle(nullptr);
    const char* cls = "EncombatWindow";
    WNDCLASS wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = cls;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClass(&wc);
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (mode == DisplayMode::Borderless || mode == DisplayMode::Fullscreen) style = WS_POPUP;
    HWND h = CreateWindow(cls, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, inst, nullptr);
    if (!h) { LOGE("CreateWindow failed"); return false; }
    SetWindowLongPtr(h, GWLP_USERDATA, (LONG_PTR)this);
    handle_ = h;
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
        LOGI("Window created (software presentation via GDI) " + std::to_string(width) + "x" + std::to_string(height));
        return true;
    }
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32; pfd.cDepthBits = 24; pfd.cStencilBits = 8;
    int fmt = ChoosePixelFormat(dc, &pfd);
    if (!fmt) { LOGE("ChoosePixelFormat failed"); return false; }
    SetPixelFormat(dc, fmt, &pfd);
    HGLRC rc = wglCreateContext(dc);
    if (!rc) { LOGE("wglCreateContext failed"); ReleaseDC(h, dc); return false; }
    wglMakeCurrent(dc, rc);
    ctx_ = rc;
    ReleaseDC(h, dc);
    // opengl32.dll only exports GL 1.1; shaders/VBOs/VAOs live in the driver and have to be
    // fetched through wglGetProcAddress with the context current (previously the exe linked
    // no-op stubs instead, which is why --gl showed a black screen).
    if (!glApiLoad()) {
        LOGE("OpenGL entry points unavailable (driver older than OpenGL 1.5?)");
        return false;
    }
    const char* ver = (const char*)glGetString(GL_VERSION);
    std::string v = ver ? ver : "unknown";
    LOGI("OpenGL context: " + v);
    int major = 0, minor = 0;
    if (ver) std::sscanf(ver, "%d.%d", &major, &minor);
    if (major < 3 || (major == 3 && minor < 3)) {
        LOGE("OpenGL 3.3 required for --gl, driver reports " + v);
        return false;
    }
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    return true;
#else
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) { LOGE("XOpenDisplay failed (no X server)"); return false; }
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    XSetWindowAttributes attrs = {};
    attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | StructureNotifyMask;
    ::Window win = XCreateSimpleWindow(dpy, root, 0, 0, width, height, 1, BlackPixel(dpy, screen), WhitePixel(dpy, screen));
    XSelectInput(dpy, win, attrs.event_mask);
    XMapWindow(dpy, win);
    handle_ = (void*)(intptr_t)win;
    ctx_ = dpy;
    static int visualAttribs[] = { GLX_RGBA, GLX_DEPTH_SIZE, 24, GLX_DOUBLEBUFFER, None };
    XVisualInfo* vi = glXChooseVisual(dpy, screen, visualAttribs);
    if (!vi) { LOGE("glXChooseVisual failed"); return false; }
    GLXContext glctx = glXCreateContext(dpy, vi, nullptr, GL_TRUE);
    if (!glctx) { LOGE("glXCreateContext failed"); return false; }
    glXMakeCurrent(dpy, win, glctx);
    XStoreName(dpy, win, title.c_str());
    return true;
#endif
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
    Display* dpy = (Display*)ctx_;
    if (!dpy) return false;
    while (XPending(dpy)) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == ClientMessage) { close_ = true; }
        else if (ev.type == KeyPress) {
            char ch[8] = {};
            int nch = XLookupString(&ev.xkey, ch, sizeof(ch), nullptr, nullptr);
            if (nch > 0 && ch[0] >= 32 && (unsigned char)ch[0] < 127)
                input_.pushText(std::string(ch, nch));
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            Key k = Key::Unknown;
            if (ks == XK_Escape) k = Key::Escape;
            else if (ks == XK_Return) k = Key::Enter;
            else if (ks == XK_Tab) k = Key::Tab;
            else if (ks == XK_BackSpace) k = Key::Backspace;
            else if (ks == XK_space) k = Key::Space;
            else if (ks == XK_Right) k = Key::Right;
            else if (ks == XK_Left) k = Key::Left;
            else if (ks == XK_Down) k = Key::Down;
            else if (ks == XK_Up) k = Key::Up;
            else if (ks == XK_Shift_L || ks == XK_Shift_R) k = Key::Shift;
            else if (ks == XK_Control_L || ks == XK_Control_R) k = Key::Ctrl;
            else if (ks == XK_Alt_L || ks == XK_Alt_R) k = Key::Alt;
            else if (ks == XK_grave) k = Key::Grave;
            else if (ks >= XK_0 && ks <= XK_9) k = (Key)((int)Key::Num0 + (ks - XK_0));
            else if (ks >= XK_a && ks <= XK_z) k = (Key)((int)Key::A + (ks - XK_a));
            else if (ks >= XK_A && ks <= XK_Z) k = (Key)((int)Key::A + (ks - XK_A));
            if (k != Key::Unknown) input_.pressKey(k);
        } else if (ev.type == KeyRelease) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            Key k = Key::Unknown;
            if (ks >= XK_a && ks <= XK_z) k = (Key)((int)Key::A + (ks - XK_a));
            else if (ks >= XK_A && ks <= XK_Z) k = (Key)((int)Key::A + (ks - XK_A));
            else if (ks == XK_Shift_L || ks == XK_Shift_R) k = Key::Shift;
            else if (ks == XK_Control_L || ks == XK_Control_R) k = Key::Ctrl;
            if (k != Key::Unknown) input_.releaseKey(k);
        } else if (ev.type == ButtonPress) {
            if (ev.xbutton.button == 1) input_.pressMouse(MouseBtn::Left);
            else if (ev.xbutton.button == 3) input_.pressMouse(MouseBtn::Right);
            else if (ev.xbutton.button == 2) input_.pressMouse(MouseBtn::Middle);
        } else if (ev.type == ButtonRelease) {
            if (ev.xbutton.button == 1) input_.releaseMouse(MouseBtn::Left);
            else if (ev.xbutton.button == 3) input_.releaseMouse(MouseBtn::Right);
            else if (ev.xbutton.button == 2) input_.releaseMouse(MouseBtn::Middle);
        } else if (ev.type == MotionNotify) {
            input_.setMouse((float)ev.xmotion.x, (float)ev.xmotion.y);
        } else if (ev.type == ConfigureNotify) {
            w_ = ev.xconfigure.width; h_ = ev.xconfigure.height;
        }
    }
    return !close_;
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
    if (handle_) SetWindowText((HWND)handle_, t.c_str());
#elif defined(ENCOMBAT_X11)
    if (handle_ && ctx_) XStoreName((Display*)ctx_, (::Window)(intptr_t)handle_, t.c_str());
#endif
}

void Window::setDisplayMode(DisplayMode m) { mode_ = m; }

void Window::presentSoftware(int w, int h, const void* rgba) {
#if defined(_WIN32)
    if (!handle_ || !rgba || w <= 0 || h <= 0) return;
    const uint8_t* src = (const uint8_t*)rgba;
    static HDC memdc = nullptr;
    static HBITMAP bmp = nullptr;
    static uint8_t* bits = nullptr;
    static int bw = 0, bh = 0;
    HDC dc = GetDC((HWND)handle_);
    if (!dc) return;
    if (!memdc) memdc = CreateCompatibleDC(dc);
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
        HGDIOBJ old = SelectObject(memdc, bmp);
        BitBlt(dc, 0, 0, w, h, memdc, 0, 0, SRCCOPY);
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

void Window::setMouseCaptured(bool captured) {
    if (captured_ == captured) { updateCursorClip(); return; }
    captured_ = captured;
    if (!captured_) input_.clearMouseDelta();
#if defined(_WIN32)
    if (handle_) {
        if (captured && !cursorHidden_) { ShowCursor(FALSE); cursorHidden_ = true; }
        else if (!captured && cursorHidden_) { ShowCursor(TRUE); cursorHidden_ = false; }
        updateCursorClip();
        if (captured && !rawMouse_) {
            // Fallback when raw input is unavailable: centre once; deltas are derived in
            // onMouseMove from the window centre.
            RECT rc; GetClientRect((HWND)handle_, &rc);
            POINT p = { (rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2 };
            ClientToScreen((HWND)handle_, &p);
            SetCursorPos(p.x, p.y);
        }
    }
#else
    (void)captured;
#endif
}

} // namespace enc
