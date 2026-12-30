#include "window.hpp"
#include "log.hpp"
#include <cstdio>
#include <cstring>

// Minimal Win32/X11 window + OpenGL context. No external windowing library.
#if defined(_WIN32)
  #include <windows.h>
  #include <GL/gl.h>
  // wglCreateContext / wglMakeCurrent are declared in wingdi.h -> no wglext.h needed here.
  #if defined(_MSC_VER)
    #pragma comment(lib, "opengl32.lib")
    #pragma comment(lib, "gdi32.lib")
    #pragma comment(lib, "user32.lib")
  #endif
#elif defined(ENCOMBAT_X11)
  #include <X11/Xlib.h>
  #include <X11/Xutil.h>
  #include <GL/glx.h>
  #include <GL/gl.h>
  #include <unistd.h>
  #include <fcntl.h>
#else
  #include <GL/gl.h>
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
    if (!rc) { LOGE("wglCreateContext failed"); return false; }
    wglMakeCurrent(dc, rc);
    ctx_ = rc;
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
    if (handle_) SwapBuffers(GetDC((HWND)handle_));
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
        // RGBA (source) -> BGRA (DIB). Alpha is unused by GDI blits.
        const size_t n = size_t(w) * h;
        for (size_t i = 0; i < n; ++i) {
            bits[i*4+0] = src[i*4+2];
            bits[i*4+1] = src[i*4+1];
            bits[i*4+2] = src[i*4+0];
            bits[i*4+3] = 255;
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
    if (captured_) {
        // Relative mouse look: report the delta from the window centre, then re-centre.
#if defined(_WIN32)
        if (handle_) {
            RECT rc; GetClientRect((HWND)handle_, &rc);
            int cx = (rc.right - rc.left) / 2, cy = (rc.bottom - rc.top) / 2;
            int dx = x - cx, dy = y - cy;
            if (dx != 0 || dy != 0) {
                input_.addMouseDelta((float)dx, (float)dy);
                POINT p = { cx, cy };
                ClientToScreen((HWND)handle_, &p);
                SetCursorPos(p.x, p.y);
            }
        }
#else
        input_.setMouse((float)x, (float)y);
#endif
    } else {
        input_.setMouse((float)x, (float)y);
    }
}

void Window::setMouseCaptured(bool captured) {
    captured_ = captured;
#if defined(_WIN32)
    if (handle_) {
        if (captured && !cursorHidden_) { ShowCursor(FALSE); cursorHidden_ = true; }
        else if (!captured && cursorHidden_) { ShowCursor(TRUE); cursorHidden_ = false; }
        if (captured) {
            RECT rc; GetClientRect((HWND)handle_, &rc);
            int cx = (rc.right - rc.left) / 2, cy = (rc.bottom - rc.top) / 2;
            POINT p = { cx, cy };
            ClientToScreen((HWND)handle_, &p);
            SetCursorPos(p.x, p.y);
        }
    }
#else
    (void)captured;
#endif
}

} // namespace enc
