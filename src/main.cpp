#include "main.hpp"
#include "core/game.hpp"
#include "core/globals.hpp"
#include "core/window.hpp"
#include "core/renderer.hpp"
#include "core/text.hpp"
#include "core/log.hpp"
#include "core/config.hpp"
#include <chrono>
#include <iostream>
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
        "  --software          force the CPU renderer (default)\n"
        "  --gl                use the OpenGL 3.3 renderer (falls back to software if unavailable)\n"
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
    Config cfg; cfg.load(a.dataDir + "/config.ini");
    bool software = a.useGL ? false : (a.useSoftware || cfg.getBool("video", "software", true));
    if (a.useGL) software = false;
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

    Window win;
    if (!win.create(width, height, title, mode, software, a.dataDir + "/art/icon.png")) {
        if (software) {
            LOGE("software window creation failed");
            return 1;
        }
        LOGE("OpenGL window/context creation failed - falling back to the software renderer");
        software = true;
        win.destroy();
        win = Window();
        if (!win.create(width, height, title, mode, true, a.dataDir + "/art/icon.png")) {
            LOGE("software window creation failed");
            return 1;
        }
    }
    g_window = &win;
    Game game;
    if (!game.init(a.dataDir, false, software)) { LOGE("game init failed"); return 1; }
    g_onWindowResize = [&](int nw, int nh) {
        game.onWindowResize(nw, nh);
    };
    if (g_renderer) g_renderer->resize(win.width(), win.height());
    game.showMenu(MenuScreen::Splash);
    if (mode != DisplayMode::Windowed && win.width() > 0) {
        // The window may have been resized by the fullscreen switch.
        if (g_renderer) g_renderer->resize(win.width(), win.height());
    }
    if (!a.execCmd.empty()) game.console().execute(a.execCmd);
    LOGI("main loop starting (" + std::to_string(win.width()) + "x" + std::to_string(win.height()) + ")",
         "core");

    auto last = std::chrono::steady_clock::now();
    while (!game.wantsQuit() && win.pollEvents()) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        game.handleInput(win.input());
        game.tick(dt);
        game.render();
        if (software && g_renderer) {
            const uint8_t* fb = g_renderer->framebufferRGBA();
            if (fb) win.presentSoftware(g_renderer->width(), g_renderer->height(), fb);
        } else {
            win.swapBuffers();
        }
        win.input().endFrame();
    }
    LOGI("main loop exited", "core");
    g_onWindowResize = nullptr;
    game.shutdown();
    win.destroy();
    g_window = nullptr;
    return 0;
}

int runDedicatedServer(const LaunchArgs& a) {
    if (a.showHelp) { printHelp(); return 0; }
    Game game;
    if (!game.init(a.dataDir, true)) { LOGE("server init failed"); return 1; }
    auto statusFn = [&](const std::vector<std::string>&) -> std::string { return game.console().execute("sv_status"); };
    game.console().registerCommand("status", statusFn, "status — серверная статистика");
    if (!a.execCmd.empty()) {
        for (auto& line : split(a.execCmd, ';')) game.console().execute(line);
    } else {
        auto ms = game.world().availableMaps(a.dataDir);
        game.console().execute("map " + (ms.empty() ? std::string("proving_ground") : ms[0]));
        game.console().execute("sv_start " + std::to_string(a.port));
    }
    LOGI("dedicated server running; type 'help', 'map <name>', 'sv_start [port]', 'quit'");
    std::string line;
    while (!game.wantsQuit()) {
        if (std::getline(std::cin, line)) {
            if (!trim(line).empty()) game.console().execute(line);
        } else {
            game.tick(1.0f / 60.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        game.tick(0.001f);
    }
    game.shutdown();
    return 0;
}

} // namespace enc
