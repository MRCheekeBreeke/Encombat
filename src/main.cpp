#include "main.hpp"
#include "core/game.hpp"
#include "core/globals.hpp"
#include "core/window.hpp"
#include "core/renderer.hpp"
#include "core/text.hpp"
#include "core/log.hpp"
#include "core/config.hpp"
#include <chrono>
#if defined(_WIN32)
  #include <windows.h>
  #if defined(_MSC_VER) || defined(__MINGW32__)
    #include <io.h>
  #endif
#endif
#include <iostream>
#include <memory>
#include <thread>

namespace enc {

LaunchArgs parseArgs(int argc, char** argv) {
    LaunchArgs a;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "--data" && i + 1 < argc) a.dataDir = argv[++i];
        else if (s == "--exec" && i + 1 < argc) a.execCmd = argv[++i];
        else if (s == "--port" && i + 1 < argc) a.port = uint16_t(std::stoi(argv[++i]));
        else if (s == "--headless") a.headless = true;
        else if (s == "--software") { a.useSoftware = true; a.useGL = false; }
        else if (s == "--gl") { a.useGL = true; a.useSoftware = false; }
        else if (s == "--windowed") a.forceWindowed = true;
        else if (s == "--fullscreen") a.forceFullscreen = true;
        else if (s == "--borderless") a.forceBorderless = true;
        else if (s == "--width" && i + 1 < argc) a.width = std::stoi(argv[++i]);
        else if (s == "--height" && i + 1 < argc) a.height = std::stoi(argv[++i]);
        else if (s == "--help" || s == "-h") a.showHelp = true;
    }
    return a;
}

static void printHelp() {
    std::printf(
        "ENCOMBAT // 2082\n"
        "Usage: encombat [options]\n"
        "  --data <dir>        data directory (default \"data\")\n"
        "  --gl                use the OpenGL 3.3 hardware renderer (default; falls back to CPU)\n"
        "  --software          force the CPU renderer (slower; for machines without GL 3.3)\n"
        "  --fullscreen        start fullscreen (default from config.ini [video] mode)\n"
        "  --windowed          start windowed\n"
        "  --borderless        start borderless window\n"
        "  --width N --height N  windowed resolution (default 1280x720)\n"
        "  --exec \"<cmd>\"      run a console command at start (e.g. \"map city_block\")\n"
        "Alt+Enter toggles fullscreen in game; Esc pauses; ~ opens the console.\n");
}

volatile int g_keepMainCppLink = 0;

int runClientApp(const LaunchArgs& a) {
    if (a.showHelp) { printHelp(); return 0; }
    Log::setDefaultSource("client");
    Config cfg; cfg.load(a.dataDir + "/config.ini");
    // Renderer selection. The hardware OpenGL path is preferred (the CPU rasteriser is the
    // slow fallback): --software forces the CPU, --gl forces hardware, otherwise the config
    // [video] renderer = auto|gl|software decides (default auto = try OpenGL, and if the
    // driver cannot start it, fall back to the CPU renderer automatically).
    // NOTE: the old key `software=true` is ignored on purpose: earlier builds wrote it on
    // every settings save and would have pinned every existing install to the slow path.
    bool software;
    if (a.useSoftware) software = true;
    else if (a.useGL) software = false;
    else {
        std::string sel = lower(cfg.get("video", "renderer", "auto"));
        software = (sel == "software");
    }
    int width = a.width > 0 ? a.width : cfg.getInt("video", "width", 1280);
    int height = a.height > 0 ? a.height : cfg.getInt("video", "height", 720);
    if (width < 320) width = 320;
    if (height < 200) height = 200;

    std::string title = "ENCOMBAT // 2082";
    // Fullscreen is the default (standard for a shooter); config.ini [video] mode=windowed or
    // --windowed switches back. The window backend applies the mode after creation.
    DisplayMode mode = DisplayMode::Fullscreen;
    std::string m = lower(cfg.get("video", "mode", "fullscreen"));
    if (m == "windowed") mode = DisplayMode::Windowed;
    else if (m == "borderless") mode = DisplayMode::Borderless;
    else if (m == "fullscreen") mode = DisplayMode::Fullscreen;
    if (a.forceWindowed) mode = DisplayMode::Windowed;
    else if (a.forceFullscreen) mode = DisplayMode::Fullscreen;
    else if (a.forceBorderless) mode = DisplayMode::Borderless;

    // Open the session log before any window/GL work: the OpenGL context and shader errors
    // happen inside window creation / renderer init and must be in encombat.log even when
    // the game then falls back to the CPU renderer. Game::init() re-opens the same file in
    // append mode (Log::init detects it is the same path), so nothing is rotated away.
    Log::init(a.dataDir + "/encombat.log", "client start (renderer: " + std::string(software ? "software" : "opengl") + ")");

    Window win;
    std::unique_ptr<Game> game;
    // One full start-up attempt with the requested renderer. If the OpenGL window, context
    // or shader pipeline cannot start, the caller retries with the CPU renderer: the game
    // still launches instead of dying with "game init failed".
    auto attempt = [&](bool useSoftware) -> bool {
        win.destroy();
        win = Window();
        if (!win.create(width, height, title, mode, useSoftware, a.dataDir + "/art/icon.png")) {
            LOGE_C("video", std::string("window creation failed (") + (useSoftware ? "software" : "opengl") + ")");
            return false;
        }
        g_window = &win;
        auto g = std::make_unique<Game>();
        if (!g->init(a.dataDir, false, useSoftware)) {
            if (!useSoftware) LOGE_C("render", "OpenGL renderer init failed");
            g->shutdown();
            g_window = nullptr;
            win.destroy();
            return false;
        }
        game = std::move(g);
        return true;
    };
    if (!attempt(software) && !software) {
        LOGE_C("render", "falling back to the software renderer (CPU) - performance will be lower");
        software = true;
        if (!attempt(true)) { LOGE_C("video", "software window creation failed"); Log::shutdown(); return 1; }
    } else if (!game) {
        Log::shutdown();
        return 1;
    }
    g_onWindowResize = [&](int nw, int nh) {
        game->onWindowResize(nw, nh);
    };
    if (g_renderer) g_renderer->resize(win.width(), win.height());
    game->showMenu(MenuScreen::Splash);
    if (mode != DisplayMode::Windowed && win.width() > 0) {
        // The window may have been resized by the fullscreen switch.
        if (g_renderer) g_renderer->resize(win.width(), win.height());
    }
    if (!a.execCmd.empty()) game->console().execute(a.execCmd);
    // Start the OS audio sink so the mixer is actually heard (waveOut on Windows, a raw PCM
    // pipe to pulse/alsa/pipewire on Linux). When no sink exists the game stays silent and
    // dump_audio can still render the mix to a WAV file.
    enc::startAudioOutput(enc::g_audio);
    LOGC_I("core", "main loop starting (" + std::to_string(win.width()) + "x" + std::to_string(win.height()) +
         ", " + (software ? "software" : "opengl") + " renderer)");

    auto last = std::chrono::steady_clock::now();
    while (!game->wantsQuit() && win.pollEvents()) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        game->handleInput(win.input());
        game->tick(dt);
        game->render();
        if (software && g_renderer) {
            const uint8_t* fb = g_renderer->framebufferRGBA();
            if (fb) win.presentSoftware(g_renderer->width(), g_renderer->height(), fb);
        } else {
            win.swapBuffers();
        }
        win.input().endFrame();
        // r_vsync on the software path: the GL swap interval does not exist here, so the
        // loop paces itself to the display rate (60 Hz) instead of spinning at 100 % CPU.
        if (software && win.vsync()) {
            auto frameEnd = now + std::chrono::microseconds(16667);
            auto after = std::chrono::steady_clock::now();
            if (after < frameEnd) std::this_thread::sleep_until(frameEnd);
        }
    }
    LOGC_I("core", "main loop exited");
    enc::stopAudioOutput();
    g_onWindowResize = nullptr;
    game->shutdown();
    game.reset();
    win.destroy();
    g_window = nullptr;
    Log::shutdown();
    return 0;
}

int runDedicatedServer(const LaunchArgs& a) {
    if (a.showHelp) { printHelp(); return 0; }
    Log::setDefaultSource("server");
    // A dedicated server is a console program: log lines go to the terminal AND to its own
    // session file (data/server.log), never into the client's data/encombat.log.
    Log::forceStdoutEcho(true);
    std::printf("ENCOMBAT // 2082 dedicated server\n");
    std::fflush(stdout);
    Game game;
    game.setLogPath(a.dataDir + "/server.log");
    if (!game.init(a.dataDir, true)) { LOGS_E("core", "server init failed"); return 1; }
    game.console().echoToStdout = true;      // command echo + results in the terminal
    auto statusFn = [&](const std::vector<std::string>&) -> std::string { return game.console().execute("sv_status"); };
    game.console().registerCommand("status", statusFn, "status — серверная статистика");
    if (!a.execCmd.empty()) {
        for (auto& line : split(a.execCmd, ';')) game.console().execute(line);
    } else {
        auto ms = game.world().availableMaps(a.dataDir);
        game.console().execute("map " + (ms.empty() ? std::string("proving_ground") : ms[0]));
        game.console().execute("sv_start " + std::to_string(a.port));
    }
    LOGS_I("core", "dedicated server running; type 'help', 'map <name>', 'sv_start [port]', 'quit'");
    game.logServerStatus();

    // The server ticks at a fixed 60 Hz regardless of console input. stdin is polled with
    // select() so a quiet terminal (still open, no typed line) never stalls the simulation;
    // EOF stops the input polling and the server keeps ticking until 'quit'/signal.
#if defined(_WIN32)
    bool stdinOpen = true;
#else
    bool stdinOpen = true;
#endif
    auto pollStdin = [&](std::string& out) -> int {
        // returns 1 = line read, 0 = no data yet, -1 = EOF/closed
#if defined(_WIN32)
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        if (h == INVALID_HANDLE_VALUE || h == nullptr) return -1;
        // Console input handle: WaitForSingleObject with 0 timeout; a console handle is
        // NOT selectable, so check the event state (keyboard input queues a record).
        if (GetFileType(h) == FILE_TYPE_CHAR) {
            DWORD events = 0;
            if (GetNumberOfConsoleInputEvents(h, &events) == 0) return -1;
            if (events == 0) return 0;
        }
        if (!std::getline(std::cin, out)) return -1;
        return 1;
#else
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(0, &rfds);
        timeval tv{0, 0};
        int r = ::select(1, &rfds, nullptr, nullptr, &tv);
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (!std::getline(std::cin, out)) return -1;
        return 1;
#endif
    };
    auto last = std::chrono::steady_clock::now();
    float accum = 0.0f;
    while (!game.wantsQuit()) {
        if (stdinOpen) {
            std::string line;
            for (int burst = 0; burst < 8; ++burst) {     // drain the queue, but bounded
                int r = pollStdin(line);
                if (r == 1) {
                    if (!trim(line).empty()) game.console().execute(line);
                } else if (r == -1) {
                    stdinOpen = false;
                    break;
                } else {
                    break;
                }
            }
        }
        auto now = std::chrono::steady_clock::now();
        float elapsed = std::chrono::duration<float>(now - last).count();
        last = now;
        if (elapsed > 0.25f) elapsed = 0.25f;             // no spiral after a stall
        accum += elapsed;
        const float step = 1.0f / 60.0f;
        while (accum >= step) {
            game.tick(step);
            accum -= step;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(stdinOpen ? 4 : 8));
    }
    game.shutdown();
    Log::shutdown();
    return 0;
}

} // namespace enc
