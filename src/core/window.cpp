#include "window.hpp"
#include "log.hpp"
#include <cstdio>
#include <cstring>

// Minimal Win32/X11 window + OpenGL context. No external windowing library.
#if defined(_WIN32)
  #include <windows.h>
  #include <GL/gl.h>
  #include <GL/wglext.h>
  #pragma comment(lib, "opengl32.lib")
  #pragma comment(lib, "gdi32.lib")
  #pragma comment(lib, "user32.lib")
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
            w->input().setMouse((float)x, (float)y);
            return 0;
        }
        case WM_LBUTTONDOWN: w->input().pressMouse(MouseBtn::Left); return 0;
        case WM_LBUTTONUP: w->input().releaseMouse(MouseBtn::Left); return 0;
        case WM_RBUTTONDOWN: w->input().pressMouse(MouseBtn::Right); return 0;
        case WM_RBUTTONUP: w->input().releaseMouse(MouseBtn::Right); return 0;
        case WM_SIZE: {
            int nw = LOWORD(lp), nh = HIWORD(lp);
            if (nw > 0 && nh > 0) { w->width_ = nw; w->height_ = nh; }
            return 0;
        }
    }
    return DefWindowProc(h, msg, wp, lp);
}
#endif

bool Window::create(int width, int height, const std::string& title, DisplayMode mode) {
    w_ = width; h_ = height; mode_ = mode;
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
    if (handle_) { DestroyWindow((HWND)handle_); handle_ = nullptr; }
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

void Window::setMouseCaptured(bool captured) {
    captured_ = captured;
#if defined(_WIN32)
    if (handle_) ShowCursor(!captured);
#else
    (void)captured;
#endif
}

void Window::setDisplayMode(DisplayMode m) { mode_ = m; }

} // namespace enc
