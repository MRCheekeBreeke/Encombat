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
    }
    return a;
}

int runClientApp(const LaunchArgs& a) {
    Game game;
    if (!game.init(a.dataDir, false)) { LOGE("game init failed"); return 1; }
    Config cfg; cfg.load(a.dataDir + "/config.ini");
    std::string title = "ENCOMBAT // 2082";
    DisplayMode mode = DisplayMode::Windowed;
    std::string m = lower(cfg.get("video", "mode", "windowed"));
    if (m == "borderless") mode = DisplayMode::Borderless;
    else if (m == "fullscreen") mode = DisplayMode::Fullscreen;
    Window win;
    win.create(cfg.getInt("video","width",1280), cfg.getInt("video","height",720), title, mode);
    g_window = &win;
    if (g_renderer) g_renderer->resize(win.width(), win.height());
    if (!a.execCmd.empty()) game.console().execute(a.execCmd);

    auto last = std::chrono::steady_clock::now();
    while (!game.wantsQuit() && win.pollEvents()) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        game.tick(dt);
        game.render();
        game.handleInput(win.input());
        win.swapBuffers();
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
