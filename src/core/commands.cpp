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
    C("switch", "switch — выбросить текущее оружие и взять другое (как клавиши 1 и 2)", [&](auto&) {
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
    C("god", "god — бессмертие", [&](auto&) { god_ = !god_; return god_ ? "god ON" : "god OFF"; });
    C("noclip", "noclip — полёт (W/S — по взгляду, Space — вверх, Ctrl — вниз, Shift — ускорение)",
      [&](auto&) {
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
    C("audio_probe", "audio_probe <x> <y> <z> — показать 3D-параметры (громкость/панорама/ITD/допплер/задержка) для точки", [&](const std::vector<std::string>& a) -> std::string {
        if (a.size() < 3) return "usage: audio_probe <x> <y> <z>";
        Vec3 p(std::stof(a[0]), std::stof(a[1]), std::stof(a[2]));
        auto pr = audio_.probe3D(p, Vec3(0), 1.0f);
        char buf[256];
        std::snprintf(buf, sizeof(buf), "dist=%.1f az=%.0f el=%.0f gain=%.3f panL=%.2f panR=%.2f itd=%.2fms lpL=%.3f lpR=%.3f doppler=%.3f delay=%.3fs",
                      pr.dist, pr.azimuthDeg, pr.elevationDeg, pr.gain, pr.panL, pr.panR, pr.itdMs, pr.lpL, pr.lpR, pr.doppler, pr.delay);
        return buf;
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
        return !a.empty() && script_.runFile(a[0]) ? "ok" : "script error";
    });
    C("hooks", "hooks — список Lua-хуков", [&](auto&) {
        auto hs = script_.hookNames();
        return hs.empty() ? std::string("no hooks") : joinArgs(hs);
    });

    // =====================================================================================
    // Renderer / video / input
    // =====================================================================================
    C("screenshot", "screenshot <path.png> — скриншот", [&](const std::vector<std::string>& a) -> std::string {
        if (!g_renderer) return "no renderer";
        std::string p = a.empty() ? (dataDir_ + "/screenshot.png") : a[0];
        bool ok = g_renderer->screenshot(p);
        if (ok) LOGI_C("render", "screenshot saved to " + p);
        return ok ? "saved " + p : std::string("failed");
    });
    C("r_fov", "r_fov <degrees> — угол обзора", [&](auto& a) {
        float base = argF(a, 0, 75.0f);
        if (!a.empty()) console_.setCvar("r_fov", a[0]);
        return "r_fov = " + fmtF(console_.hasCvar("r_fov") ? std::stof(console_.cvarValue("r_fov")) : base, 1);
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
        console_.setCvar("r_showfps", showFps_ ? "0" : "1");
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
    C("sv_start", "sv_start [port] — запустить сервер", [&](auto& a) {
        return server_.start(uint16_t(argI(a,0,27015))) ? "server started" : "server start failed";
    });
    C("sv_stop", "sv_stop — остановить сервер", [&](auto&) { server_.stop(); return "server stopped"; });
    C("sv_status", "sv_status — статус сервера", [&](auto&) {
        return "sv clients=" + std::to_string(server_.clientCount()) +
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
        if (cmd == "\"\"" || cmd == "unset") { aliases.erase(name); return "alias " + name + " removed"; }
        aliases[name] = cmd;
        console_.registerCommand(name, [name, cmd](const std::vector<std::string>&) {
            return std::string("alias ") + name + ": " + cmd;
        }, "alias -> " + cmd);
        return "alias " + name + " -> \"" + cmd + "\"";
    });
    C("unalias", "unalias <name> — удалить псевдоним", [&](auto& a) {
        return a.empty() ? std::string("usage: unalias <name>") : console_.execute("alias " + a[0] + " unset");
    });
    C("bind", "bind <key> [command...] — привязать клавишу к команде (показывается в bind_list)", [&](auto& a) {
        static std::map<std::string, std::string> binds;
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
        binds[key] = joinArgs(a, 1);
        return "bound " + key + " -> \"" + binds[key] + "\"";
    });
    C("unbind", "unbind <key> — снять привязку клавиши", [&](auto& a) {
        if (a.empty()) return std::string("usage: unbind <key>");
        return console_.execute("bind " + a[0]);
    });
    C("bind_list", "bind_list — список привязок клавиш", [&](auto&) { return console_.execute("bind"); });
    C("unbindall", "unbindall — снять все привязки", [&](auto&) {
        return std::string("unbindall: use 'bind <key>' per key; binds are shown with bind_list");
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
    CV("fs_assets", "data/encombat.epk", "файл ассетов");
    CV("fs_logfile", "encombat.log", "файл журнала");
    CV("fs_shots", "shots", "каталог скриншотов");
    CV("snd_volume", "1.0", "громкость 0..1", 0, 1, true);
    CV("snd_musicvolume", "0.5", "громкость музыки 0..1", 0, 1, true);
    CV("snd_mute", "0", "выключить звук (0/1)", 0, 1, true);
    CV("snd_channels", "64", "максимум голосов", 1, 256, true);
    CV("snd_3d", "1", "3D-звук: панорама, ITD, высота (0/1)", 0, 1, true);
    CV("snd_doppler", "1", "эффект Доплера (0/1)", 0, 1, true);
    CV("snd_occlusion", "1", "окклюзия звука стенами (0/1)", 0, 1, true);
    CV("snd_speed_of_sound", "1", "задержка звука на скорости 343 м/с (0/1)", 0, 1, true);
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
        if (name == "r_fov") console_.setCvar("cl_fov", value, false);
        if (name == "snd_mute" && value != "0") audio_.stopAll();
        if (name == "r_nightvision") player_.nightVision = value != "0";
        if (name == "showfps") { showFps_ = value != "0"; console_.setCvar("r_showfps", value, false); }
        if (name == "r_showfps") showFps_ = value != "0";
        // Everything else is read back by applyCvars() (gravity, volume, sens, vignette).
        applyCvars();
    };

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
