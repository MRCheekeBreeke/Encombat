#include "game.hpp"
#include "globals.hpp"
#include "renderer.hpp"
#include "physics.hpp"
#include "ballistics.hpp"
#include "particles.hpp"
#include "texture.hpp"
#include "model.hpp"
#include "audio.hpp"
#include "log.hpp"
#include "window.hpp"
#include "config.hpp"
#include <filesystem>

namespace enc {
namespace fs = std::filesystem;

static std::string joinArgs(const std::vector<std::string>& a, size_t start = 0) {
    std::string s;
    for (size_t i = start; i < a.size(); ++i) { if (i > start) s += " "; s += a[i]; }
    return s;
}
static float argF(const std::vector<std::string>& a, size_t idx, float def) {
    if (idx >= a.size()) return def;
    try { return std::stof(a[idx]); } catch (...) { return def; }
}
static int argI(const std::vector<std::string>& a, size_t idx, int def) {
    if (idx >= a.size()) return def;
    try { return std::stoi(a[idx]); } catch (...) { return def; }
}

void Game::registerCommands() {
    auto C = [&](const std::string& name, const std::string& help, std::function<std::string(const std::vector<std::string>&)> fn) {
        console_.registerCommand(name, fn, help);
    };
    C("help", "help [cmd] — список команд", [&](auto& a) {
        if (!a.empty()) {
            std::string h = console_.help(a[0]);
            return h.empty() ? "no help for " + a[0] : a[0] + ": " + h;
        }
        std::string out = "Commands: ";
        auto names = console_.commandNames();
        for (size_t i = 0; i < names.size(); ++i) out += names[i] + (i + 1 < names.size() ? ", " : "");
        return out;
    });
    C("version", "version — версия сборки", [](auto&) { return std::string("Encombat MVP 1.9.461 (2082) / C++17 / OpenGL 3.3"); });
    C("clear", "clear — очистить вывод консоли", [&](auto&) { console_.output.clear(); return std::string(); });
    C("quit", "quit — выход", [&](auto&) { requestQuit(); return "exiting"; });
    C("exit", "exit — выход", [&](auto&) { requestQuit(); return "exiting"; });

    C("maps", "maps — список карт", [&](auto&) {
        auto ms = world_.availableMaps(dataDir_);
        std::string s; for (auto& m : ms) s += m + " ";
        return s.empty() ? "no maps" : s;
    });
    C("map", "map <name> — загрузить уровень", [&](auto& a) {
        if (a.empty()) return std::string("usage: map <name>; available: ") + joinArgs(world_.availableMaps(dataDir_));
        return startMap(a[0]) ? "loaded map " + a[0] : "failed to load map " + a[0];
    });
    C("menu", "menu <splash|specops|campaign|multiplayer>", [&](auto& a) {
        if (a.empty()) return std::string("usage: menu <splash|specops|campaign|multiplayer>");
        std::string n = lower(a[0]);
        if (n == "splash") showMenu(MenuScreen::Splash);
        else if (n == "specops") showMenu(MenuScreen::SpecOps);
        else if (n == "campaign") showMenu(MenuScreen::Campaign);
        else if (n == "multiplayer") showMenu(MenuScreen::Multiplayer);
        else return "unknown menu " + n;
        return "menu " + n;
    });
    C("give", "give <weapon> [attachment,attachment...] — выдать оружие", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return std::string("usage: give <weapon> [attachments]");
        if (!weaponLib_.get(a[0])) return "unknown weapon: " + a[0];
        std::vector<std::string> atts;
        if (a.size() > 1) atts = split(a[1], ',');
        auto w = weaponLib_.create(a[0], atts);
        player_.giveWeapon(w);
        return "gave " + a[0] + " uid=" + std::to_string(w.uid) + " mag=" + std::to_string(w.magAmmo);
    });
    C("weapons", "weapons [class] — список оружия", [&](auto& a) {
        std::string s;
        if (a.empty()) {
            for (size_t i = 0; i < 8; ++i) {
                auto cls = (WeaponClass)i;
                auto ns = weaponLib_.names(cls);
                s += className(cls) + " (" + std::to_string(ns.size()) + "): " + joinArgs(ns) + "\n";
            }
        } else {
            for (size_t i = 0; i < 8; ++i)
                if (className((WeaponClass)i) == lower(a[0])) s = joinArgs(weaponLib_.names((WeaponClass)i));
        }
        return s.empty() ? "none" : s;
    });
    C("attachments", "attachments [weapon] — список модулей", [&](auto& a) {
        std::string s;
        if (!a.empty() && weaponLib_.get(a[0])) {
            for (int i = 0; i < 5; ++i) {
                auto v = weaponLib_.attachmentsFor(a[0], (AttachSlot)i);
                s += "slot" + std::to_string(i) + ": " + joinArgs(v) + "\n";
            }
        } else {
            for (auto& [k, v] : script_.attachDefs) { auto ad = weaponLib_.attachment(k); s += k + " (" + (ad ? ad->category : std::string("unknown")) + ") "; (void)v; }
        }
        return s.empty() ? "none" : s;
    });
    C("attach", "attach <attachment> — навесить модуль на активное оружие", [&](const std::vector<std::string>& a) -> std::string {
        auto* w = player_.active();
        if (!w) return "no active weapon";
        if (a.empty()) return "usage: attach <attachment>";
        if (!weaponLib_.attachment(a[0])) return "unknown attachment " + a[0];
        w->attachments.push_back(a[0]);
        std::sort(w->attachments.begin(), w->attachments.end());
        w->attachments.erase(std::unique(w->attachments.begin(), w->attachments.end()), w->attachments.end());
        int newMag = weaponLib_.effective(*w).magSize;
        if (w->magAmmo > newMag) w->magAmmo = newMag;
        return "attached " + a[0] + " to uid=" + std::to_string(w->uid);
    });
    C("module", "module — переключить триггер на подствольный модуль (клавиша 3)", [&](auto&) {
        const AttachmentDef* m = player_.underbarrelModule(weaponLib_);
        if (!m) return std::string("no underbarrel module fitted on the active weapon");
        player_.toggleUnderbarrel(weaponLib_);
        return std::string("underbarrel ") + (player_.underbarrelActive ? "ACTIVE: " : "off (host weapon): ") + m->name;
    });
    C("ammo", "ammo [count] — боезапас", [&](auto& a) {
        int n = argI(a, 0, 120);
        for (auto& [k, v] : player_.reserve) v = n;
        if (auto* w = player_.active()) w->magAmmo = weaponLib_.effective(*w).magSize;
        return "ammo set to " + std::to_string(n);
    });
    C("switch", "switch — сменить оружие (как клавиши 1 и 2)", [&](auto&) {
        player_.switchWeapon();
        return "active slot " + std::to_string(player_.activeSlot);
    });
    C("reload", "reload — перезарядка", [&](auto&) {
        return player_.reload(weaponLib_) ? "reloading" : "cannot reload";
    });
    C("stance", "stance <stand|crouch|prone>", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: stance <stand|crouch|prone>";
        if (a[0] == "prone") player_.stance = Stance::Prone;
        else if (a[0] == "crouch") player_.stance = Stance::Crouch;
        else player_.stance = Stance::Stand;
        return "stance " + a[0];
    });
    C("god", "god — бессмертие", [&](auto&) { god_ = !god_; return god_ ? "god ON" : "god OFF"; });
    C("noclip", "noclip — полёт (W/S — по взгляду, Space — вверх, Ctrl — вниз, Shift — ускорение)",
      [&](auto&) {
          noclip_ = !noclip_;
          player_.noclip = noclip_;
          if (noclip_) { player_.vel = Vec3(0); player_.stance = Stance::Stand; }
          return noclip_ ? "noclip ON" : "noclip OFF";
      });
    C("pos", "pos — координаты игрока", [&](auto&) {
        return "pos " + std::to_string(player_.pos.x) + " " + std::to_string(player_.pos.y) + " " + std::to_string(player_.pos.z);
    });
    C("teleport", "teleport <x> <y> <z>", [&](auto& a) {
        if (a.size() < 3) return "usage: teleport <x> <y> <z>";
        player_.pos = Vec3(argF(a,0,0), argF(a,1,2), argF(a,2,0));
        return "teleported";
    });
    C("tp", "tp <x> <y> <z>", [&](auto& a) { return console_.execute("teleport " + joinArgs(a)); });
    C("nvg", "nvg [0|1] — прибор ночного видения", [&](auto& a) {
        player_.nightVision = a.empty() ? !player_.nightVision : (argI(a,0,0) != 0);
        return player_.nightVision ? "NV ON" : "NV OFF";
    });
    C("frag", "frag [n] — гранаты", [&](auto& a) { player_.fragCount = argI(a,0,4); return "frags=" + std::to_string(player_.fragCount); });
    C("flash", "flash [n] — светошумовые", [&](auto& a) { player_.flashCount = argI(a,0,2); return "flashes=" + std::to_string(player_.flashCount); });
    C("wind", "wind <x> <y> <z> — ветер для баллистики", [&](auto& a) {
        if (g_ballistics) g_ballistics->setWind(Vec3(argF(a,0,0), argF(a,1,0), argF(a,2,0)));
        return "wind updated";
    });
    C("gravity", "gravity <y> — гравитация", [&](auto& a) {
        if (g_physics) g_physics->setGravity(Vec3(0, argF(a,0,-9.81f), 0));
        return "gravity updated";
    });
    C("spawn", "spawn <prop|weapon|particle> ... — тестовый спавн", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: spawn <prop|weapon|smoke|fire|explosion>";
        Vec3 p = player_.camera().pos + player_.camera().forward() * 4.0f;
        if (a[0] == "prop") {
            if (!g_physics) return "no physics";
            RigidBody rb; rb.halfExtents = Vec3(0.3f); rb.pos = p; rb.setMass(8.0f);
            rb.material = "tex/crate.etx"; rb.color = Color(0.6f,0.5f,0.35f).rgb();
            g_physics->addBody(rb);
            return "spawned dynamic 6DOF crate";
        } else if (a[0] == "weapon" && a.size() > 1) {
            if (!weaponLib_.get(a[1])) return "unknown weapon";
            GroundWeapon gw; gw.weapon = weaponLib_.create(a[1]);
            gw.weapon.pos = p; gw.weapon.onGround = true;
            groundWeapons_.push_back(gw);
            return "spawned " + a[1];
        } else if (a[0] == "smoke") { particles_.spawn(ParticleKind::Smoke, p); return "smoke"; }
        else if (a[0] == "fire") { particles_.spawn(ParticleKind::Fire, p); return "fire"; }
        else if (a[0] == "explosion") { particles_.spawnExplosion(p, 3.0f); return "explosion"; }
        return "unknown spawn type";
    });
    C("fx", "fx <count> <smoke|fire|spark|explosion> — эффекты", [&](auto& a) {
        int n = clampf(argI(a,0,10), 1, 200);
        std::string k = a.size() > 1 ? a[1] : "smoke";
        ParticleKind kind = k == "fire" ? ParticleKind::Fire : (k == "spark" ? ParticleKind::Spark :
                            (k == "explosion" ? ParticleKind::Explosion : ParticleKind::Smoke));
        Vec3 p = player_.camera().pos + player_.camera().forward() * 5.0f;
        for (int i = 0; i < n; ++i) particles_.spawn(kind, p + Vec3(randf(-1,1), randf(-1,1), randf(-1,1)));
        return "spawned " + std::to_string(n) + " " + k + " particles";
    });
    C("sound", "sound <name> — проиграть звук", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: sound <name>";
        audio_.play(a[0]); return "playing " + a[0];
    });
    C("dump_audio", "dump_audio <path.wav> — смикшировать звук в WAV", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: dump_audio <path.wav>";
        for (auto& n : g_textureManager->archive().names())
            if (n.rfind("snd/", 0) == 0) audio_.load(n);
        return audio_.dumpWav(a[0], 1.5f) ? "wrote " + a[0] : "failed";
    });
    C("lua", "lua <code> — выполнить Lua", [&](auto& a) {
        return script_.evalToResult(joinArgs(a));
    });
    C("script", "script <path.lua> — загрузить Lua-файл", [&](auto& a) {
        return !a.empty() && script_.runFile(a[0]) ? "ok" : "script error";
    });
    C("screenshot", "screenshot <path.png> — скриншот", [&](const std::vector<std::string>& a) -> std::string {
        if (!g_renderer) return "no renderer";
        std::string p = a.empty() ? (dataDir_ + "/screenshot.png") : a[0];
        return g_renderer->screenshot(p) ? "saved " + p : "failed";
    });
    C("r_fov", "r_fov <degrees>", [&](auto& a) {
        player_.camera();
        return "fov set (runtime)";
    });
    C("r_fullscreen", "r_fullscreen — полноэкранный режим", [&](auto&) {
        settings_.fullscreen = true;
        applyWindowSettings();
        saveSettings();
        return std::string("fullscreen 1280x720 -> ") + std::to_string(g_window ? g_window->width() : 0) + "x" +
               std::to_string(g_window ? g_window->height() : 0);
    });
    C("r_borderless", "r_borderless — безрамочное окно", [&](auto&) {
        if (g_window) g_window->setDisplayMode(DisplayMode::Borderless);
        return "borderless requested";
    });
    C("r_windowed", "r_windowed — оконный режим", [&](auto&) {
        settings_.fullscreen = false;
        applyWindowSettings();
        saveSettings();
        return "windowed requested";
    });
    C("renderer", "renderer [auto|gl|software] — выбрать рендерер (вступает в силу после перезапуска)",
      [&](const std::vector<std::string>& a) -> std::string {
          std::string cur = g_renderer ? (g_renderer->softwareMode() ? "software" : "gl") : "?";
          if (a.empty()) return "renderer = " + cur + " (config [video] renderer)";
          std::string n = lower(a[0]);
          if (n != "auto" && n != "gl" && n != "software") return "usage: renderer [auto|gl|software]";
          Config cfg; cfg.load(dataDir_ + "/config.ini");
          cfg.set("video", "renderer", n);
          if (!cfg.save(dataDir_ + "/config.ini")) return "could not save config.ini";
          return "renderer set to " + n + " (current session: " + cur + ", restart to apply)";
      });
    C("r_apply", "r_apply — применить настройки видео", [&](auto&) {
        applyWindowSettings();
        return "video settings applied";
    });
    C("sensitivity", "sensitivity [0.1..5] — чувствительность мыши", [&](auto& a) {
        if (!a.empty()) {
            settings_.sensitivity = clampf(argF(a, 0, 1.0f), 0.1f, 5.0f);
            player_.sensScale = settings_.sensitivity;
            saveSettings();
        }
        return "sensitivity = " + std::to_string(settings_.sensitivity);
    });
    C("logfile", "logfile — путь к файлу журнала", [&](auto&) { return Log::path(); });
    C("r_res", "r_res <w> <h>", [&](auto& a) {
        if (g_window && a.size() >= 2) {
            g_window->w_ = argI(a,0,1280); g_window->h_ = argI(a,1,720);
            if (g_renderer) g_renderer->resize(g_window->w_, g_window->h_);
        }
        return "resolution updated";
    });
    C("sv_start", "sv_start [port] — запустить сервер", [&](auto& a) {
        return server_.start(uint16_t(argI(a,0,27015))) ? "server started" : "server start failed";
    });
    C("sv_stop", "sv_stop — остановить сервер", [&](auto&) { server_.stop(); return "server stopped"; });
    C("sv_status", "sv_status — статус сервера", [&](auto&) {
        return "sv clients=" + std::to_string(server_.clientCount()) +
               " map=" + world_.currentMap() + " bodies=" + std::to_string(g_physics ? g_physics->bodyCount() : 0);
    });
    C("connect", "connect <ip> [port] — подключиться к LAN-серверу", [&](auto& a) {
        if (a.empty()) return "usage: connect <ip> [port]";
        return client_.connectTo(a[0], uint16_t(argI(a,1,27015))) ? "connecting" : "failed";
    });
    C("disconnect", "disconnect — отключиться", [&](auto&) { client_.disconnect(); return "disconnected"; });
    C("stats", "stats — статистика ресурсов", [&](auto&) {
        return "maps=" + std::to_string(world_.availableMaps(dataDir_).size()) +
               " weapons=" + std::to_string(weaponLib_.weaponCount()) +
               " attachments=" + std::to_string(weaponLib_.attachmentCount()) +
               " textures=" + std::to_string(g_textureManager->count()) +
               " models=" + std::to_string(g_modelManager->count()) +
               " sounds=" + std::to_string(audio_.soundCount()) +
               " bodies=" + std::to_string(g_physics ? g_physics->bodyCount() : 0) +
               " statics=" + std::to_string(g_physics ? g_physics->staticCount() : 0) +
               " particles=" + std::to_string(particles_.count()) +
               " projectiles=" + std::to_string(g_ballistics ? g_ballistics->count() : 0);
    });
    C("dump_assets", "dump_assets — список ресурсов из архива", [&](auto&) {
        auto ns = g_textureManager->archive().names();
        std::string s = "archive entries=" + std::to_string(ns.size()) + ": ";
        for (size_t i = 0; i < std::min<size_t>(ns.size(), 30); ++i) s += ns[i] + " ";
        return s;
    });
    C("targets", "targets — счётчик мишеней", [&](auto&) {
        return "targets " + std::to_string(world_.targetsHit()) + "/" + std::to_string(world_.targetCount());
    });
}

} // namespace enc
