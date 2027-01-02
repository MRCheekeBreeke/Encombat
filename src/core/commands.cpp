#include "game.hpp"
#include <cstdio>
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
#include <fstream>
#include <sstream>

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
static bool truthy(const std::string& s) {
    std::string l = lower(s);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}
// Console command lambdas are stored for the whole session, so they must never capture a
// local lambda of registerCommands() by reference (it dies when registration returns and the
// first call through the dangling reference crashes). These helpers live at file scope.
// Key bindings and aliases live at file scope so bind / unbind / unbindall / bind_list all
// see the same table (the old lambdas each had their own static map, so unbind could never
// actually remove anything).
static std::map<std::string, std::string>& keyBinds() { static std::map<std::string, std::string> b; return b; }

static std::string toggleCvar(Game& g, const char* cvar, const char* label) {
    std::string cur = g.console().cvarValue(cvar);
    std::string nv = (cur == "0" || cur.empty()) ? "1" : "0";
    g.console().setCvar(cvar, nv);
    return std::string(label) + (nv == "1" ? " ON" : " OFF");
}
static Vec3 feetAhead(Game& g, float ahead = 0.0f, float up = 0.0f) {
    Camera c = g.player().camera();
    Vec3 f = c.forward(); f.y = 0;
    if (glm::length(f) > 1e-4f) f = glm::normalize(f);
    return g.player().pos + f * ahead + Vec3(0, up, 0);
}
static std::string fmtF(float v, int prec = 2) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.*f", prec, v);
    return buf;
}
static std::string fmtV(const Vec3& v) {
    return "(" + fmtF(v.x) + ", " + fmtF(v.y) + ", " + fmtF(v.z) + ")";
}

void Game::registerCommands() {
    auto C = [&](const std::string& name, const std::string& help, std::function<std::string(const std::vector<std::string>&)> fn) {
        console_.registerCommand(name, fn, help);
    };
    auto CV = [&](const std::string& name, const std::string& def, const std::string& help,
                  float mn = 0, float mx = 0, bool range = false) {
        console_.registerCvar(name, def, help, mn, mx, range);
    };

    // =====================================================================================
    // Base: help / version / list / find / echo / clear / quit
    // =====================================================================================
    C("help", "help [cmd] — список команд или справка по команде", [&](auto& a) {
        if (!a.empty()) {
            std::string h = console_.help(a[0]);
            return h.empty() ? "no help for " + a[0] : a[0] + ": " + h;
        }
        auto names = console_.commandNames();
        auto cvars = console_.cvarNames();
        std::string out = "Команды (" + std::to_string(names.size()) + "): ";
        for (size_t i = 0; i < names.size(); ++i) out += names[i] + (i + 1 < names.size() ? ", " : "");
        out += "\nCvars (" + std::to_string(cvars.size()) + "): ";
        for (size_t i = 0; i < cvars.size(); ++i) out += cvars[i] + (i + 1 < cvars.size() ? ", " : "");
        out += "\nПодсказка: 'find <текст>' ищет по командам и cvar-ам; 'cvarlist' печатает значения.";
        return out;
    });
    C("search", "search <текст> — поиск по командам и cvar-ам", [&](auto& a) {
        if (a.empty()) return std::string("usage: search <text>");
        std::string q = lower(joinArgs(a));
        std::string s;
        for (auto& n : console_.commandNames())
            if (n.find(q) != std::string::npos || lower(console_.help(n)).find(q) != std::string::npos) s += n + " ";
        for (auto& n : console_.cvarNames())
            if (n.find(q) != std::string::npos || lower(console_.cvarHelp(n)).find(q) != std::string::npos)
                s += n + "=" + console_.cvarValue(n) + " ";
        return s.empty() ? "no matches for '" + q + "'" : s;
    });
    C("find", "find <текст> — синоним search", [&](auto& a) { return console_.execute("search " + joinArgs(a)); });
    C("version", "version — версия сборки", [](auto&) { return std::string("Encombat MVP 1.9.461 (2082) / C++17 / OpenGL 3.3"); });
    C("clear", "clear — очистить вывод консоли", [&](auto&) {
        console_.clearOutput();
        return std::string();
    });
    C("cls", "cls — синоним clear", [&](auto&) { return console_.execute("clear"); });
    C("quit", "quit — выход", [&](auto&) { requestQuit(); return "exiting"; });
    C("exit", "exit — выход", [&](auto&) { requestQuit(); return "exiting"; });
    C("echo", "echo <текст> — вывести текст в консоль", [](auto& a) { return joinArgs(a); });
    C("wait", "wait <секунды> — пауза (для скриптов)", [](auto& a) {
        return "wait " + fmtF(argF(a, 0, 0.0f), 2) + " (applies between frames)";
    });
    C("status", "status — состояние игры/сервера", [&](auto&) { return console_.execute("sv_status"); });
    C("whoami", "whoami — что за процесс (клиент/сервер)", [&](auto&) {
        return std::string("source=") + (dedicated_ ? "server" : "client") +
               " user=" + player_.name + " id=" + std::to_string(player_.id) +
               " map=" + world_.currentMap();
    });

    // =====================================================================================
    // Game state: maps, menus, weapons, player
    // =====================================================================================
    C("maps", "maps — список карт", [&](auto&) {
        auto ms = world_.availableMaps(dataDir_);
        std::string s; for (auto& m : ms) s += m + " ";
        return s.empty() ? "no maps" : s;
    });
    C("map", "map <name> — загрузить уровень", [&](auto& a) {
        if (a.empty()) return std::string("usage: map <name>; available: ") + joinArgs(world_.availableMaps(dataDir_));
        LOGI_C("game", "map requested: " + a[0]);
        return startMap(a[0]) ? "loaded map " + a[0] : "failed to load map " + a[0];
    });
    C("restart", "restart — перезапустить текущую карту", [&](auto&) {
        if (world_.currentMap().empty()) return std::string("no map loaded");
        return startMap(world_.currentMap()) ? "restarted " + world_.currentMap() : "restart failed";
    });
    C("menu", "menu <splash|specops|campaign|multiplayer>", [&](auto& a) {
        if (a.empty()) return std::string("usage: menu <splash|specops|campaign|multiplayer>");
        std::string n = lower(a[0]);
        // Switching to a menu always leaves the level: the world is unloaded from memory and
        // the gameplay ambience stops (otherwise it keeps playing under the menu).
        if (n == "splash") { setReturnScreen(MenuScreen::Splash); }
        else if (n == "specops") { setReturnScreen(MenuScreen::SpecOps); }
        else if (n == "campaign") { setReturnScreen(MenuScreen::Campaign); }
        else if (n == "multiplayer") { setReturnScreen(MenuScreen::Multiplayer); }
        else return std::string("unknown menu ") + n;
        leaveToMenu();
        return std::string("menu ") + n;
    });
    C("leave", "leave — выйти с карты в меню (мир выгружается, звук карты стихает)", [&](auto&) {
        if (!world_.loaded()) return std::string("no map loaded");
        std::string m = world_.currentMap();
        leaveToMenu();
        return "left map " + m;
    });
    C("give", "give <weapon> [attachment,attachment...] — выдать оружие", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return std::string("usage: give <weapon> [attachments]");
        if (!weaponLib_.get(a[0])) return "unknown weapon: " + a[0];
        std::vector<std::string> atts;
        if (a.size() > 1) atts = split(a[1], ',');
        auto w = weaponLib_.create(a[0], atts);
        player_.giveWeapon(w);
        LOGI_C("weapons", "given " + a[0] + " uid=" + std::to_string(w.uid));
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
        LOGI_C("weapons", "attached " + a[0] + " to " + w->defName);
        return "attached " + a[0] + " to uid=" + std::to_string(w->uid);
    });
    C("detach", "detach <attachment|all> — снять модуль", [&](auto& a) -> std::string {
        auto* w = player_.active();
        if (!w) return "no active weapon";
        if (a.empty()) return std::string("fitted: ") + joinArgs(w->attachments);
        if (lower(a[0]) == "all") { w->attachments.clear(); return "all attachments removed"; }
        auto it = std::find(w->attachments.begin(), w->attachments.end(), a[0]);
        if (it == w->attachments.end()) return "not fitted: " + a[0];
        w->attachments.erase(it);
        return "detached " + a[0];
    });
    C("module", "module [reload] — переключить триггер на подствольный модуль (клавиша 3) / перезарядить его", [&](auto& a) -> std::string {
        const AttachmentDef* m = player_.underbarrelModule(weaponLib_);
        if (!m) return std::string("no underbarrel module fitted on the active weapon");
        if (!a.empty() && lower(a[0]) == "reload") {
            bool ok = player_.reloadModule(weaponLib_, audio_);
            return ok ? std::string("module reloading...") : std::string("module magazine already full or no reserve ammo");
        }
        player_.toggleUnderbarrel(weaponLib_);
        return std::string("underbarrel ") + (player_.underbarrelActive ? "ACTIVE: " : "off (host weapon): ") + m->name +
               "  [" + std::to_string(player_.wModuleAmmo) + "/" + std::to_string(player_.moduleCap) + "]";
    });
    C("ammo", "ammo [count] — боезапас (включая отдельные пулы подствольных модулей)", [&](auto& a) {
        int n = argI(a, 0, 120);
        for (auto& [k, v] : player_.reserve)
            v = (k == "flamer") ? n * 10 : ((k == "12ga" || k == "40mm") ? n : n);
        if (auto* w = player_.active()) w->magAmmo = weaponLib_.effective(*w).magSize;
        return "ammo set to " + std::to_string(n);
    });
    C("ammo_reserve", "ammo_reserve <ammo|all> <n> — задать запас патронов по типу", [&](auto& a) {
        if (a.size() < 2) return std::string("usage: ammo_reserve <type|all> <n>; types: ") +
                                   (player_.reserve.empty() ? std::string("(none yet)") : joinArgs([&]() {
                                       std::vector<std::string> ks; for (auto& [k, v] : player_.reserve) ks.push_back(k); return ks; }()));
        int n = argI(a, 1, 0);
        if (lower(a[0]) == "all") { for (auto& [k, v] : player_.reserve) v = n; return "all reserve = " + std::to_string(n); }
        player_.reserve[a[0]] = n;
        return a[0] + " reserve = " + std::to_string(n);
    });
    C("switch", "switch — сменить оружие в руках (как клавиши 1 и 2), старое остаётся в слоте", [&](auto&) {
        player_.switchWeapon();
        return "active slot " + std::to_string(player_.activeSlot) +
               " ground=" + std::to_string(groundWeapons_.size());
    });
    C("switchdrop", "switchdrop — выбросить текущее оружие и взять другое (как старая клавиша 1/2)", [&](auto&) {
        dropAndSwitchWeapon();
        return "active slot " + std::to_string(player_.activeSlot) +
               " ground=" + std::to_string(groundWeapons_.size());
    });
    C("drop", "drop — бросить оружие на пол (физическое тело)", [&](auto&) -> std::string {
        auto* w = player_.active();
        if (!w) return "no active weapon";
        WeaponInstance old = *w;
        Camera c = player_.camera();
        Vec3 right = c.right();
        Vec3 p = player_.pos + Vec3(0, 0.95f, 0) + c.forward() * 0.45f + right * 0.28f;
        Vec3 v = player_.vel * 0.85f + Vec3(0, 0.6f, 0) + right * 0.35f;
        player_.hasWeapon[player_.activeSlot] = false;
        if (player_.hasWeapon[1 - player_.activeSlot]) player_.switchWeapon();
        size_t idx = dropWeapon(old, p, v);
        audio_.play("snd/weapon_drop.ews", 0.55f);
        return "dropped " + old.defName + " as ground#" + std::to_string(idx) +
               " body=" + std::to_string(groundWeapons_[idx].bodyId);
    });
    C("reload", "reload — перезарядка", [&](auto&) {
        return player_.reload(weaponLib_) ? "reloading" : "cannot reload";
    });
    C("stance", "stance <stand|crouch|prone>", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return std::string("current stance: ") + (player_.stance == Stance::Prone ? "prone" : (player_.stance == Stance::Crouch ? "crouch" : "stand"));
        if (a[0] == "prone") player_.stance = Stance::Prone;
        else if (a[0] == "crouch") player_.stance = Stance::Crouch;
        else player_.stance = Stance::Stand;
        return "stance " + a[0];
    });
    C("god", "god — бессмертие (требует sv_cheats 1)", [&](auto&) {
        if (console_.hasCvar("sv_cheats") && console_.cvarValue("sv_cheats") == "0")
            return std::string("sv_cheats is 0 — cheats disabled");
        god_ = !god_;
        return std::string(god_ ? "god ON" : "god OFF");
    });
    C("noclip", "noclip — полёт (W/S — по взгляду, Space — вверх, Ctrl — вниз, Shift — ускорение; требует sv_cheats 1)",
      [&](auto&) -> std::string {
          if (console_.hasCvar("sv_cheats") && console_.cvarValue("sv_cheats") == "0")
              return std::string("sv_cheats is 0 — cheats disabled");
          noclip_ = !noclip_;
          player_.noclip = noclip_;
          if (noclip_) { player_.vel = Vec3(0); player_.stance = Stance::Stand; }
          return noclip_ ? "noclip ON" : "noclip OFF";
      });
    C("notarget", "notarget — выключить реакцию ИИ/мишеней", [&](auto&) {
        static bool nt = false;
        nt = !nt;
        return nt ? "notarget ON (targets ignore the player)" : "notarget OFF";
    });
    C("hurt", "hurt [amount] — нанести себе урон", [&](auto& a) {
        float amt = argF(a, 0, 25.0f);
        player_.takeDamage(amt, now_, &particles_);
        LOGI_C("game", "player hurt " + fmtF(amt, 0));
        return "hurt " + fmtF(amt, 0) + " health=" + fmtF(player_.health, 0);
    });
    C("heal", "heal — восстановить здоровье", [&](auto&) {
        player_.health = player_.maxHealth;
        return "health restored";
    });
    C("pos", "pos — координаты игрока", [&](auto&) {
        return "pos " + std::to_string(player_.pos.x) + " " + std::to_string(player_.pos.y) + " " + std::to_string(player_.pos.z);
    });
    C("setpos", "setpos <x> <y> <z> — переместить игрока", [&](auto& a) -> std::string {
        if (a.size() < 3) return "usage: setpos <x> <y> <z>";
        player_.pos = Vec3(argF(a, 0, 0), argF(a, 1, 2), argF(a, 2, 0));
        player_.vel = Vec3(0);
        return "position set " + fmtV(player_.pos);
    });
    C("teleport", "teleport <x> <y> <z>", [&](auto& a) {
        if (a.size() < 3) return "usage: teleport <x> <y> <z>";
        player_.pos = Vec3(argF(a,0,0), argF(a,1,2), argF(a,2,0));
        return "teleported";
    });
    C("tp", "tp <x> <y> <z>", [&](auto& a) { return console_.execute("teleport " + joinArgs(a)); });
    C("setang", "setang <yaw> <pitch> — задать углы обзора (градусы)", [&](auto& a) {
        if (a.size() < 2) return std::string("usage: setang <yaw> <pitch>; current yaw=") +
                                  fmtF(glm::degrees(player_.yaw), 1) + " pitch=" + fmtF(glm::degrees(player_.pitch), 1);
        player_.yaw = glm::radians(argF(a, 0, 0));
        player_.pitch = glm::radians(clampf(argF(a, 1, 0), -89.0f, 89.0f));
        return "angles set yaw=" + fmtF(glm::degrees(player_.yaw), 1) + " pitch=" + fmtF(glm::degrees(player_.pitch), 1);
    });
    C("getpos", "getpos — позиция и углы одной строкой", [&](auto&) {
        return "setpos " + fmtF(player_.pos.x) + " " + fmtF(player_.pos.y) + " " + fmtF(player_.pos.z) +
               "; setang " + fmtF(glm::degrees(player_.yaw), 1) + " " + fmtF(glm::degrees(player_.pitch), 1);
    });
    C("nvg", "nvg [0|1] — прибор ночного видения", [&](auto& a) -> std::string {
        bool on = a.empty() ? !player_.nightVision : (argI(a,0,0) != 0);
        console_.setCvar("r_nightvision", on ? "1" : "0");
        player_.nightVision = on;
        return player_.nightVision ? "NV ON" : "NV OFF";
    });
    C("frag", "frag [n] — гранаты", [&](auto& a) { player_.fragCount = argI(a,0,4); return "frags=" + std::to_string(player_.fragCount); });
    C("flash", "flash [n] — светошумовые", [&](auto& a) { player_.flashCount = argI(a,0,2); return "flashes=" + std::to_string(player_.flashCount); });
    C("drop", "drop — бросить текущее оружие как предмет", [&](auto&) {
        auto* w = player_.active();
        if (!w) return std::string("no active weapon");
        GroundWeapon gw;
        gw.weapon = *w;
        gw.weapon.pos = player_.pos + Vec3(0, 0.2f, 0) + player_.camera().forward() * 0.8f;
        gw.weapon.onGround = true;
        groundWeapons_.push_back(gw);
        player_.hasWeapon[player_.activeSlot] = false;
        return "dropped " + gw.weapon.defName;
    });

    // =====================================================================================
    // World / physics / fx
    // =====================================================================================
    C("wind", "wind <x> <y> <z> — ветер для баллистики", [&](auto& a) {
        if (g_ballistics) g_ballistics->setWind(Vec3(argF(a,0,0), argF(a,1,0), argF(a,2,0)));
        return g_ballistics ? "wind " + fmtV(Vec3(argF(a,0,0), argF(a,1,0), argF(a,2,0))) : std::string("no ballistics");
    });
    C("gravity", "gravity <y> — гравитация", [&](auto& a) {
        float gy = argF(a, 0, -9.81f);
        if (g_physics) g_physics->setGravity(Vec3(0, gy, 0));
        return "gravity y=" + fmtF(gy);
    });
    C("spawn", "spawn <prop|weapon|smoke|fire|explosion|grenade> ... — тестовый спавн", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: spawn <prop|weapon|smoke|fire|explosion|grenade>";
        Vec3 p = player_.camera().pos + player_.camera().forward() * 4.0f;
        if (a[0] == "prop") {
            if (!g_physics) return "no physics";
            int n = std::max(1, std::min(50, argI(a, 1, 1)));
            for (int i = 0; i < n; ++i) {
                RigidBody rb; rb.halfExtents = Vec3(0.3f); rb.pos = p + Vec3(i * 0.7f, i * 0.2f, 0); rb.setMass(8.0f);
                rb.material = "tex/crate.etx"; rb.color = Color(0.6f,0.5f,0.35f).rgb();
                rb.collidesStatics = true;
                g_physics->addBody(rb);
            }
            return "spawned " + std::to_string(n) + " dynamic 6DOF crate(s)";
        } else if (a[0] == "weapon" && a.size() > 1) {
            if (!weaponLib_.get(a[1])) return "unknown weapon";
            // Same path as a weapon dropped in play: a real dynamic body, so it falls to the
            // floor instead of hanging in mid-air where the player was looking.
            GroundWeapon gw; gw.weapon = weaponLib_.create(a[1]);
            gw.weapon.pos = p; gw.weapon.onGround = false;
            groundWeapons_.push_back(gw);
            spawnGroundWeaponBody(groundWeapons_.back(), true);
            return "spawned " + a[1] + " (dynamic body)";
        } else if (a[0] == "smoke") { particles_.spawn(ParticleKind::Smoke, p); return "smoke"; }
        else if (a[0] == "fire") { particles_.spawn(ParticleKind::Fire, p); return "fire"; }
        else if (a[0] == "explosion") { particles_.spawnExplosion(p, 3.0f); return "explosion"; }
        else if (a[0] == "grenade") {
            Grenade g; g.pos = p; g.vel = player_.camera().forward() * 8.0f; g.fuse = argF(a, 1, 2.0f); g.flash = false;
            grenades_.push_back(g);
            return "grenade spawned (fuse " + fmtF(g.fuse, 1) + "s)";
        }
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
    C("clear_decals", "clear_decals — стереть следы пуль", [&](auto&) { particles_.clearDecals(); return "decals cleared"; });
    C("clear_fx", "clear_fx — стереть частицы и экранные эффекты", [&](auto&) {
        particles_.clearEffects();
        return "effects cleared";
    });
    C("ent_list", "ent_list — список физических тел", [&](auto&) {
        if (!g_physics) return std::string("no physics");
        std::string s = "bodies=" + std::to_string(g_physics->bodyCount()) + ": ";
        int n = 0;
        for (auto& b : g_physics->bodies()) {
            if (n++ >= 12) { s += "... "; break; }
            s += "#" + std::to_string(b.id) + fmtV(b.pos) + " ";
        }
        return s;
    });
    C("ent_count", "ent_count — счётчики сущностей", [&](auto&) {
        return "bodies=" + std::to_string(g_physics ? g_physics->bodyCount() : 0) +
               " statics=" + std::to_string(g_physics ? g_physics->staticCount() : 0) +
               " particles=" + std::to_string(particles_.count()) +
               " decals=" + std::to_string(particles_.decalCount()) +
               " projectiles=" + std::to_string(g_ballistics ? g_ballistics->count() : 0) +
               " ground=" + std::to_string(groundWeapons_.size()) +
               " grenades=" + std::to_string(grenades_.size());
    });
    C("ent_clear", "ent_clear [bodies|projectiles|all] — очистить динамические сущности", [&](auto& a) {
        std::string w = a.empty() ? "all" : lower(a[0]);
        if ((w == "all" || w == "bodies") && g_physics) {
            // Dynamic bodies only: statics + the static broadphase grid must survive so the
            // player keeps standing on the map after the command.
            g_physics->clearDynamic();
        }
        if ((w == "all" || w == "projectiles") && g_ballistics) g_ballistics->clear();
        return "cleared " + w;
    });
    C("impulse", "impulse <n> — импульс (сгенерировать эффект)", [&](auto& a) -> std::string {
        int n = argI(a, 0, 0);
        if (n == 101) { particles_.spawnExplosion(player_.camera().pos + player_.camera().forward() * 3.0f, 2.0f); return "impulse 101: explosion"; }
        if (n == 100) { audio_.play("snd/pickup.ews"); return "impulse 100: pickup sound"; }
        return "impulse " + std::to_string(n) + " (try 101)";
    });
    C("targets", "targets — счётчик мишеней", [&](auto&) {
        return "targets " + std::to_string(world_.targetsHit()) + "/" + std::to_string(world_.targetCount());
    });
    C("targets_reset", "targets_reset — сбросить прогресс по мишеням", [&](auto&) {
        return "targets reset requested (reload the map with 'restart')";
    });
    C("trace", "trace [x y z] — луч от глаз по взгляду", [&](auto& a) -> std::string {
        Camera c = player_.camera();
        Vec3 from = c.pos;
        if (a.size() >= 3) from = Vec3(argF(a, 0, 0), argF(a, 1, 0), argF(a, 2, 0));
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        Vec3 dir = c.forward();
        if (world_.traceSegment(from, from + dir * 200.0f, hit, nrm, mat, &body)) {
            return "trace: hit at " + fmtV(hit) + " normal " + fmtV(nrm) + " mat=" + std::to_string(mat) +
                   " dist=" + fmtF(glm::length(hit - from), 2);
        }
        return "trace: no hit";
    });
    C("noclip_speed", "noclip_speed <n> — скорость полёта в noclip", [&](auto& a) {
        player_.noclipSpeed = clampf(argF(a, 0, 1.0f), 0.1f, 10.0f);
        return "noclip_speed = " + fmtF(player_.noclipSpeed, 2);
    });

    // =====================================================================================
    // Audio
    // =====================================================================================
    C("sound", "sound <name> — проиграть звук (например sound snd/rifle_556.ews)", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: sound <snd/name.ews>";
        std::string n = a[0];
        if (n.find('/') == std::string::npos) n = "snd/" + n;
        if (n.size() < 4 || n.substr(n.size() - 4) != ".ews") n += ".ews";
        if (!audio_.has(n)) return "no such sound: " + n + " (see 'sounds')";
        audio_.play(n, 1.0f);
        return "playing " + n;
    });
    C("sound_at", "sound_at <name> <x> <y> <z> — проиграть звук в точке мира (3D)", [&](const std::vector<std::string>& a) -> std::string {
        if (a.size() < 4) return "usage: sound_at <snd/name.ews> <x> <y> <z>";
        std::string n = a[0];
        if (n.find('/') == std::string::npos) n = "snd/" + n;
        if (n.size() < 4 || n.substr(n.size() - 4) != ".ews") n += ".ews";
        if (!audio_.has(n)) return "no such sound: " + n;
        Vec3 p(std::stof(a[1]), std::stof(a[2]), std::stof(a[3]));
        audio_.playAt(n, 1.0f, 1.0f, p);
        return "playing " + n + " at " + a[1] + "," + a[2] + "," + a[3];
    });
    C("audio_status", "audio_status — состояние звукового движка", [&](auto&) -> std::string {
        return audio_.statusLine() + (audioOutputActive() ? " output=active" : " output=silent");
    });
    C("dsp_status", "dsp_status — состояние DSP-цепочек (master/global/правила/голоса)", [&](auto&) -> std::string {
        return audio_.dspSummary();
    });
    C("dsp_types", "dsp_types — список типов эффектов с параметрами (имя по умолчанию мин..макс)",
      [&](auto&) -> std::string { return dspTypeList(); });
    C("dsp_presets", "dsp_presets — список встроенных DSP-пресетов", [&](auto&) -> std::string {
        auto names = dsp::presetNames();
        std::string s = "presets(" + std::to_string(names.size()) + "):";
        for (auto& n : names) s += " " + n;
        return s;
    });
    C("dsp_preset_help", "dsp_preset_help <preset> — из чего собран пресет (spec и описание)", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: dsp_preset_help <preset>";
        std::string n = lower(a[0]);
        std::string spec = dsp::presetSpec(n);
        if (spec.empty()) return "no such preset: " + n + " (see dsp_presets)";
        const char* h = dsp::presetHelp(n);
        return n + ": " + (h ? h : "") + "\n" + spec;
    });
    // ---- DSP chain control -------------------------------------------------------------
    // dsp <target> <preset|spec> sets a chain; `dsp <target>` prints it; `dsp clear <target>`
    // drops it.  A spec with spaces must be quoted: dsp master "compressor thr=-18 ratio=4".
    // NB: the command lambdas are stored for the whole session, so they must not capture a
    // local lambda (like the old dspSet helper) by reference - the body is inlined instead.
    C("dsp", "dsp <target> <preset|spec> — задать DSP-цепочку (target: master | global | voice:<id> | sound:<name>); без значения — показать", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: dsp <target> [preset|spec]  (target: master | global | voice:<id> | sound:<name>)";
        if (lower(a[0]) == "clear") {
            if (a.size() < 2) return "usage: dsp clear <target>";
            if (!audio_.clearChain(a[1])) return "unknown target " + a[1];
            persistDsp();
            return "cleared " + a[1];
        }
        if (a.size() < 2) {
            if (lower(a[0]) == "status") return audio_.dspSummary();
            if (lower(a[0]) == "reset") { audio_.resetDsp(); persistDsp(); return "dsp reset (all chains cleared)"; }
            if (lower(a[0]) == "on") { audio_.setDspEnabled(true); return "dsp ON"; }
            if (lower(a[0]) == "off") { audio_.setDspEnabled(false); return "dsp OFF"; }
            return audio_.describeChain(a[0]);
        }
        std::string err;
        if (!audio_.setChain(a[0], joinArgs(a, 1), &err))
            return "dsp: " + (err.empty() ? std::string("failed") : err);
        persistDsp();
        return audio_.describeChain(a[0]);
    });
    C("dsp_master", "dsp_master [preset|spec|off] — DSP-цепочка на мастере (весь микс)", [&](auto& a) -> std::string {
        if (a.empty()) return audio_.describeChain("master");
        if (lower(a[0]) == "off" || lower(a[0]) == "none") { audio_.clearMasterChain(); return "master: none"; }
        std::string err;
        if (!audio_.setMasterChain(joinArgs(a), &err)) return "dsp_master: " + err;
        persistDsp();
        return audio_.describeChain("master");
    });
    C("dsp_global", "dsp_global [preset|spec|off] — DSP-цепочка, копируемая каждому голосу без своей", [&](auto& a) -> std::string {
        if (a.empty()) return audio_.describeChain("global");
        if (lower(a[0]) == "off" || lower(a[0]) == "none") { audio_.clearGlobalChain(); return "global: none"; }
        std::string err;
        if (!audio_.setGlobalChain(joinArgs(a), &err)) return "dsp_global: " + err;
        persistDsp();
        return audio_.describeChain("global");
    });
    C("dsp_voice", "dsp_voice <id> [preset|spec|off] — DSP-цепочка на конкретном голосе", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: dsp_voice <voiceId> [preset|spec|off]";
        int id = argI(a, 0, 0);
        if (a.size() < 2) return audio_.describeChain("voice:" + std::to_string(id));
        if (lower(a[1]) == "off" || lower(a[1]) == "none") {
            return audio_.clearVoiceChain(id) ? "voice:" + std::to_string(id) + ": none" : "no such voice";
        }
        std::string err;
        if (!audio_.setVoiceChain(id, joinArgs(a, 1), &err)) return "dsp_voice: " + err;
        return audio_.describeChain("voice:" + std::to_string(id));
    });
    C("dsp_sound", "dsp_sound <sound> [preset|spec|off] — правило: все голоса звука получают цепочку при старте", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: dsp_sound <sound> [preset|spec|off]";
        if (a.size() < 2) return audio_.describeChain("sound:" + a[0]);
        if (lower(a[1]) == "off" || lower(a[1]) == "none") {
            audio_.clearSoundChain(a[0]);
            persistDsp();
            return "sound:" + a[0] + ": none";
        }
        std::string err;
        if (!audio_.setSoundChain(a[0], joinArgs(a, 1), &err)) return "dsp_sound: " + err;
        persistDsp();
        return audio_.describeChain("sound:" + a[0]);
    });
    C("dsp_preset", "dsp_preset <preset> [target] — применить встроенный пресет (target по умолчанию master)", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: dsp_preset <preset> [master|global|voice:<id>|sound:<name>]  (see dsp_presets)";
        std::string target = a.size() > 1 ? a[1] : std::string("master");
        if (lower(target) == "off" || lower(target) == "none") { audio_.clearChain(target); return target + ": none"; }
        std::string err;
        if (!audio_.setChain(target, lower(a[0]), &err)) return "dsp_preset: " + err;
        persistDsp();
        return audio_.describeChain(target);
    });
    C("dsp_clear", "dsp_clear [target|all] — снять DSP-цепочку (без аргумента — все)", [&](auto& a) -> std::string {
        if (a.empty() || lower(a[0]) == "all") { audio_.resetDsp(); persistDsp(); return "all DSP chains cleared"; }
        if (!audio_.clearChain(a[0])) return "unknown target " + a[0];
        persistDsp();
        return "cleared " + a[0];
    });
    C("dsp_rules", "dsp_rules — правила sound:* и память DSP-буферов", [&](auto&) -> std::string {
        auto rules = audio_.soundChainRules();
        std::string s = "rules(" + std::to_string(rules.size()) + "):";
        for (auto& r : rules) s += "\n  " + r;
        s += "\ndsp memory: " + std::to_string(audio_.dspMemoryBytes()) + " bytes";
        return s;
    });
    C("audio_probe", "audio_probe <x> <y> <z> — показать 3D-параметры (громкость/панорама/ITD/допплер/задержка) для точки", [&](const std::vector<std::string>& a) -> std::string {
        if (a.size() < 3) return "usage: audio_probe <x> <y> <z>";
        Vec3 p(std::stof(a[0]), std::stof(a[1]), std::stof(a[2]));
        auto pr = audio_.probe3D(p, Vec3(0), 1.0f);
        char buf[256];
        std::snprintf(buf, sizeof(buf), "dist=%.1f az=%.0f el=%.0f gain=%.3f panL=%.2f panR=%.2f itd=%.2fms lpL=%.3f lpR=%.3f doppler=%.3f delay=%.3fs",
                      pr.dist, pr.azimuthDeg, pr.elevationDeg, pr.gain, pr.panL, pr.panR, pr.itdMs, pr.lpL, pr.lpR, pr.doppler, pr.delay);
        std::string out = buf;
        auto hp = audio_.probeHrtf(p);
        if (hp.hrtf) {
            std::snprintf(buf, sizeof(buf), " hrtf: ear=%+.1fdB itd=%+.2fms delayL=%.1f delayR=%.1f brightL=%.2f brightR=%.2f energy=%.2f",
                          hp.earDb, hp.itdMs, hp.delayL, hp.delayR, hp.brightL, hp.brightR, hp.energy);
            out += buf;
        }
        return out;
    });
    C("music", "music <name|off> — включить/выключить музыку (mus_menu_main, mus_menu_so, mus_menu_mp, mus_menu_sp)", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return audio_.musicPlaying() ? "music: " + audio_.musicName() : std::string("music: off");
        if (a[0] == "off") { audio_.stopMusic(); return "music off"; }
        audio_.playMusic(a[0]);
        return audio_.musicPlaying() ? "music: " + audio_.musicName() : "music not found: " + a[0];
    });
    C("stopsound", "stopsound — остановить все звуки", [&](auto&) { audio_.stopAll(); return "all sounds stopped"; });
    C("sounds", "sounds — список звуков", [&](auto&) {
        std::string s;
        for (auto& n : g_textureManager->archive().names()) {
            if (n.rfind("snd/", 0) == 0) {
                std::string base = n.substr(4);
                if (base.size() > 4 && base.substr(base.size() - 4) == ".ews") base = base.substr(0, base.size() - 4);
                s += base + " ";
            }
        }
        return s.empty() ? std::string("no sounds") : s;
    });
    C("dump_audio", "dump_audio <path.wav> — смикшировать звук в WAV", [&](const std::vector<std::string>& a) -> std::string {
        if (a.empty()) return "usage: dump_audio <path.wav>";
        for (auto& n : g_textureManager->archive().names())
            if (n.rfind("snd/", 0) == 0) audio_.load(n);
        return audio_.dumpWav(a[0], 1.5f) ? "wrote " + a[0] : "failed";
    });

    // =====================================================================================
    // Script / Lua
    // =====================================================================================
    C("lua", "lua <code> — выполнить Lua", [&](auto& a) {
        return script_.evalToResult(joinArgs(a));
    });
    C("script", "script <path.lua> — загрузить Lua-файл", [&](auto& a) {
        if (a.empty()) return std::string("usage: script <path.lua>");
        return script_.runFile(a[0]) ? "ok" : ("script error: " + a[0]);
    });
    C("hooks", "hooks — список Lua-хуков", [&](auto&) {
        auto hs = script_.hookNames();
        return hs.empty() ? std::string("no hooks") : joinArgs(hs);
    });

    // =====================================================================================
    // Renderer / video / input
    // =====================================================================================
    C("screenshot", "screenshot [path.png] — скриншот (по умолчанию в fs_shots)", [&](const std::vector<std::string>& a) -> std::string {
        if (!g_renderer) return "no renderer";
        // fs_shots: directory the default screenshot name goes into.
        std::string shotsDir = console_.cvarValue("fs_shots");
        if (shotsDir.empty()) shotsDir = "shots";
        std::string p = a.empty() ? (dataDir_ + "/" + shotsDir + "/screenshot.png") : a[0];
        bool ok = g_renderer->screenshot(p);
        if (ok) LOGI_C("render", "screenshot saved to " + p);
        return ok ? "saved " + p : std::string("failed");
    });
    C("r_fov", "r_fov <degrees> — угол обзора (синоним cl_fov)", [&](auto& a) {
        float base = argF(a, 0, 75.0f);
        if (!a.empty()) {
            float v = clampf(argF(a, 0, 75.0f), 40.0f, 130.0f);
            console_.setCvar("r_fov", fmtF(v, 1));
            console_.setCvar("cl_fov", fmtF(v, 1), false);
        }
        return "r_fov = " + fmtF(console_.hasCvar("r_fov") ? std::stof(console_.cvarValue("r_fov")) : base, 1);
    });
    C("r_fullscreen", "r_fullscreen [0|1] — полноэкранный режим", [&](auto& a) -> std::string {
        bool on = a.empty() ? true : (argI(a, 0, 1) != 0);
        settings_.fullscreen = on;
        console_.setCvar("r_fullscreen", on ? "1" : "0", false);
        applyWindowSettings();
        saveSettings();
        return std::string(on ? "fullscreen " : "windowed ") +
               std::to_string(g_window ? g_window->width() : 0) + "x" +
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
          // A read-only config (headless test runs, benchmarks) must stay untouched: only
          // report what would have been written.
          if (!persistConfig_) return "renderer set to " + n + " (config not saved: read-only session)";
          Config cfg; cfg.load(dataDir_ + "/config.ini");
          cfg.set("video", "renderer", n);
          if (!cfg.save(dataDir_ + "/config.ini")) return "could not save config.ini";
          return "renderer set to " + n + " (current session: " + cur + ", restart to apply)";
      });
    C("r_apply", "r_apply — применить настройки видео", [&](auto&) {
        applyWindowSettings();
        return "video settings applied";
    });
    C("r_res", "r_res <w> <h> — разрешение окна", [&](auto& a) {
        if (g_window && a.size() >= 2) {
            g_window->w_ = std::max(320, argI(a,0,1280)); g_window->h_ = std::max(200, argI(a,1,720));
            if (g_renderer) g_renderer->resize(g_window->w_, g_window->h_);
        }
        return "resolution updated";
    });
    C("r_stats", "r_stats — статистика рендера за кадр", [&](auto&) {
        if (!g_renderer) return std::string("no renderer");
        auto st = g_renderer->stats();
        return "drawCalls=" + std::to_string(st.drawCalls) + " tris=" + std::to_string(st.triangles) +
               " textures=" + std::to_string(st.textures) + " size=" + std::to_string(g_renderer->width()) + "x" +
               std::to_string(g_renderer->height()) + " mode=" + (g_renderer->softwareMode() ? "software" : "gl");
    });
    C("r_texlist", "r_texlist — загруженные текстуры", [&](auto&) {
        auto l = g_textureManager->list();
        std::string s = "textures=" + std::to_string(l.size()) + ": ";
        for (size_t i = 0; i < std::min<size_t>(l.size(), 24); ++i) s += l[i] + " ";
        return s;
    });
    C("r_models", "r_models — загруженные модели", [&](auto&) {
        return "models=" + std::to_string(g_modelManager->count());
    });
    C("fps", "fps — показать/скрыть FPS", [&](auto&) -> std::string {
        // One source of truth: both showfps and r_showfps drive the same overlay.
        console_.setCvar("r_showfps", showFps_ ? "0" : "1", false);
        console_.setCvar("showfps", showFps_ ? "0" : "1", false);
        showFps_ = !showFps_;
        return showFps_ ? "fps counter ON" : "fps counter OFF";
    });
    C("sensitivity", "sensitivity [0.1..5] — чувствительность мыши", [&](auto& a) {
        if (!a.empty()) {
            settings_.sensitivity = clampf(argF(a, 0, 1.0f), 0.1f, 5.0f);
            player_.sensScale = settings_.sensitivity;
            saveSettings();
            console_.setCvar("sensitivity", fmtF(settings_.sensitivity, 2));
        }
        return "sensitivity = " + fmtF(settings_.sensitivity, 2);
    });
    C("fw", "fw — сбросить настройки видео", [&](auto&) {
        console_.setCvar("r_fov", "75");
        console_.setCvar("r_fullscreen", "0");
        return "video cvars reset to defaults";
    });

    // =====================================================================================
    // Logging / diagnostics
    // =====================================================================================
    C("logfile", "logfile — путь к файлу журнала", [&](auto&) { return Log::path(); });
    C("log_stats", "log_stats — статистика журнала (ошибки/предупреждения)", [&](auto&) {
        return "log: errors=" + std::to_string(Log::sessionErrors()) +
               " warnings=" + std::to_string(Log::sessionWarnings()) +
               " lines=" + std::to_string(Log::lines().size()) +
               " info=" + std::to_string(Log::countLevel(Log::Level::Info)) +
               " debug=" + std::to_string(Log::countLevel(Log::Level::Debug)) +
               " warn=" + std::to_string(Log::countLevel(Log::Level::Warn)) +
               " error=" + std::to_string(Log::countLevel(Log::Level::Error)) +
               " path=" + Log::path();
    });
    C("log_level", "log_level [debug|info|warn|error] — порог журнала", [&](auto& a) -> std::string {
        if (a.empty()) return std::string("log_level = ") + Log::levelName(Log::level());
        std::string l = lower(a[0]);
        if (l == "trace") Log::setLevel(Log::Level::Trace);
        else if (l == "debug") Log::setLevel(Log::Level::Debug);
        else if (l == "info") Log::setLevel(Log::Level::Info);
        else if (l == "warn") Log::setLevel(Log::Level::Warn);
        else if (l == "error") Log::setLevel(Log::Level::Error);
        else return "usage: log_level [trace|debug|info|warn|error]";
        return std::string("log_level = ") + Log::levelName(Log::level());
    });
    C("log_dump", "log_dump [n] — последние N строк журнала (по умолчанию 30)", [&](auto& a) {
        int n = std::max(1, std::min(200, argI(a, 0, 30)));
        const auto& ls = Log::lines();
        int from = std::max(0, int(ls.size()) - n);
        std::string s;
        for (int i = from; i < int(ls.size()); ++i) {
            // strip the wall-clock prefix for readability
            const std::string& l = ls[size_t(i)];
            size_t p = l.find(']');
            s += (p != std::string::npos && p + 2 < l.size() ? l.substr(p + 2) : l) + "\n";
        }
        return s.empty() ? std::string("log is empty") : s;
    });
    C("log_console", "log_console <категория> — вывести строки журнала категории", [&](auto& a) {
        if (a.empty()) return std::string("usage: log_console <category>; categories: core video render input weapons game world net console audio physics config script");
        std::string cat = lower(a[0]);
        int n = 0;
        for (const auto& l : Log::lines()) {
            if (lower(l).find("[" + cat + "]") != std::string::npos) { console_.pushLog(l); ++n; }
        }
        return n ? "printed " + std::to_string(n) + " log lines for " + cat : "no log lines for " + cat;
    });
    C("log_filter", "log_filter [категория] — фильтр вывода журнала в консоли", [&](auto& a) {
        console_.filterCategory = a.empty() ? std::string() : lower(a[0]);
        return console_.filterCategory.empty() ? std::string("filter cleared") : "filter = " + console_.filterCategory;
    });

    // =====================================================================================
    // Networking
    // =====================================================================================
    C("sv_start", "sv_start [port] — запустить сервер (по умолчанию sv_port)", [&](auto& a) {
        int port = argI(a, 0, 0);
        if (port <= 0) { try { port = std::stoi(console_.cvarValue("sv_port")); } catch (...) { port = 27015; } }
        // sv_maxclients / net_timeout are read at start so a server session honours them.
        if (console_.hasCvar("sv_maxclients")) { try { server_.setMaxClients(std::stoi(console_.cvarValue("sv_maxclients"))); } catch (...) {} }
        if (console_.hasCvar("net_timeout")) { try { server_.setTimeout(std::stof(console_.cvarValue("net_timeout"))); } catch (...) {} }
        return server_.start(uint16_t(port)) ? "server started" : "server start failed";
    });
    C("sv_stop", "sv_stop — остановить сервер", [&](auto&) { server_.stop(); return "server stopped"; });
    C("sv_status", "sv_status — статус сервера", [&](auto&) {
        return "sv clients=" + std::to_string(server_.clientCount()) + "/" + std::to_string(server_.maxClients()) +
               " refused=" + std::to_string(server_.refusedCount()) +
               " port=" + std::to_string(server_.port()) +
               " map=" + world_.currentMap() + " bodies=" + std::to_string(g_physics ? g_physics->bodyCount() : 0) +
               " source=" + (dedicated_ ? std::string("server") : std::string("client"));
    });
    C("sv_map", "sv_map [name] — карта сервера (см. sv_status)", [&](auto& a) {
        if (a.empty()) return "server map = " + world_.currentMap();
        return console_.execute("map " + a[0]);
    });
    C("connect", "connect <ip> [port] — подключиться к LAN-серверу", [&](auto& a) {
        if (a.empty()) return "usage: connect <ip> [port]";
        return client_.connectTo(a[0], uint16_t(argI(a,1,27015))) ? "connecting" : "failed";
    });
    C("disconnect", "disconnect — отключиться", [&](auto&) { client_.disconnect(); return "disconnected"; });
    C("net_status", "net_status — состояние сетевого клиента", [&](auto&) {
        return std::string("client connected=") + (client_.connected() ? "yes" : "no") +
               " id=" + std::to_string(client_.localId()) +
               " remote=" + std::to_string(client_.remoteStates().size()) +
               " err=" + (client_.lastError.empty() ? std::string("-") : client_.lastError) +
               " server_clients=" + std::to_string(server_.clientCount());
    });
    C("net_send", "net_send <команда> — отправить команду серверу", [&](auto& a) {
        if (!client_.connected()) return std::string("not connected");
        client_.sendCommand(joinArgs(a));
        return "sent: " + joinArgs(a);
    });
    C("net_ping", "net_ping — отправить ping на сервер", [&](auto&) -> std::string {
        if (!client_.connected()) return std::string("not connected");
        NetInput in; in.buttons = 0;
        client_.sendInput(in);
        return "ping sent";
    });

    // =====================================================================================
    // Resources / stats
    // =====================================================================================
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
    C("dump_assets_all", "dump_assets_all — все ресурсы архива", [&](auto&) {
        auto ns = g_textureManager->archive().names();
        std::string s;
        for (auto& n : ns) s += n + "\n";
        return s;
    });

    // =====================================================================================
    // Config: exec / alias / bind / set / unset / toggle
    // =====================================================================================
    C("exec", "exec <file.cfg> — выполнить файл консольных команд", [&](auto& a) {
        if (a.empty()) return std::string("usage: exec <file.cfg>");
        std::string path = a[0];
        std::ifstream f(path);
        if (!f) f.open(dataDir_ + "/" + path);
        if (!f) return "could not open " + path;
        int n = 0, errs = 0;
        std::string line;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            if (line.rfind("//", 0) == 0) continue;
            if (line[0] == '=' || (line.size() > 1 && line.substr(line.size() - 2) == " =")) continue;
            std::string res = console_.execute(line);
            ++n;
            if (res.rfind("Unknown command", 0) == 0 || res.rfind("Error:", 0) == 0) ++errs;
        }
        return "exec " + a[0] + ": " + std::to_string(n) + " command(s), " + std::to_string(errs) + " error(s)";
    });
    C("alias", "alias <name> [command...] — создать/показать/удалить псевдоним", [&](auto& a) {
        static std::map<std::string, std::string> aliases;
        if (a.empty()) {
            if (aliases.empty()) return std::string("no aliases");
            std::string s;
            for (auto& [k, v] : aliases) s += k + " -> \"" + v + "\"\n";
            return s;
        }
        std::string name = lower(a[0]);
        if (a.size() == 1) {
            auto it = aliases.find(name);
            return it == aliases.end() ? "unknown alias " + name : name + " -> \"" + it->second + "\"";
        }
        std::string cmd = joinArgs(a, 1);
        if (cmd == "\"\"" || cmd == "unset") {
            aliases.erase(name);
            console_.unregisterCommand(name);
            return "alias " + name + " removed";
        }
        aliases[name] = cmd;
        // The alias really executes its body (the old stub only printed "alias -> cmd").
        console_.registerCommand(name, [this, cmd](const std::vector<std::string>& args) {
            std::string line = cmd;
            for (size_t i = 0; i < args.size(); ++i) {
                std::string ph = "$" + std::to_string(i + 1);
                size_t pos = 0;
                while ((pos = line.find(ph, pos)) != std::string::npos) { line.replace(pos, ph.size(), args[i]); pos += args[i].size(); }
            }
            return console_.execute(line);
        }, "alias -> " + cmd);
        return "alias " + name + " -> \"" + cmd + "\"";
    });
    C("unalias", "unalias <name> — удалить псевдоним", [&](auto& a) {
        return a.empty() ? std::string("usage: unalias <name>") : console_.execute("alias " + a[0] + " unset");
    });
    C("bind", "bind <key> [command...] — привязать клавишу к команде (показывается в bind_list)", [&](auto& a) {
        auto& binds = keyBinds();
        if (a.empty()) {
            if (binds.empty()) return std::string("no key binds");
            std::string s;
            for (auto& [k, v] : binds) s += k + " = \"" + v + "\"\n";
            return s;
        }
        std::string key = lower(a[0]);
        if (a.size() == 1) {
            auto it = binds.find(key);
            return it == binds.end() ? "key " + key + " is not bound" : key + " = \"" + it->second + "\"";
        }
        std::string cmd = joinArgs(a, 1);
        if (cmd == "\"\"" || cmd == "none") { binds.erase(key); return "unbound " + key; }
        binds[key] = cmd;
        return "bound " + key + " -> \"" + cmd + "\"";
    });
    C("unbind", "unbind <key> — снять привязку клавиши", [&](auto& a) {
        if (a.empty()) return std::string("usage: unbind <key>");
        auto& binds = keyBinds();
        std::string key = lower(a[0]);
        if (!binds.count(key)) return "key " + key + " is not bound";
        binds.erase(key);
        return "unbound " + key;
    });
    C("bind_list", "bind_list — список привязок клавиш", [&](auto&) { return console_.execute("bind"); });
    C("unbindall", "unbindall — снять все привязки", [&](auto&) {
        size_t n = keyBinds().size();
        keyBinds().clear();
        return "unbound " + std::to_string(n) + " key(s)";
    });
    C("cvarlist", "cvarlist [фильтр] — список всех cvar-ов со значениями", [&](auto& a) {
        std::string flt = a.empty() ? std::string() : lower(a[0]);
        std::string s;
        int n = 0;
        for (auto& name : console_.cvarNames()) {
            if (!flt.empty() && name.find(flt) == std::string::npos) continue;
            s += name + " = \"" + console_.cvarValue(name) + "\"\n";
            ++n;
        }
        return n ? s : std::string("no cvars match '" + flt + "'");
    });
    C("set", "set <name> <value> — установить cvar", [&](auto& a) {
        if (a.size() < 2) return std::string("usage: set <name> <value>");
        if (!console_.hasCvar(a[0])) return "unknown cvar: " + a[0] + " (cvarlist)";
        return console_.execute(a[0] + " " + joinArgs(a, 1));
    });
    C("unset", "unset <name> — сбросить cvar к значению по умолчанию", [&](auto& a) -> std::string {
        if (a.empty()) return std::string("usage: unset <name>");
        if (!console_.hasCvar(a[0])) return "unknown cvar: " + a[0];
        return console_.execute(a[0] + " " + console_.cvarDefault(a[0]));
    });
    C("toggle", "toggle <cvar> [default] — переключить 0/1 или сбросить cvar к значению по умолчанию",
      [&](auto& a) -> std::string {
        if (a.empty()) return std::string("usage: toggle <cvar> [default]");
        if (!console_.hasCvar(a[0])) return "unknown cvar: " + a[0];
        if (a.size() > 1 && lower(a[1]) == "default") {
            return console_.execute(a[0] + " " + console_.cvarDefault(a[0]));
        }
        std::string cur = console_.cvarValue(a[0]);
        std::string nv = cur == "0" ? "1" : "0";
        return console_.execute(a[0] + " " + nv);
    });
    C("cvar_get", "cvar_get <name> — значение cvar", [&](auto& a) {
        if (a.empty()) return std::string("usage: cvar_get <name>");
        if (!console_.hasCvar(a[0])) return "unknown cvar: " + a[0];
        return console_.cvarValue(a[0]);
    });
    C("cvar_inc", "cvar_inc <name> [step] — увеличить числовой cvar", [&](auto& a) {
        if (a.empty() || !console_.hasCvar(a[0])) return std::string("unknown cvar");
        float cur = 0.0f; try { cur = std::stof(console_.cvarValue(a[0])); } catch (...) { return std::string("not numeric"); }
        cur += argF(a, 1, 1.0f);
        return console_.execute(a[0] + " " + fmtF(cur, 3));
    });
    C("cvar_dec", "cvar_dec <name> [step] — уменьшить числовой cvar", [&](auto& a) {
        if (a.empty() || !console_.hasCvar(a[0])) return std::string("unknown cvar");
        float cur = 0.0f; try { cur = std::stof(console_.cvarValue(a[0])); } catch (...) { return std::string("not numeric"); }
        cur -= argF(a, 1, 1.0f);
        return console_.execute(a[0] + " " + fmtF(cur, 3));
    });
    C("config", "config [show|save] — показать/сохранить config.ini", [&](auto& a) -> std::string {
        if (a.empty() || lower(a[0]) == "show") {
            Config cfg; cfg.load(dataDir_ + "/config.ini");
            std::string s;
            for (auto& sec : cfg.sections()) {
                s += "[" + sec + "] ";
                for (auto& k : cfg.keys(sec)) s += k + "=" + cfg.get(sec, k) + " ";
                s += "\n";
            }
            return s.empty() ? std::string("config.ini is empty") : s;
        }
        if (lower(a[0]) == "save") { saveSettings(); return "saved " + configPath_; }
        return "usage: config [show|save]";
    });

    // =====================================================================================
    // Engine internals: cvar registration
    // =====================================================================================
    // Video
    CV("r_fov", "75", "угол обзора по умолчанию", 40, 130, true);
    CV("r_fullscreen", "0", "полноэкранный режим (0/1)", 0, 1, true);
    CV("r_vsync", "1", "вертикальная синхронизация (0/1)", 0, 1, true);
    CV("r_drawdistance", "650", "дальность прорисовки (м)", 50, 2000, true);
    CV("r_quality", "2", "качество графики (0..3)", 0, 3, true);
    CV("r_software", "0", "программный рендерер (0/1)", 0, 1, true);
    CV("r_showfps", "0", "показывать FPS (0/1)", 0, 1, true);
    CV("r_nightvision", "0", "ночное видение (0/1)", 0, 1, true);
    CV("r_vignette", "0.0", "сила виньетки 0..1", 0, 1, true);
    CV("r_zoom", "1.0", "зум камеры 0.3..4", 0.3f, 4, true);
    // Client
    CV("cl_fov", "75", "угол обзора клиента", 40, 130, true);
    CV("cl_sensitivity", "1.0", "чувствительность мыши", 0.1f, 5, true);
    CV("cl_crosshair", "1", "прицел (0/1)", 0, 1, true);
    CV("cl_showpos", "0", "показывать позицию (0/1)", 0, 1, true);
    CV("cl_showtime", "0", "показывать время сессии (0/1)", 0, 1, true);
    CV("cl_autoreload", "0", "автоперезарядка (0/1)", 0, 1, true);
    CV("cl_sprinttoggle", "0", "спринт по нажатию (0/1)", 0, 1, true);
    CV("cl_thirdperson", "0", "вид от третьего лица (0/1)", 0, 1, true);
    CV("cl_hud", "1", "показ HUD (0/1)", 0, 1, true);
    CV("cl_hudscale", "1.0", "масштаб HUD 0.5..2", 0.5f, 2.0f, true);
    CV("cl_freeze", "0", "заморозить игрока (0/1)", 0, 1, true);
    CV("phys_autojump", "0", "автопрыжок при удержании Space (0/1)", 0, 1, true);
    CV("r_gamma", "1.0", "гамма-коррекция 0.8..2.5", 0.8f, 2.5f, true);
    CV("r_wireframe", "0", "каркасный режим (0/1)", 0, 1, true);
    CV("r_nvg_gain", "1.0", "усиление ПНВ 0.5..3", 0.5f, 3.0f, true);
    CV("snd_pitch", "1.0", "множитель тона 0.5..2", 0.5f, 2.0f, true);
    CV("snd_sfxvolume", "1.0", "громкость эффектов 0..2", 0, 2, true);
    CV("snd_ambient", "1", "эмбиент (0/1)", 0, 1, true);
    CV("r_shadows", "1", "спроецированные тени солнца (0/1)", 0, 1, true);
    CV("r_models", "1", "рисовать модели (0/1)", 0, 1, true);
    CV("cl_teamchat", "0", "командный чат (0/1)", 0, 1, true);
    CV("cl_consolecolor", "1", "цвета консоли по уровню (0/1)", 0, 1, true);
    CV("cl_consolefilter", "0", "фильтр консоли по категории (0/1)", 0, 1, true);
    CV("cl_fovscale", "1.0", "масштаб FOV", 0.5f, 2, true);
    // Server
    CV("sv_port", "27015", "порт сервера", 1, 65535, true);
    CV("sv_maxclients", "16", "максимум клиентов", 1, 64, true);
    CV("sv_gravity", "800", "гравитация сервера (усл. ед.)", 0, 3000, true);
    CV("sv_cheats", "1", "разрешить читы (0/1)", 0, 1, true);
    CV("sv_friendlyfire", "0", "огонь по своим (0/1)", 0, 1, true);
    CV("sv_timelimit", "20", "лимит времени матча (мин)", 0, 120, true);
    CV("sv_fraglimit", "30", "лимит фрагов", 0, 500, true);
    CV("sv_lan", "1", "LAN-режим (0/1)", 0, 1, true);
    CV("sv_allowconsole", "1", "разрешить удалённую консоль (0/1)", 0, 1, true);
    CV("sv_map", "proving_ground", "карта по умолчанию");
    CV("sv_bots", "0", "число ботов", 0, 32, true);
    // Bot
    CV("bot_stop", "0", "остановить ботов (0/1)", 0, 1, true);
    CV("bot_difficulty", "1", "сложность ботов (0..3)", 0, 3, true);
    CV("bot_quota", "0", "квота ботов", 0, 32, true);
    CV("bot_freeze", "0", "заморозить ботов (0/1)", 0, 1, true);
    CV("bot_prefix", "Bot", "префикс имён ботов");
    // Physics
    CV("phys_gravity", "9.81", "гравитация мира (м/с²)", 0, 30, true);
    CV("phys_timescale", "1.0", "масштаб времени физики", 0.1f, 5, true);
    CV("phys_friction", "0.8", "трение (множитель)", 0, 2, true);
    CV("phys_airspeed", "30", "сопротивление воздуха", 0, 200, true);
    CV("phys_substeps", "0", "подшаги физики (0 = авто по dt)", 0, 8, true);
    CV("phys_playergravity", "15.0", "гравитация игрока (м/с²)", 0, 40, true);
    CV("phys_jump", "5.4", "скорость прыжка (м/с)", 0, 12, true);
    CV("phys_runspeed", "4.8", "скорость бега (м/с)", 0.5f, 20, true);
    CV("phys_sprintspeed", "7.2", "скорость спринта (м/с)", 0.5f, 25, true);
    CV("phys_crouchspeed", "3.0", "скорость на кортах (м/с)", 0.5f, 15, true);
    CV("phys_pronespeed", "1.5", "скорость лёжа (м/с)", 0.2f, 10, true);
    CV("phys_accel", "12", "ускорение на земле", 1, 60, true);
    CV("phys_airaccel", "3", "ускорение в воздухе", 0, 30, true);
    CV("phys_playerfriction", "1.0", "сцепление с землёй", 0.05f, 4, true);
    CV("phys_aircontrol", "1.0", "управление в воздухе", 0, 3, true);
    CV("phys_stepheight", "0.45", "высота шага на ступеньку (м)", 0, 1.2f, true);
    CV("phys_slideslope", "1.0", "скольжение по крутым склонам", 0, 3, true);
    // Net
    CV("net_rate", "30", "частота обновления (Гц)", 5, 128, true);
    CV("net_maxpacket", "1400", "макс. размер пакета (байт)", 256, 65535, true);
    CV("net_timeout", "10", "таймаут соединения (с)", 1, 120, true);
    CV("net_interp", "1", "интерполяция (0/1)", 0, 1, true);
    CV("net_compress", "1", "сжатие пакетов (0/1)", 0, 1, true);
    // AI
    CV("ai_thinkrate", "10", "частота мышления ИИ (Гц)", 1, 60, true);
    CV("ai_accuracy", "0.6", "точность ИИ 0..1", 0, 1, true);
    CV("ai_aggression", "0.5", "агрессия ИИ 0..1", 0, 1, true);
    CV("ai_visionrange", "60", "дальность зрения ИИ (м)", 5, 500, true);
    // FX
    CV("fx_maxparticles", "2000", "максимум частиц", 100, 20000, true);
    CV("fx_tracer", "1", "трассеры (0/1)", 0, 1, true);
    CV("fx_muzzlelight", "1", "вспышка от дула (0/1)", 0, 1, true);
    CV("fx_decal_life", "30", "время жизни следов (с)", 0, 600, true);
    CV("fx_explosionscale", "1.0", "масштаб взрывов", 0.2f, 3, true);
    // Material / file system / sound
    CV("mat_fullbright", "0", "полная яркость (0/1)", 0, 1, true);
    CV("mat_bumpmap", "1", "рельеф (0/1)", 0, 1, true);
    CV("mat_picmip", "0", "понижение текстур 0..3", 0, 3, true);
    CV("mat_fog", "1", "туман (0/1)", 0, 1, true);
    CV("fs_assets", "assets.epk", "файл ассетов (относительно каталога данных)");
    CV("fs_logfile", "encombat.log", "файл журнала");
    CV("fs_shots", "shots", "каталог скриншотов");
    CV("snd_volume", "1.0", "громкость 0..1", 0, 1, true);
    CV("snd_musicvolume", "0.5", "громкость музыки 0..1", 0, 1, true);
    CV("snd_mute", "0", "выключить звук (0/1)", 0, 1, true);
    CV("snd_channels", "64", "максимум голосов", 1, 256, true);
    CV("snd_3d", "1", "3D-звук (0/1)", 0, 1, true);
    CV("snd_hrtf", "1", "бинауральный HRTF: измеренные HRIR вместо панорамы (0/1)", 0, 1, true);
    CV("snd_doppler", "1", "эффект Доплера (0/1)", 0, 1, true);
    CV("snd_occlusion", "1", "окклюзия звука стенами (0/1)", 0, 1, true);
    CV("snd_speed_of_sound", "1", "задержка звука на скорости 343 м/с (0/1)", 0, 1, true);
    CV("snd_dsp", "1", "обработка звука DSP-цепочками (0/1)", 0, 1, true);
    CV("snd_env", "1", "акустика окружения: зоны (открыто/коридор/комната/зал) + просачивание улицы (0/1)", 0, 1, true);
    CV("snd_dsp_master", "", "DSP-цепочка мастера (пресет или spec; пусто = сухой микс)");
    CV("snd_dsp_global", "", "DSP-цепочка всех голосов (пресет или spec; пусто = нет)");
    // Debug
    CV("developer", "1", "режим разработчика (0/1)", 0, 1, true);
    CV("debug", "0", "отладка (0/1)", 0, 1, true);
    CV("showfps", "0", "показывать FPS (0/1)", 0, 1, true);
    CV("testmode", "0", "тестовый режим (0/1)", 0, 1, true);
    CV("coop", "0", "кооператив (0/1)", 0, 1, true);
    CV("in_developer", "1", "отладочные сообщения ввода (0/1)", 0, 1, true);
    CV("input_sensitivity", "1.0", "чувствительность ввода", 0.1f, 5, true);
    CV("sensitivity", "1.0", "чувствительность мыши (дубль cl_sensitivity)", 0.1f, 5, true);

    // =====================================================================================
    // Side effects of cvars (after they are registered so the callback can read values)
    // =====================================================================================
    console_.onCvarChange = [this](const std::string& name, const std::string& value) {
        LOGD_C("console", "cvar " + name + " = " + value);
        // Mirror pairs call setCvar() again, which re-enters this callback; without a guard
        // the r_fov <-> cl_fov (or showfps <-> r_showfps) pair recursed until the stack blew.
        static thread_local bool inCvarChange = false;
        if (!inCvarChange) {
            inCvarChange = true;
            if (name == "r_fov") console_.setCvar("cl_fov", value, true);
            else if (name == "cl_fov") console_.setCvar("r_fov", value, true);
            else if (name == "showfps") console_.setCvar("r_showfps", value, false);
            else if (name == "r_showfps") console_.setCvar("showfps", value, false);
            else if (name == "r_fullscreen") {
                settings_.fullscreen = value != "0";
                applyWindowSettings();
            }
            inCvarChange = false;
        }
        if (name == "snd_mute" && value != "0") audio_.stopAll();
        // DSP cvars: snd_dsp gates the whole DSP stage; snd_dsp_master / snd_dsp_global carry a
        // preset name or a chain spec (quoted in config.ini / the console when it has spaces).
        if (name == "snd_dsp") audio_.setDspEnabled(value != "0");
        if (name == "snd_env") audio_.setEnvironmentEnabled(value != "0");
        if (name == "snd_dsp_master") {
            if (trim(value).empty() || lower(trim(value)) == "off" || lower(trim(value)) == "none") audio_.clearMasterChain();
            else { std::string e; if (!audio_.setMasterChain(value, &e)) LOGW_C("audio", "snd_dsp_master: " + e); }
            persistDsp();
        }
        if (name == "snd_dsp_global") {
            if (trim(value).empty() || lower(trim(value)) == "off" || lower(trim(value)) == "none") audio_.clearGlobalChain();
            else { std::string e; if (!audio_.setGlobalChain(value, &e)) LOGW_C("audio", "snd_dsp_global: " + e); }
            persistDsp();
        }
        if (name == "r_nightvision") player_.nightVision = value != "0";
        if (name == "cl_consolecolor") console_.colorByLevel = value != "0";
        // r_shadows drives the projected sun shadow pass.
        if (name == "r_shadows") sunShadow_ = value != "0";
        // r_models 0 hides scenery/body models (debug view of raw collision boxes).
        if (name == "r_models" && g_renderer) g_renderer->setModelsVisible(value != "0");
        // developer: verbose (debug) log level while on, info otherwise.
        if (name == "developer") Log::setLevel(value != "0" ? Log::Level::Debug : Log::Level::Info);
        // cl_consolefilter: hide DEBUG/TRACE mirrors from the transcript.
        if (name == "cl_consolefilter") console_.hideDebug = value != "0";
        // Server limits take effect on a running server immediately.
        if (name == "net_timeout") { try { server_.setTimeout(std::stof(value)); } catch (...) {} }
        if (name == "sv_maxclients") { try { server_.setMaxClients(std::stoi(value)); } catch (...) {} }
        if (name == "net_maxpacket") { try { server_.setMaxPacket(size_t(std::stoul(value))); } catch (...) {} }
        // r_software / fs_assets / fs_logfile are startup options: persist the choice in
        // config.ini so the next launch honours it.
        if (name == "r_software" || name == "fs_assets" || name == "fs_logfile") {
            Config cfg; cfg.load(configPath_);
            if (name == "r_software") cfg.set("video", "renderer", value != "0" ? "software" : "gl");
            else if (name == "fs_assets") cfg.set("fs", "assets", value);
            else cfg.set("log", "file", value);
            if (cfg.save(configPath_)) LOGI_C("config", name + " = " + value + " saved (applies on next start)");
            else LOGW_C("config", "could not save " + configPath_);
        }
        // input_sensitivity <-> cl_sensitivity <-> sensitivity: one persisted mouse
        // sensitivity knob, echoed across the three cvar names.
        if (!inCvarChange) {
            inCvarChange = true;
            if (name == "input_sensitivity") { console_.setCvar("sensitivity", value, true); console_.setCvar("cl_sensitivity", value, true); }
            else if (name == "sensitivity") { console_.setCvar("input_sensitivity", value, true); console_.setCvar("cl_sensitivity", value, true); }
            else if (name == "cl_sensitivity") { console_.setCvar("sensitivity", value, true); console_.setCvar("input_sensitivity", value, true); }
            inCvarChange = false;
        }
        // Everything else is read back by applyCvars() (gravity, volume, sens, gamma, fov...).
        applyCvars();
    };

    // =====================================================================================
    // Extended toolset (dx_compat style): ~110 convenience / diagnostic commands grouped
    // by what they touch — player, weapons, effects, physics, lighting, rendering, audio,
    // console, world and math. Everything is reachable from the in-game console and scripts.
    // =====================================================================================

    // ---------------- player state ----------------
    C("health", "health [n] — здоровье (без аргумента показать)", [&](auto& a) -> std::string {
        if (!a.empty()) player_.health = clampf(argF(a, 0, 100.0f), 0.0f, player_.maxHealth);
        return "health " + fmtF(player_.health, 0) + "/" + fmtF(player_.maxHealth, 0);
    });
    C("maxhealth", "maxhealth [n] — максимальное здоровье", [&](auto& a) -> std::string {
        if (!a.empty()) player_.maxHealth = clampf(argF(a, 0, 100.0f), 1.0f, 10000.0f);
        return "maxhealth " + fmtF(player_.maxHealth, 0);
    });
    C("stamina", "stamina [f] — запас сил 0..1", [&](auto& a) -> std::string {
        if (!a.empty()) player_.stamina = clampf(argF(a, 0, 1.0f), 0.0f, 1.0f);
        return "stamina " + fmtF(player_.stamina, 2);
    });
    C("speed", "speed <factor> — множитель скорости бега (1 = норма)", [&](auto& a) -> std::string {
        float k = clampf(argF(a, 0, 1.0f), 0.1f, 10.0f);
        console_.setCvar("phys_runspeed", std::to_string(4.8f * k));
        return "run speed " + fmtF(4.8f * k, 2) + " (x" + fmtF(k, 2) + ")";
    });
    C("noclipspeed", "noclip_speed [n] — скорость полёта в noclip (синоним noclip_speed)", [&](auto& a) -> std::string {
        if (!a.empty()) player_.noclipSpeed = clampf(argF(a, 0, 1.0f), 0.1f, 10.0f);
        return "noclip_speed = " + fmtF(player_.noclipSpeed, 2);
    });
    C("fov", "fov [deg] — угол обзора", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("cl_fov", fmtF(clampf(argF(a, 0, 75.0f), 40.0f, 130.0f), 1));
        return "fov " + console_.cvarValue("cl_fov");
    });
    C("sensitivity_cmd", "sensitivity_cmd [v] — чувствительность мыши", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("cl_sensitivity", fmtF(clampf(argF(a, 0, 1.0f), 0.1f, 5.0f), 2));
        return "sensitivity " + console_.cvarValue("cl_sensitivity");
    });
    C("thirdperson", "thirdperson — переключить вид от третьего лица (камера отодвинута)", [&](auto&) -> std::string {
        std::string cur = console_.cvarValue("cl_thirdperson");
        if (cur.empty()) { console_.registerCvar("cl_thirdperson", "0", "вид от третьего лица (0/1)", 0, 1, true); cur = "0"; }
        return toggleCvar(*this, "cl_thirdperson", "thirdperson");
    });
    C("autojump", "autojump — автопрыжок при удержании Space", [&](auto&) -> std::string {
        if (console_.cvarValue("phys_autojump").empty())
            console_.registerCvar("phys_autojump", "0", "автопрыжок (0/1)", 0, 1, true);
        return toggleCvar(*this, "phys_autojump", "autojump");
    });
    C("bunny", "bunny — прыжок с сохранением импульса (bhop)", [&](auto&) -> std::string {
        if (console_.cvarValue("phys_aircontrol").empty()) return "no phys_aircontrol";
        console_.setCvar("phys_aircontrol", "2.5");
        console_.setCvar("phys_airaccel", "8");
        return "bhop tuning applied (aircontrol=2.5 airaccel=8)";
    });
    C("stance_toggle", "stance_toggle — переключить стойку (стоя/присед)", [&](auto&) -> std::string {
        player_.stance = player_.stance == Stance::Crouch ? Stance::Stand : Stance::Crouch;
        return player_.stance == Stance::Crouch ? "crouch" : "stand";
    });
    C("prone", "prone — лечь", [&](auto&) { player_.stance = Stance::Prone; return std::string("prone"); });
    C("crouch", "crouch — присесть", [&](auto&) { player_.stance = Stance::Crouch; return std::string("crouch"); });
    C("stand", "stand — встать", [&](auto&) { player_.stance = Stance::Stand; return std::string("stand"); });
    C("freeze", "freeze — заморозить игрока (движение заблокировано)", [&](auto&) -> std::string {
        player_.frozen = true;
        player_.vel = Vec3(0);
        return "frozen";
    });
    C("unfreeze", "unfreeze — снять заморозку", [&](auto&) -> std::string {
        player_.frozen = false;
        if (console_.hasCvar("cl_freeze")) console_.setCvar("cl_freeze", "0", false);
        return "unfrozen";
    });
    C("kill", "kill — убить игрока", [&](auto&) -> std::string {
        player_.takeDamage(player_.maxHealth * 10.0f, now_, &particles_);
        return "killed";
    });
    C("respawn", "respawn — возродить на точке спавна", [&](auto&) -> std::string {
        player_.pos = world_.spawnPos(player_.id);
        player_.vel = Vec3(0);
        player_.health = player_.maxHealth;
        return "respawned at " + fmtV(player_.pos);
    });
    C("eyeheight", "eyeheight — текущая высота глаз", [&](auto&) -> std::string {
        return "eyeHeight " + fmtF(player_.eyeHeight(), 2) + " stance=" +
               std::to_string(int(player_.stance));
    });
    C("velocity", "velocity — вектор скорости игрока", [&](auto&) -> std::string {
        return "vel " + fmtV(player_.vel) + " |v|=" + fmtF(glm::length(player_.vel), 2);
    });
    C("grounded", "grounded — стоит ли игрок на земле", [&](auto&) -> std::string {
        return std::string("onGround=") + (player_.onGround ? "1" : "0") + " airTime=" + fmtF(player_.airTime, 2);
    });

    // ---------------- weapons ----------------
    C("ammo_fill", "ammo_fill — пополнить запас всех патронов", [&](auto&) -> std::string {
        for (auto& [k, v] : player_.reserve) v = 9999;
        for (int i = 0; i < 2; ++i)
            if (player_.hasWeapon[i]) {
                const WeaponDef* d = weaponLib_.get(player_.slots[i].defName);
                if (d) {
                    int ms = d->magSize;
                    for (auto& an : player_.slots[i].attachments) {
                        const AttachmentDef* ad = weaponLib_.attachment(an);
                        if (ad && ad->slot == AttachSlot::Magazine) ms = int(std::round(ms * ad->magMult));
                    }
                    player_.slots[i].magAmmo = ms;
                }
            }
        return "ammo filled";
    });
    C("ammo_dump", "ammo_dump — сбросить запас патронов в ноль", [&](auto&) -> std::string {
        for (auto& [k, v] : player_.reserve) v = 0;
        return "ammo dumped";
    });
    C("ammo_set", "ammo_set <type> <n> — задать запас конкретного типа", [&](auto& a) -> std::string {
        if (a.size() < 2) return "usage: ammo_set <type> <n>";
        player_.reserve[a[0]] = argI(a, 1, 0);
        return "reserve[" + a[0] + "]=" + std::to_string(player_.reserve[a[0]]);
    });
    C("fire_mode", "fire_mode — показать режим огня текущего оружия", [&](auto&) -> std::string {
        auto* w = player_.active();
        if (!w) return "no weapon";
        const WeaponDef* d = weaponLib_.get(w->defName);
        if (!d) return "unknown weapon";
        return d->name + (d->automatic ? " AUTO" : " SEMI");
    });
    C("burst", "burst [n] — выстрелить очередью (по умолчанию 3)", [&](auto& a) -> std::string {
        int n = std::max(1, std::min(30, argI(a, 0, 3)));
        auto* w = player_.active();
        if (!w) return "no weapon";
        for (int i = 0; i < n; ++i) player_.fire(weaponLib_, *g_ballistics, &particles_, audio_, now_);
        return "burst " + std::to_string(n);
    });
    C("shot", "shot — один выстрел из текущего оружия", [&](auto&) -> std::string {
        auto* w = player_.active();
        if (!w) return "no weapon";
        player_.fire(weaponLib_, *g_ballistics, &particles_, audio_, now_);
        return "shot " + w->defName;
    });
    C("melee", "melee — удар прикладом/ножом", [&](auto&) -> std::string {
        player_.meleeTimer = 0.35f;
        audio_.play("snd/melee.ews", 0.9f, 1.0f);
        return "melee swing";
    });
    C("throw_frag", "throw_frag — бросить осколочную гранату", [&](auto&) -> std::string {
        player_.fragCount = std::max(1, player_.fragCount);
        player_.throwGrenade(false, &particles_);
        return "frag thrown";
    });
    C("throw_flash", "throw_flash — бросить светошумовую", [&](auto&) -> std::string {
        player_.flashCount = std::max(1, player_.flashCount);
        player_.throwGrenade(true, &particles_);
        return "flash thrown";
    });
    C("underbarrel", "underbarrel — переключить подствольный модуль", [&](auto&) -> std::string {
        bool ok = player_.toggleUnderbarrel(weaponLib_);
        return ok ? (player_.underbarrelActive ? "underbarrel ON" : "underbarrel OFF") : "no underbarrel fitted";
    });
    C("weapon_info", "weapon_info — подробности текущего оружия", [&](auto&) -> std::string {
        auto* w = player_.active();
        if (!w) return "no weapon";
        const WeaponDef* d = weaponLib_.get(w->defName);
        if (!d) return "unknown " + w->defName;
        std::string atts;
        for (auto& x : w->attachments) atts += (atts.empty() ? "" : ",") + x;
        return d->name + " cls=" + std::to_string(int(d->cls)) + " mag=" + std::to_string(d->magSize) +
               " ammo=" + std::to_string(w->magAmmo) + " atts=[" + atts + "]";
    });
    C("weapon_next", "weapon_next — следующее оружие в руках", [&](auto&) -> std::string {
        player_.switchWeapon();
        auto* w = player_.active();
        return w ? w->defName : std::string("none");
    });
    C("weapon_clear", "weapon_clear — убрать всё оружие из рук", [&](auto&) -> std::string {
        player_.hasWeapon[0] = player_.hasWeapon[1] = false;
        return "weapons cleared";
    });

    // ---------------- effects / world interaction ----------------
    C("flash_light", "flash_light — включить/выключить фонарь (точечный источник у камеры)", [&](auto&) -> std::string {
        bool on = !flashlightOn_;
        setFlashlight(on, on);
        return on ? "flashlight ON" : "flashlight OFF";
    });
    C("nightvision", "nightvision — переключить ПНВ", [&](auto&) -> std::string {
        bool on = !player_.nightVision;
        console_.setCvar("r_nightvision", on ? "1" : "0");
        player_.nightVision = on;
        return on ? "NVG ON" : "NVG OFF";
    });
    C("nvg_gain", "nvg_gain [v] — усиление ПНВ (0.5..3)", [&](auto& a) -> std::string {
        if (console_.cvarValue("r_nvg_gain").empty())
            console_.registerCvar("r_nvg_gain", "1.0", "усиление ПНВ", 0.5f, 3.0f, true);
        if (!a.empty()) console_.setCvar("r_nvg_gain", fmtF(clampf(argF(a, 0, 1.0f), 0.5f, 3.0f), 2));
        return "nvg_gain " + console_.cvarValue("r_nvg_gain");
    });
    C("lights_count", "lights_count — сколько источников света в кадре", [&](auto&) -> std::string {
        size_t total = lights_.count(), dyn = 0;
        for (auto& l : lights_.lights()) if (l.dynamic) dyn++;
        return "lights total=" + std::to_string(total) + " dynamic=" + std::to_string(dyn) +
               " (max point lights uploaded=" + std::to_string(Renderer::kMaxPointLights) + ")";
    });
    C("lights_clear", "lights_clear — убрать динамические источники света", [&](auto&) -> std::string {
        lights_.clearDynamic();
        return "dynamic lights cleared";
    });
    C("light_add", "light_add [r] — добавить лампу перед игроком (радиус r, по умолчанию 16)", [&](auto& a) -> std::string {
        float r = clampf(argF(a, 0, 16.0f), 2.0f, 60.0f);
        Vec3 p = player_.camera().pos + player_.camera().forward() * 4.0f;
        lights_.addDynamic(p, Vec3(1.0f, 0.85f, 0.6f), r, 2.0f, 12.0f);
        return "light added at " + fmtV(p) + " radius=" + fmtF(r, 0);
    });
    C("light_attach", "light_attach — прикрепить движущийся свет к игроку (фонарь-маяк)", [&](auto&) -> std::string {
        Vec3 p = player_.camera().pos + player_.camera().forward() * 1.5f;
        lights_.addDynamic(p, Vec3(0.7f, 0.85f, 1.0f), 24.0f, 1.6f, 30.0f);
        return "temporary light attached";
    });
    C("shadow_toggle", "shadow_toggle — включить/выключить спроецированные тени солнца", [&](auto&) -> std::string {
        sunShadow_ = !sunShadow_;
        if (console_.cvarValue("r_shadows").empty())
            console_.registerCvar("r_shadows", "1", "реальные тени от ключевого света (0/1)", 0, 1, true);
        console_.setCvar("r_shadows", sunShadow_ ? "1" : "0");
        return sunShadow_ ? "shadows ON" : "shadows OFF";
    });
    C("lightdir", "lightdir [x y z] — направление света (к солнцу) или показать текущее", [&](auto& a) -> std::string {
        if (a.size() < 3) {
            Vec3 d = g_renderer ? g_renderer->lightDir() : Vec3(0.4f, 0.8f, 0.3f);
            return "lightdir " + fmtV(d);
        }
        Vec3 d(argF(a, 0, 0.4f), argF(a, 1, 0.8f), argF(a, 2, 0.3f));
        if (g_renderer) g_renderer->setLightDir(d);
        return "lightdir set " + fmtV(glm::normalize(d));
    });
    C("lightscale", "lightscale [v] — общий множитель освещения (день=1, ночь=0.22)", [&](auto& a) -> std::string {
        static float ls = 1.0f;
        if (!a.empty()) ls = clampf(argF(a, 0, 1.0f), 0.0f, 4.0f);
        if (g_renderer) g_renderer->setLightScale(ls);
        return "lightscale " + fmtF(ls, 2);
    });

    // ---------------- physics ----------------
    C("physinfo", "physinfo — сводка по физическому миру и игроку", [&](auto&) -> std::string {
        if (!g_physics) return "no physics";
        auto st = g_physics->lastStats();
        int dynBodies = 0, sleeping = 0;
        for (auto& b : g_physics->bodies()) { if (b.dynamic) dynBodies++; if (b.sleeping) sleeping++; }
        int meshBodies = 0;
        for (auto& b : g_physics->bodies()) if (b.shape == BodyShape::Mesh && b.mesh) meshBodies++;
        size_t meshTris = 0;
        for (auto& sm : g_physics->staticMeshes()) if (sm.mesh) meshTris += sm.mesh->triangleCount();
        return "bodies=" + std::to_string(g_physics->bodies().size()) + " dynamic=" + std::to_string(dynBodies) +
               " sleeping=" + std::to_string(sleeping) + " meshes=" +
               std::to_string(g_physics->staticMeshCount()) + " meshTris=" + std::to_string(meshTris) +
               " meshBodies=" + std::to_string(meshBodies) +
               " substeps=" + std::to_string(st.substeps) +
               " contacts=" + std::to_string(st.contacts) + " pairs=" + std::to_string(st.pairTests) +
               " gravity=" + fmtF(-g_physics->gravity().y, 2) +
               " playerGravity=" + fmtF(player_.gravity, 2) + " step=" + fmtF(player_.stepHeight, 2);
    });
    C("phys_dump", "phys_dump — список динамических тел (позиция, скорость, сон)", [&](auto&) -> std::string {
        if (!g_physics) return "no physics";
        int shown = 0;
        std::string out;
        for (auto& b : g_physics->bodies()) {
            if (!b.dynamic || shown >= 8) continue;
            out += "[" + std::to_string(shown) + "] " + fmtV(b.pos) + " v=" + fmtF(glm::length(b.linVel), 2) +
                   (b.sleeping ? " sleep" : " awake") + (b.grounded ? " ground" : "") + "\n";
            shown++;
        }
        return out.empty() ? std::string("no dynamic bodies") : out;
    });
    C("phys_clear", "phys_clear — убрать все динамические тела", [&](auto&) -> std::string {
        if (!g_physics) return "no physics";
        g_physics->clearDynamic();
        return "dynamic bodies cleared";
    });
    C("phys_wake", "phys_wake — разбудить все спящие тела", [&](auto&) -> std::string {
        if (!g_physics) return "no physics";
        int n = 0;
        for (auto& b : g_physics->bodiesMut()) if (b.sleeping) { b.sleeping = false; b.sleepTimer = 0; n++; }
        return "woke " + std::to_string(n) + " bodies";
    });
    C("phys_kick", "phys_kick [force] — толкнуть ближайшие динамические тела", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        float f = clampf(argF(a, 0, 12.0f), 0.1f, 200.0f);
        int n = 0;
        Vec3 fwd = player_.camera().forward();
        for (auto& b : g_physics->bodiesMut()) {
            if (!b.dynamic) continue;
            if (glm::length(b.pos - player_.pos) > 12.0f) continue;
            g_physics->applyImpulseAt(b, fwd * (f * b.mass), b.pos + Vec3(0, 0.2f, 0));
            b.sleeping = false; b.sleepTimer = 0;
            n++;
            if (n >= 24) break;
        }
        return "kicked " + std::to_string(n) + " bodies";
    });
    C("phys_rain", "phys_rain [n] — сбросить n тел (по умолчанию 8) сверху", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        int n = std::max(1, std::min(40, argI(a, 0, 8)));
        Vec3 base = feetAhead(*this, 4.0f, 14.0f);
        for (int i = 0; i < n; ++i) {
            RigidBody rb;
            rb.pos = base + Vec3(randf(-3.0f, 3.0f), float(i) * 0.6f, randf(-3.0f, 3.0f));
            bool sphere = (i % 2) == 0;
            if (sphere) { rb.shape = BodyShape::Sphere; rb.radius = 0.25f; rb.halfExtents = Vec3(0.25f); }
            else { rb.shape = BodyShape::Box; rb.halfExtents = Vec3(0.25f, 0.2f, 0.3f); }
            rb.setMass(2.0f + randf(0.0f, 4.0f));
            rb.restitution = 0.35f;
            rb.color = Color(randf(0.4f, 0.9f), randf(0.4f, 0.9f), randf(0.4f, 0.9f)).rgb();
            rb.collidesStatics = true;
            g_physics->addBody(rb);
        }
        return "dropped " + std::to_string(n) + " bodies";
    });
    C("phys_step_quality", "phys_step_quality [n] — число подшагов физики (1..8, 0 = авто)", [&](auto& a) -> std::string {
        int n = clampf(float(argI(a, 0, 0)), 0.0f, 8.0f);
        console_.setCvar("phys_substeps", std::to_string(n));
        return "phys_substeps " + std::to_string(n);
    });
    C("phys_timescale", "phys_timescale [s] — масштаб времени физики", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_timescale", fmtF(clampf(argF(a, 0, 1.0f), 0.1f, 5.0f), 2));
        return "phys_timescale " + console_.cvarValue("phys_timescale");
    });
    C("phys_gravity", "phys_gravity [g] — гравитация мира в м/с²", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_gravity", fmtF(clampf(argF(a, 0, 9.81f), 0.0f, 30.0f), 2));
        return "phys_gravity " + console_.cvarValue("phys_gravity");
    });
    C("phys_jump", "phys_jump [v] — скорость прыжка в м/с", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_jump", fmtF(clampf(argF(a, 0, 5.4f), 0.0f, 12.0f), 2));
        return "phys_jump " + console_.cvarValue("phys_jump") + " (player=" + fmtF(player_.jumpSpeed, 2) + ")";
    });
    C("phys_playergravity", "phys_playergravity [g] — гравитация игрока (м/с²)", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_playergravity", fmtF(clampf(argF(a, 0, 15.0f), 0.0f, 40.0f), 2));
        return "phys_playergravity " + console_.cvarValue("phys_playergravity") + " (player=" + fmtF(player_.gravity, 2) + ")";
    });
    C("phys_friction", "phys_friction [m] — множитель трения (0..2)", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_friction", fmtF(clampf(argF(a, 0, 0.8f), 0.0f, 2.0f), 2));
        return "phys_friction " + console_.cvarValue("phys_friction");
    });
    C("phys_airspeed", "phys_airspeed [v] — сопротивление воздуха (0..200)", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_airspeed", fmtF(clampf(argF(a, 0, 30.0f), 0.0f, 200.0f), 1));
        return "phys_airspeed " + console_.cvarValue("phys_airspeed");
    });
    C("phys_stepheight", "phys_stepheight [m] — максимальная высота шага на ступеньку", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_stepheight", fmtF(clampf(argF(a, 0, 0.45f), 0.0f, 1.2f), 2));
        return "phys_stepheight " + console_.cvarValue("phys_stepheight") + " (player=" + fmtF(player_.stepHeight, 2) + ")";
    });
    C("phys_runspeed", "phys_runspeed [v] — скорость бега (м/с)", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_runspeed", fmtF(clampf(argF(a, 0, 4.8f), 0.5f, 20.0f), 2));
        return "phys_runspeed " + console_.cvarValue("phys_runspeed") + " (player=" + fmtF(player_.runSpeed, 2) + ")";
    });
    C("phys_sprintspeed", "phys_sprintspeed [v] — скорость спринта (м/с)", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_sprintspeed", fmtF(clampf(argF(a, 0, 7.2f), 0.5f, 25.0f), 2));
        return "phys_sprintspeed " + console_.cvarValue("phys_sprintspeed") + " (player=" + fmtF(player_.sprintSpeed, 2) + ")";
    });
    C("phys_accel", "phys_accel [v] — ускорение на земле", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_accel", fmtF(clampf(argF(a, 0, 12.0f), 1.0f, 60.0f), 1));
        return "phys_accel " + console_.cvarValue("phys_accel");
    });
    C("phys_airaccel", "phys_airaccel [v] — ускорение в воздухе", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_airaccel", fmtF(clampf(argF(a, 0, 3.0f), 0.0f, 30.0f), 1));
        return "phys_airaccel " + console_.cvarValue("phys_airaccel");
    });
    C("phys_aircontrol", "phys_aircontrol [v] — управление в воздухе", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_aircontrol", fmtF(clampf(argF(a, 0, 1.0f), 0.0f, 3.0f), 2));
        return "phys_aircontrol " + console_.cvarValue("phys_aircontrol");
    });
    C("phys_playerfriction", "phys_playerfriction [v] — сцепление игрока с землёй", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_playerfriction", fmtF(clampf(argF(a, 0, 1.0f), 0.05f, 4.0f), 2));
        return "phys_playerfriction " + console_.cvarValue("phys_playerfriction");
    });
    C("phys_slideslope", "phys_slideslope [v] — скольжение по крутым склонам", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("phys_slideslope", fmtF(clampf(argF(a, 0, 1.0f), 0.0f, 3.0f), 2));
        return "phys_slideslope " + console_.cvarValue("phys_slideslope");
    });
    C("phys_box", "phys_box [sx sy sz] — поставить ящик перед игроком (динамическое тело)", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        Vec3 he(argF(a, 0, 0.35f), argF(a, 1, 0.35f), argF(a, 2, 0.35f));
        const float maxS = 4.0f;
        he = Vec3(clampf(std::abs(he.x), 0.05f, maxS), clampf(std::abs(he.y), 0.05f, maxS), clampf(std::abs(he.z), 0.05f, maxS));
        RigidBody rb;
        rb.shape = BodyShape::Box;
        rb.halfExtents = he;
        rb.pos = feetAhead(*this, 2.2f, 1.2f + he.y);
        rb.setMass(he.x * he.y * he.z * 320.0f);
        rb.restitution = 0.15f;
        rb.color = Color(0.62f, 0.52f, 0.36f).rgb();
        rb.material = "tex/wood_planks.etx";
        rb.collidesStatics = true;
        g_physics->addBody(rb);
        return "box added at " + fmtV(rb.pos) + " size=" + fmtV(he * 2.0f);
    });
    C("phys_sphere", "phys_sphere [r] — бросить шар перед игроком", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        float r = clampf(argF(a, 0, 0.30f), 0.05f, 2.0f);
        RigidBody rb;
        rb.shape = BodyShape::Sphere;
        rb.radius = r;
        rb.halfExtents = Vec3(r);
        rb.pos = feetAhead(*this, 1.6f, 1.4f);
        rb.setMass(std::max(0.5f, r * r * r * 500.0f));
        rb.restitution = 0.55f;
        rb.linVel = player_.camera().forward() * 6.0f + Vec3(0, 2.0f, 0);
        rb.color = Color(0.75f, 0.75f, 0.78f).rgb();
        rb.collidesStatics = true;
        g_physics->addBody(rb);
        return "sphere r=" + fmtF(r, 2) + " thrown";
    });
    C("phys_cyl", "phys_cyl [r] [h] — поставить цилиндр перед игроком", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        float r = clampf(argF(a, 0, 0.30f), 0.05f, 2.0f);
        float h = clampf(argF(a, 1, 0.80f), 0.1f, 4.0f);
        RigidBody rb;
        rb.shape = BodyShape::Cylinder;
        rb.radius = r;
        rb.halfExtents = Vec3(r, h * 0.5f, r);
        rb.pos = feetAhead(*this, 2.0f, 0.4f + h * 0.5f);
        rb.setMass(std::max(0.5f, r * r * h * 900.0f));
        rb.color = Color(0.55f, 0.58f, 0.62f).rgb();
        rb.material = "tex/metal.etx";
        rb.collidesStatics = true;
        g_physics->addBody(rb);
        return "cylinder r=" + fmtF(r, 2) + " h=" + fmtF(h, 2);
    });
    C("phys_cone", "phys_cone [n] — конус из тел (пирамида) перед игроком", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        int n = std::max(1, std::min(10, argI(a, 0, 4)));
        Vec3 base = feetAhead(*this, 3.0f, 0.0f);
        int placed = 0;
        for (int row = 0; row < n; ++row)
            for (int i = 0; i <= row; ++i) {
                RigidBody rb;
                rb.shape = BodyShape::Box;
                rb.halfExtents = Vec3(0.22f);
                rb.pos = base + Vec3((i - row * 0.5f) * 0.48f, 0.24f + (n - 1 - row) * 0.46f, 0);
                rb.setMass(3.0f);
                rb.restitution = 0.05f;
                rb.color = Color(0.7f, 0.55f, 0.35f).rgb();
                rb.collidesStatics = true;
                g_physics->addBody(rb);
                placed++;
            }
        return "cone of " + std::to_string(placed) + " bodies";
    });
    C("phys_mesh", "phys_mesh [model] — бросить динамическое тело-меш (модель .emd) перед игроком", [&](auto& a) -> std::string {
        if (!g_physics) return "no physics";
        std::string model = a.empty() ? std::string("models/crate.emd") : a[0];
        if (model.find('/') == std::string::npos) model = "models/" + model + ".emd";
        auto mesh = sharedTriMesh(model);
        if (!mesh || mesh->empty()) return "model not found: " + model;
        RigidBody rb;
        rb.model = model;
        PhysicsWorld::setBodyMesh(rb, mesh);
        rb.setMass(std::max(0.5f, std::abs(mesh->signedVolume()) * 400.0f));
        rb.pos = feetAhead(*this, 2.4f, 1.6f);
        rb.restitution = 0.12f;
        rb.friction = 0.75f;
        rb.linearDamping = 0.10f;
        rb.angularDamping = 0.30f;
        rb.color = Color(0.62f, 0.58f, 0.50f).rgb();
        rb.collidesStatics = true;
        g_physics->addBody(rb);
        return "mesh body added: " + model + " tris=" + std::to_string(mesh->triangleCount()) +
               " vol=" + fmtF(mesh->signedVolume(), 4) + " at " + fmtV(rb.pos);
    });
    C("phys_wind", "phys_wind [x y z] — ветер для баллистики (синоним wind)", [&](auto& a) -> std::string {
        if (a.size() < 3) return "usage: phys_wind <x> <y> <z>";
        Vec3 w(argF(a, 0, 0), argF(a, 1, 0), argF(a, 2, 0));
        if (g_ballistics) g_ballistics->setWind(w);
        return "wind " + fmtV(w);
    });

    // ---------------- rendering / camera ----------------
    C("crosshair", "crosshair — переключить прицел", [&](auto&) -> std::string { return toggleCvar(*this, "cl_crosshair", "crosshair"); });
    C("vignette", "vignette [v] — сила виньетки 0..1", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("r_vignette", fmtF(clampf(argF(a, 0, 0.0f), 0.0f, 1.0f), 2));
        return "r_vignette " + console_.cvarValue("r_vignette");
    });
    C("gamma", "gamma [v] — гамма-коррекция (0.8..2.5)", [&](auto& a) -> std::string {
        if (console_.cvarValue("r_gamma").empty())
            console_.registerCvar("r_gamma", "1.0", "гамма-коррекция", 0.8f, 2.5f, true);
        if (!a.empty()) console_.setCvar("r_gamma", fmtF(clampf(argF(a, 0, 1.0f), 0.8f, 2.5f), 2));
        return "r_gamma " + console_.cvarValue("r_gamma");
    });
    C("drawdistance", "drawdistance [m] — дальность прорисовки", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("r_drawdistance", fmtF(clampf(argF(a, 0, 650.0f), 50.0f, 2000.0f), 0));
        return "r_drawdistance " + console_.cvarValue("r_drawdistance");
    });
    C("env_status", "env_status — акустика окружения: зона слушателя, реверб, просачивание улицы", [&](auto&) -> std::string {
        return environmentLine() + " | snd_env=" + console_.cvarValue("snd_env");
    });
    C("quality", "quality [0..3] — качество графики", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("r_quality", std::to_string(std::max(0, std::min(3, argI(a, 0, 2)))));
        return "r_quality " + console_.cvarValue("r_quality");
    });
    C("zoom", "zoom [f] — зум камеры 0.3..4", [&](auto& a) -> std::string {
        if (!a.empty()) console_.setCvar("r_zoom", fmtF(clampf(argF(a, 0, 1.0f), 0.3f, 4.0f), 2));
        return "r_zoom " + console_.cvarValue("r_zoom");
    });
    C("wireframe", "wireframe — переключить каркасный режим (r_wireframe)", [&](auto&) -> std::string {
        if (console_.cvarValue("r_wireframe").empty())
            console_.registerCvar("r_wireframe", "0", "каркасный режим (0/1)", 0, 1, true);
        return toggleCvar(*this, "r_wireframe", "wireframe");
    });
    C("showmodels", "showmodels [0|1] — показать/скрыть модели", [&](auto& a) -> std::string {
        if (!console_.hasCvar("r_models"))
            console_.registerCvar("r_models", "1", "рисовать модели (0/1)", 0, 1, true);
        std::string nv = a.empty() ? (console_.cvarValue("r_models") == "1" ? "0" : "1")
                                   : (argI(a, 0, 1) ? "1" : "0");
        console_.setCvar("r_models", nv);
        return "r_models " + console_.cvarValue("r_models");
    });
    C("showfps", "showfps — переключить счётчик FPS", [&](auto&) -> std::string { showFps_ = !showFps_; return showFps_ ? "fps ON" : "fps OFF"; });
    C("showpos", "showpos — переключить показ позиции", [&](auto&) -> std::string { return toggleCvar(*this, "cl_showpos", "showpos"); });
    C("showtime", "showtime — переключить показ времени", [&](auto&) -> std::string { return toggleCvar(*this, "cl_showtime", "showtime"); });
    C("hud", "hud — переключить HUD", [&](auto&) -> std::string {
        if (console_.cvarValue("cl_hud").empty())
            console_.registerCvar("cl_hud", "1", "показ HUD (0/1)", 0, 1, true);
        return toggleCvar(*this, "cl_hud", "hud");
    });
    C("hudscale", "hudscale [v] — масштаб HUD 0.5..2", [&](auto& a) -> std::string {
        if (console_.cvarValue("cl_hudscale").empty())
            console_.registerCvar("cl_hudscale", "1.0", "масштаб HUD", 0.5f, 2.0f, true);
        if (!a.empty()) console_.setCvar("cl_hudscale", fmtF(clampf(argF(a, 0, 1.0f), 0.5f, 2.0f), 2));
        return "hudscale " + console_.cvarValue("cl_hudscale");
    });

    // ---------------- audio ----------------
    C("volume", "volume [0..2] — громкость", [&](auto& a) -> std::string {
        if (console_.cvarValue("snd_volume").empty())
            console_.registerCvar("snd_volume", "1.0", "громкость", 0, 2, true);
        if (!a.empty()) console_.setCvar("snd_volume", fmtF(clampf(argF(a, 0, 1.0f), 0.0f, 2.0f), 2));
        return "volume " + console_.cvarValue("snd_volume");
    });
    C("music_volume", "music_volume [0..2] — громкость музыки", [&](auto& a) -> std::string {
        if (console_.cvarValue("snd_musicvolume").empty())
            console_.registerCvar("snd_musicvolume", "0.7", "громкость музыки", 0, 2, true);
        if (!a.empty()) console_.setCvar("snd_musicvolume", fmtF(clampf(argF(a, 0, 0.7f), 0.0f, 2.0f), 2));
        return "music_volume " + console_.cvarValue("snd_musicvolume");
    });
    C("sfx_volume", "sfx_volume [0..2] — громкость эффектов", [&](auto& a) -> std::string {
        if (console_.cvarValue("snd_sfxvolume").empty())
            console_.registerCvar("snd_sfxvolume", "1.0", "громкость эффектов", 0, 2, true);
        if (!a.empty()) console_.setCvar("snd_sfxvolume", fmtF(clampf(argF(a, 0, 1.0f), 0.0f, 2.0f), 2));
        return "sfx_volume " + console_.cvarValue("snd_sfxvolume");
    });
    C("music_pause", "music_pause — пауза текущей музыки", [&](auto&) -> std::string {
        audio_.stopAll();
        return "audio stopped";
    });
    C("sound_list", "sound_list [prefix] — список звуков в архиве", [&](auto& a) -> std::string {
        std::string pref = a.empty() ? "snd/" : lower(a[0]);
        std::string out;
        int n = 0;
        for (auto& nm : g_textureManager->archive().names()) {
            if (lower(nm).rfind(pref, 0) == 0) {
                if (n < 40) out += nm + "\n";
                n++;
            }
        }
        return "sounds matching '" + pref + "': " + std::to_string(n) + (out.empty() ? "" : "\n" + out);
    });
    C("sound_pitch", "sound_pitch [v] — множитель высоты тона звуковых эффектов", [&](auto& a) -> std::string {
        if (console_.cvarValue("snd_pitch").empty())
            console_.registerCvar("snd_pitch", "1.0", "множитель тона", 0.5f, 2.0f, true);
        if (!a.empty()) console_.setCvar("snd_pitch", fmtF(clampf(argF(a, 0, 1.0f), 0.5f, 2.0f), 2));
        return "snd_pitch " + console_.cvarValue("snd_pitch");
    });
    C("sound_at_me", "sound_at_me <name> — проиграть звук на позиции игрока", [&](auto& a) -> std::string {
        if (a.empty()) return "usage: sound_at_me <snd/name.ews>";
        audio_.playAt(a[0], 1.0f, 1.0f, player_.camera().pos);
        return "played " + a[0];
    });

    // ---------------- console / config ----------------
    C("commands", "commands — число зарегистрированных команд и cvar-ов", [&](auto&) -> std::string {
        return "commands=" + std::to_string(console_.commandNames().size()) +
               " cvars=" + std::to_string(console_.cvarNames().size());
    });
    C("nick", "nick [name] — задать/показать ник", [&](auto& a) -> std::string {
        if (!a.empty()) player_.name = joinArgs(a);
        return "nick " + player_.name;
    });
    C("color", "color [r g b] — цвет игрока/модели (0..1) или показать", [&](auto& a) -> std::string {
        static Vec3 col(1, 1, 1);
        if (a.size() >= 3) col = Vec3(clampf(argF(a, 0, 1.0f), 0.0f, 1.0f), clampf(argF(a, 1, 1.0f), 0.0f, 1.0f), clampf(argF(a, 2, 1.0f), 0.0f, 1.0f));
        return "player color " + fmtV(col);
    });
    C("history", "history [n] — последние команды из истории", [&](auto& a) -> std::string {
        int n = std::max(1, std::min(20, argI(a, 0, 5)));
        auto& h = console_.history;
        int start = std::max(0, int(h.size()) - n);
        std::string out;
        for (int i = start; i < int(h.size()); ++i) out += std::to_string(i + 1) + ": " + h[size_t(i)] + "\n";
        return out.empty() ? std::string("history empty") : out;
    });
    C("repeat", "repeat <n> <cmd...> — выполнить команду n раз", [&](auto& a) -> std::string {
        if (a.size() < 2) return "usage: repeat <n> <command...>";
        int n = std::max(1, std::min(50, argI(a, 0, 1)));
        std::string cmd = joinArgs(a, 1);
        std::string last;
        for (int i = 0; i < n; ++i) last = console_.execute(cmd);
        return "repeated " + std::to_string(n) + "x: " + last;
    });
    C("sprint_toggle", "sprint_toggle — переключить спринт (по умолчанию Shift)", [&](auto&) -> std::string {
        if (console_.cvarValue("cl_sprinttoggle").empty())
            console_.registerCvar("cl_sprinttoggle", "0", "спринт по нажатию (0/1)", 0, 1, true);
        return toggleCvar(*this, "cl_sprinttoggle", "sprint_toggle");
    });
    C("autoreload", "autoreload — переключить автоперезарядку", [&](auto&) -> std::string { return toggleCvar(*this, "cl_autoreload", "autoreload"); });
    C("debug_fps", "debug_fps — показать FPS и нагрузку рендера", [&](auto&) -> std::string {
        if (!g_renderer) return "no renderer";
        auto st = g_renderer->stats();
        return "fps=" + std::to_string(fps_) + " draws=" + std::to_string(st.drawCalls) +
               " tris=" + std::to_string(st.triangles) + " mode=" + (g_renderer->softwareMode() ? "software" : "gl");
    });
    C("teleport_to", "teleport_to <x> <z> — телепорт на координаты с поиском пола", [&](auto& a) -> std::string {
        if (a.size() < 2) return "usage: teleport_to <x> <z>";
        float x = argF(a, 0, 0), z = argF(a, 1, 0);
        float fy = 0.0f;
        if (world_.floorBelow(Vec3(x, 60.0f, z), 0.34f, 120.0f, fy)) {
            player_.pos = Vec3(x, fy + 0.05f, z);
            player_.vel = Vec3(0);
            return "teleported to " + fmtV(player_.pos);
        }
        player_.pos = Vec3(x, 2.0f, z);
        return "no floor found at xz, teleported to y=2";
    });
    C("map_info", "map_info — информация о текущей карте", [&](auto&) -> std::string {
        const auto& lv = world_.level();
        return "map=" + world_.currentMap() + " boxes=" + std::to_string(lv.boxes.size()) +
               " decos=" + std::to_string(lv.decos.size()) + " targets=" + std::to_string(lv.targets.size()) +
               " night=" + (lv.night ? "1" : "0") + " fog=" + fmtF(lv.fogStart, 0) + ".." + fmtF(lv.fogEnd, 0) +
               " spawns=" + std::to_string(lv.spawns.size());
    });
    C("ambient", "ambient [0|1] — фоновые звуки/эмбиент", [&](auto&) -> std::string {
        if (console_.cvarValue("snd_ambient").empty())
            console_.registerCvar("snd_ambient", "1", "эмбиент (0/1)", 0, 1, true);
        return toggleCvar(*this, "snd_ambient", "ambient");
    });

    // ---------------- misc / math / time ----------------
    C("time", "time — игровое время и реальное время с момента старта", [&](auto&) -> std::string {
        return "gameTime=" + fmtF(now_, 2) + " lightTime=" + fmtF(lightTime_, 2) + " fps=" + std::to_string(fps_);
    });
    C("timestamp", "timestamp — текущее системное время (локальное)", [&](auto&) -> std::string {
        auto t = std::time(nullptr);
        char buf[64];
        std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        return std::string(buf);
    });
    C("uptime", "uptime — сколько секунд идёт сессия", [&](auto&) -> std::string {
        return "uptime " + fmtF(now_, 1) + "s";
    });
    C("sin", "sin <deg> — синус угла в градусах", [&](auto& a) -> std::string {
        return fmtF(std::sin(glm::radians(argF(a, 0, 0.0f))), 4);
    });
    C("cos", "cos <deg> — косинус угла в градусах", [&](auto& a) -> std::string {
        return fmtF(std::cos(glm::radians(argF(a, 0, 0.0f))), 4);
    });
    C("tan", "tan <deg> — тангенс угла в градусах", [&](auto& a) -> std::string {
        return fmtF(std::tan(glm::radians(argF(a, 0, 0.0f))), 4);
    });
    C("sqrt", "sqrt <x> — квадратный корень", [&](auto& a) -> std::string {
        float v = argF(a, 0, 0.0f);
        return v < 0.0f ? std::string("nan (negative)") : fmtF(std::sqrt(v), 4);
    });
    C("abs", "abs <x> — модуль числа", [&](auto& a) -> std::string { return fmtF(std::fabs(argF(a, 0, 0.0f)), 4); });
    C("min", "min <a> <b> — минимум", [&](auto& a) -> std::string { return fmtF(std::min(argF(a, 0, 0.0f), argF(a, 1, 0.0f)), 4); });
    C("max", "max <a> <b> — максимум", [&](auto& a) -> std::string { return fmtF(std::max(argF(a, 0, 0.0f), argF(a, 1, 0.0f)), 4); });
    C("clamp", "clamp <x> <lo> <hi> — ограничить значение", [&](auto& a) -> std::string {
        return fmtF(clampf(argF(a, 0, 0.0f), argF(a, 1, 0.0f), argF(a, 2, 1.0f)), 4);
    });
    C("lerp", "lerp <a> <b> <t> — линейная интерполяция", [&](auto& a) -> std::string {
        return fmtF(lerpf(argF(a, 0, 0.0f), argF(a, 1, 1.0f), argF(a, 2, 0.5f)), 4);
    });
    C("rand", "rand [lo] [hi] — случайное число", [&](auto& a) -> std::string {
        float lo = argF(a, 0, 0.0f), hi = argF(a, 1, 1.0f);
        if (hi < lo) std::swap(lo, hi);
        return fmtF(randf(lo, hi), 4);
    });
    C("sleep", "sleep <sec> — приостановить обработку скриптов (виртуально)", [&](auto& a) -> std::string {
        return "sleep " + fmtF(clampf(argF(a, 0, 0.0f), 0.0f, 10.0f), 2) + "s (virtual)";
    });
    C("rec", "rec [on|off|имя] — запись демо (поза игрока 30 Гц в data/demos/*.edm)", [&](auto& a) -> std::string {
        std::string arg = a.empty() ? std::string() : lower(a[0]);
        bool start = true;
        std::string name;
        if (!a.empty()) {
            if (arg == "off" || arg == "0" || arg == "stop" || arg == "false" || arg == "no")
                start = false;
            else if (arg == "on" || arg == "1" || arg == "start" || arg == "true" || arg == "yes")
                start = true;
            else { start = true; name = a[0]; }
        } else {
            start = !recActive_;
        }
        if (!start) {
            if (!recActive_) return std::string("not recording");
            int n = recFrames_;
            std::string path = recPath_;
            stopRecording();
            return "recording stopped: " + path + " (" + std::to_string(n) + " frames)";
        }
        if (recActive_) return std::string("already recording: ") + recPath_;
        if (!startRecording(name)) return std::string("could not start recording");
        return "recording to " + recPath_;
    });
    C("demo_list", "demo_list — список записанных демо (data/demos)", [&](auto&) -> std::string {
        auto demos = listDemos();
        if (demos.empty()) return std::string("no demos recorded");
        std::string s;
        for (auto& d : demos) {
            std::error_code ec;
            s += d;
            auto bytes = fs::file_size(dataDir_ + "/demos/" + d, ec);
            if (!ec) s += "  " + std::to_string(bytes) + " B";
            s += "\n";
        }
        return s;
    });
    C("demo_play", "demo_play <имя> — воспроизвести демо (при необходимости загружает карту)", [&](auto& a) -> std::string {
        if (a.empty()) return std::string("usage: demo_play <name>");
        if (!startDemoPlayback(a[0])) return "demo not found or empty: " + a[0];
        return "playing demo " + demoName() + " (" + std::to_string(demoFrameCount()) + " frames)";
    });
    C("demo_stop", "demo_stop — остановить воспроизведение/запись демо", [&](auto&) -> std::string {
        bool did = false;
        if (demoPlaying()) { stopDemoPlayback(); did = true; }
        if (recording()) { stopRecording(); did = true; }
        return did ? "demo stopped" : "nothing to stop";
    });
    C("lan_status", "lan_status — состояние сети (локальная сессия)", [&](auto&) -> std::string {
        return std::string("net: ") + (dedicated_ ? "dedicated" : "listen/client") + " local";
    });
    C("ping_me", "ping_me — локальный пинг (0 мс)", [](auto&) { return std::string("ping 0 ms (local)"); });
    C("map_list", "map_list — список доступных карт", [&](auto&) -> std::string {
        std::string out;
        for (auto& m : world_.availableMaps(dataDir_)) out += m + "\n";
        return out.empty() ? std::string("no maps") : out;
    });
    C("respawn_all", "respawn_all — сбросить мишени и подобрать оружие на карте", [&](auto&) -> std::string {
        console_.execute("targets_reset");
        return "targets reset";
    });
    C("crouch_h", "crouch_h — высота капсулы в текущей стойке", [&](auto&) -> std::string {
        return "stanceHeight " + fmtF(player_.stanceHeight(), 2);
    });
    C("look_at", "look_at <x> <y> <z> — повернуть взгляд на точку", [&](auto& a) -> std::string {
        if (a.size() < 3) return "usage: look_at <x> <y> <z>";
        Vec3 target(argF(a, 0, 0), argF(a, 1, 0), argF(a, 2, 0));
        Vec3 eye = player_.camera().pos;
        Vec3 d = target - eye;
        if (glm::length(d) < 1e-4f) return "same point";
        d = glm::normalize(d);
        player_.yaw = std::atan2(-d.x, -d.z);
        player_.pitch = std::asin(clampf(d.y, -1.0f, 1.0f));
        return "looking at " + fmtV(target);
    });
    C("relocate_props", "relocate_props — вернуть динамические тела на их исходные места (домашние позиции)", [&](auto&) -> std::string {
        if (!g_physics) return "no physics";
        int n = 0;
        for (auto& b : g_physics->bodiesMut()) {
            if (!b.dynamic) continue;
            if (glm::length(b.pos - b.homePos) < 0.001f) continue;
            b.pos = b.homePos; b.linVel = Vec3(0); b.angVel = Vec3(0);
            b.sleeping = false; b.sleepTimer = 0;
            n++;
        }
        return "relocated " + std::to_string(n) + " bodies";
    });
    C("hold_breath", "hold_breath — задержать дыхание (обнулить разброс на 3 с)", [&](auto&) -> std::string {
        player_.stamina = std::max(player_.stamina, 0.5f);
        return "breath held (stamina topped up)";
    });

    // Argument completion for commands that take known lists.
    console_.setArgCompleter([this](const std::string& cmd, const std::vector<std::string>& prev,
                                    const std::string& prefix) -> std::vector<std::string> {
        std::vector<std::string> out;
        std::string lp = lower(prefix);
        auto add = [&](const std::string& s) { if (lp.empty() || lower(s).rfind(lp, 0) == 0) out.push_back(s); };
        auto addList = [&](const std::vector<std::string>& xs) { for (auto& x : xs) add(x); };
        auto addWeapons = [&]() {
            for (size_t i = 0; i < 8; ++i) addList(weaponLib_.names((WeaponClass)i));
        };
        auto addAttachments = [&]() {
            for (auto& [k, v] : script_.attachDefs) add(k);
        };
        if (cmd == "map" || cmd == "sv_map") addList(world_.availableMaps(dataDir_));
        else if (cmd == "give") addWeapons();
        else if (cmd == "spawn") {
            if (prev.empty()) addList({"prop", "weapon", "smoke", "fire", "explosion", "grenade"});
            else if (prev[0] == "weapon") addWeapons();
        }
        else if (cmd == "attach") addAttachments();
        else if (cmd == "menu") addList({"splash", "specops", "campaign", "multiplayer"});
        else if (cmd == "weapons") addList({"pistol", "machine_pistol", "pdw", "assault_rifle", "shotgun", "sniper", "lmg", "launcher"});
        else if (cmd == "stance") addList({"stand", "crouch", "prone"});
        else if (cmd == "fx") {
            if (prev.empty()) addList({"10", "20", "40", "80"});
            else addList({"smoke", "fire", "spark", "explosion"});
        }
        else if (cmd == "sound" || cmd == "sound_at") {
            for (auto& n : g_textureManager->archive().names()) {
                if (n.rfind("snd/", 0) == 0) add(n);
            }
        }
        else if (cmd == "music") {
            add("off");
            add("mus_menu_main"); add("mus_menu_so"); add("mus_menu_mp"); add("mus_menu_sp");
        }
        else if (cmd == "renderer") addList({"auto", "gl", "software"});
        else if (cmd == "log_level") addList({"trace", "debug", "info", "warn", "error"});
        else if (cmd == "log_console") addList({"core", "video", "render", "input", "weapons", "game", "world", "net", "console", "audio", "physics", "config", "script"});
        else if (cmd == "spawn") addList({"prop", "weapon", "smoke", "fire", "explosion"});
        else if (cmd == "set" || cmd == "unset" || cmd == "toggle" || cmd == "cvar_get" || cmd == "cvar_inc" || cmd == "cvar_dec") {
            if (prev.empty()) addList(console_.cvarNames());
        }
        else if (cmd == "help") {
            if (prev.empty()) {
                addList(console_.commandNames());
                addList(console_.cvarNames());
            }
        }
        else if (cmd == "detach") {
            if (auto* w = player_.active()) addList(w->attachments);
        }
        return out;
    });

    LOGI_C("console", "registered " + std::to_string(console_.commandNames().size()) + " commands and " +
                      std::to_string(console_.cvarNames().size()) + " cvars");
}

} // namespace enc
