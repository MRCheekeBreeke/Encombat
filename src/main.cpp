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
    }
    return a;
}

int runClientApp(const LaunchArgs& a) {
    Config cfg; cfg.load(a.dataDir + "/config.ini");
    bool software = a.useGL ? false : (a.useSoftware || cfg.getBool("video", "software", true));
    if (a.useGL) software = false;

    std::string title = "ENCOMBAT // 2082";
    DisplayMode mode = DisplayMode::Windowed;
    std::string m = lower(cfg.get("video", "mode", "windowed"));
    if (m == "borderless") mode = DisplayMode::Borderless;
    else if (m == "fullscreen") mode = DisplayMode::Fullscreen;

    // The GL context has to exist before Game::init(): textures, fonts and the renderer's
    // shaders all make GL calls during init (previously the context was created afterwards,
    // so with --gl every GL call hit no-ops and the window stayed black).
    Window win;
    if (!software) {
        if (!win.create(cfg.getInt("video","width",1280), cfg.getInt("video","height",720), title, mode, false)) {
            LOGE("OpenGL window/context creation failed - falling back to the software renderer");
            software = true;
            win.destroy();
            win = Window();
            if (!win.create(cfg.getInt("video","width",1280), cfg.getInt("video","height",720), title, mode, true)) {
                LOGE("software window creation failed");
                return 1;
            }
        }
    }
    g_window = &win;
    Game game;
    if (!game.init(a.dataDir, false, software)) { LOGE("game init failed"); return 1; }
    if (software) {
        if (!win.nativeHandle()) {
            win.create(cfg.getInt("video","width",1280), cfg.getInt("video","height",720), title, mode, true);
            g_window = &win;
        }
    }
    if (g_renderer) g_renderer->resize(win.width(), win.height());
    game.showMenu(MenuScreen::Splash);
    if (!a.execCmd.empty()) game.console().execute(a.execCmd);

    auto last = std::chrono::steady_clock::now();
    while (!game.wantsQuit() && win.pollEvents()) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        game.tick(dt);
        game.handleInput(win.input());
        game.render();
        if (software && g_renderer) {
            const uint8_t* fb = g_renderer->framebufferRGBA();
            if (fb) win.presentSoftware(g_renderer->width(), g_renderer->height(), fb);
        } else {
            win.swapBuffers();
        }
        win.input().endFrame();
    }
    game.shutdown();
    win.destroy();
    g_window = nullptr;
    return 0;
}

int runDedicatedServer(const LaunchArgs& a) {
    Game game;
    if (!game.init(a.dataDir, true)) { LOGE("server init failed"); return 1; }
    auto statusFn = [&](const std::vector<std::string>&) -> std::string { return game.console().execute("sv_status"); };
    game.console().registerCommand("status", statusFn, "status — серверная статистика");
    if (!a.execCmd.empty()) {
        for (auto& line : split(a.execCmd, ';')) game.console().execute(line);
    } else {
        game.console().execute("map " + (game.world().availableMaps(a.dataDir).empty() ? std::string("proving_ground") : game.world().availableMaps(a.dataDir)[0]));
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
