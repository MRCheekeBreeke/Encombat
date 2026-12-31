#include "game.hpp"
#include "globals.hpp"
#include "window.hpp"
#include "renderer.hpp"
#include "text.hpp"
#include "texture.hpp"
#include "model.hpp"
#include "physics.hpp"
#include "ballistics.hpp"
#include "log.hpp"
#include "config.hpp"
#include <filesystem>

namespace enc {
namespace fs = std::filesystem;

// Shared with player.cpp (which pushes thrown grenades into it)
std::vector<Grenade>* g_grenades = nullptr;
// Shared with hud.cpp (minimap shows pickups on the ground)
std::vector<GroundWeapon>* g_groundWeapons = nullptr;

void Game::updateConsoleFromLog(Log::Level lvl, const std::string& line) {
    // Mirror every engine log line into the in-game console so warnings/errors are visible
    // without opening the log file. Uses the pre-wrapped output buffer.
    if (lvl == Log::Level::Trace) return;
    if ((lvl == Log::Level::Warn || lvl == Log::Level::Error) && !console_.fullOpen) console_.unreadAlerts++;
    // Keep console lines readable: strip the timestamp, keep [LEVEL] [category] message.
    std::string s = line;
    size_t p = s.find(']');
    if (p != std::string::npos && p + 2 < s.size()) s = s.substr(p + 2);
    console_.pushOutput(s);
}

bool Game::init(const std::string& dataDir, bool dedicated, bool softwareRenderer) {
    dataDir_ = dataDir;
    dedicated_ = dedicated;
    g_game = this;
    g_console = &console_;
    g_script = &script_;
    g_particles = &particles_;
    configPath_ = dataDir + "/config.ini";

    Config cfg; cfg.load(configPath_);
    settings_.sensitivity = clampf(cfg.getFloat("input", "sensitivity", 1.0f), 0.1f, 5.0f);
    settings_.fullscreen = lower(cfg.get("video", "mode", "windowed")) != "windowed";

    Log::init(dataDir + "/encombat.log",
              std::string("renderer: ") + (dedicated ? "dedicated-server" : (softwareRenderer ? "software" : "opengl")));
    Log::setSink([this](Log::Level l, const std::string& line) { updateConsoleFromLog(l, line); });
    LOGI("Encombat starting (dedicated=" + std::string(dedicated ? "yes" : "no") + ", renderer=" +
         (softwareRenderer ? "software" : "opengl") + ")", "core");
    LOGI_C("input", "sensitivity = " + std::to_string(settings_.sensitivity));
    LOGI_C("video", std::string("window mode = ") + (settings_.fullscreen ? "fullscreen" : "windowed"));

    script_.init(dataDir_);
    weaponLib_.init(script_.weaponDefs, script_.attachDefs);
    LOGI("arsenal: " + std::to_string(weaponLib_.weaponCount()) + " weapons, " +
         std::to_string(weaponLib_.attachmentCount()) + " attachments", "weapons");

    registerCommands();
    g_physics = new PhysicsWorld();
    g_ballistics = new Ballistics();
    g_ballistics->setQuery([this](const Vec3& a, const Vec3& b, Vec3& p, Vec3& n, int& m, RigidBody** body) {
        return traceSegment(a, b, p, n, m, body);
    });
    g_textureManager = new TextureManager();
    g_textureManager->init(dataDir_);
    g_modelManager = new ModelManager();
    g_modelManager->init(dataDir_, g_textureManager);
    g_audio = new AudioEngine();
    g_audio->init(dataDir_);
    g_grenades = &grenades_;
    g_groundWeapons = &groundWeapons_;

    if (!dedicated) {
        g_renderer = new Renderer();
        g_renderer->resize(1280, 720);
        if (!g_renderer->init(softwareRenderer)) {
            LOGE("renderer init failed");
            return false;
        }
        player_.sensScale = settings_.sensitivity;
        Text* t = new Text();
        t->loadFont(dataDir + "/fonts/russo-one.ttf", 40);       // slot 0: Cyrillic military display
        t->loadFont(dataDir + "/fonts/tektur-bold.ttf", 40);     // slot 1: Cyrillic industrial
        t->loadFont(dataDir + "/fonts/orbitron.ttf", 40);        // slot 2: digital HUD numerals
        t->useFont(0);
        g_gameText = t;
        menus_.init(dataDir_, *g_textureManager, *t);
        menus_.show(MenuScreen::Splash);
    }
    LOGI("init complete", "core");
    return true;
}

void Game::shutdown() {
    server_.stop(); client_.disconnect();
    delete g_ballistics; g_ballistics = nullptr;
    delete g_physics; g_physics = nullptr;
    delete g_audio; g_audio = nullptr;
    delete g_modelManager; g_modelManager = nullptr;
    delete g_textureManager; g_textureManager = nullptr;
    delete g_renderer; g_renderer = nullptr;
    g_grenades = nullptr;
    g_groundWeapons = nullptr;
    LOGI("shutdown complete", "core");
    // Drop the console sink before the Game object dies: the window/renderer retry path
    // logs (window creation) after a failed init, and a stale sink would call into a
    // destroyed Game. Log::shutdown right here would also be premature: after a failed
    // OpenGL attempt the fallback attempt calls Log::init again (appends to the same file).
    Log::setSink(nullptr);
    if (g_game == this) g_game = nullptr;
}

void Game::saveSettings() {
    if (configPath_.empty()) return;
    Config cfg; cfg.load(configPath_);
    cfg.setFloat("input", "sensitivity", settings_.sensitivity);
    cfg.set("video", "mode", settings_.fullscreen ? "fullscreen" : "windowed");
    if (!cfg.save(configPath_)) LOGW("could not save " + configPath_, "config");
    else LOGI("settings saved to " + configPath_, "config");
}

void Game::applyWindowSettings() {
    if (!g_window) return;
    g_window->setDisplayMode(settings_.fullscreen ? DisplayMode::Fullscreen : DisplayMode::Windowed);
    if (g_window->nativeHandle() && g_renderer) {
        g_renderer->resize(g_window->width(), g_window->height());
    }
}

void Game::setPaused(bool p) {
    if (paused_ == p) return;
    paused_ = p;
    if (p) {
        pauseShownAt_ = now_;
        menus_.show(MenuScreen::Pause);
        menus_.refresh(*this);
        if (g_window) g_window->setMouseCaptured(false);
        LOGI("game paused", "game");
    } else {
        menus_.show(MenuScreen::None);
        if (g_window && inGame_) g_window->setMouseCaptured(true);
        LOGI("game resumed", "game");
    }
}

void Game::onWindowResize(int w, int h) {
    LOGI("window resized to " + std::to_string(w) + "x" + std::to_string(h), "video");
    if (g_renderer) g_renderer->resize(w, h);
}

bool Game::startMap(const std::string& name) {
    if (!world_.load(dataDir_, name)) {
        LOGE("failed to load map: " + name, "world");
        return false;
    }
    hasPlayed_ = true;
    inGame_ = true;
    paused_ = false;
    menus_.show(MenuScreen::None);
    player_ = Player{};
    player_.noclip = noclip_;                              // keep the console 'noclip' state across map loads
    player_.pos = world_.spawnPos(0) - Vec3(0, 1.7f, 0);   // spawn points are eye positions
    player_.eyeBlend = player_.eyeHeight();
    player_.yaw = world_.spawnYaw(0);
    player_.name = "Operator";
    player_.sensScale = settings_.sensitivity;
    // Starting kit: two distinct weapons in any slots (no primary/secondary distinction)
    auto w1 = weaponLib_.create("AK-M82");
    auto w2 = weaponLib_.create("Kestrel .45");
    player_.giveWeapon(w1, 0);
    player_.giveWeapon(w2, 1);
    player_.activeSlot = 0;
    player_.reserve["5.56x45"] = 180;
    if (weaponLib_.get("AK-M82")) player_.reserve[weaponLib_.get("AK-M82")->ammoName] = 180;
    if (weaponLib_.get("Kestrel .45")) player_.reserve[weaponLib_.get("Kestrel .45")->ammoName] = 72;
    particles_.clear();
    grenades_.clear();
    if (g_ballistics) g_ballistics->clear();
    spawnGroundWeapons();
    server_.setMapName(name);
    nightVisionReady_ = world_.level().nvAvailable;
    hud_.setMessage("MAP: " + world_.level().name, now_);
    script_.callHook("on_map_load", {name});
    LOGI("spawned on " + name + " at " + std::to_string(player_.pos.x) + "," + std::to_string(player_.pos.y) + "," +
         std::to_string(player_.pos.z), "game");
    return true;
}

void Game::spawnGroundWeapons() {
    groundWeapons_.clear();
    const auto& wdefs = world_.groundWeapons();
    for (size_t i = 0; i < wdefs.size(); ++i) {
        GroundWeapon gw;
        gw.weapon = weaponLib_.create(wdefs[i].defName, wdefs[i].attachments);
        gw.weapon.pos = wdefs[i].pos;
        gw.weapon.onGround = true;
        gw.bob = float(i) * 0.7f;
        groundWeapons_.push_back(gw);
    }
}

void Game::showMenu(MenuScreen s) {
    bool wasPaused = paused_;
    paused_ = (s == MenuScreen::Pause);
    if (s == MenuScreen::Pause) pauseShownAt_ = now_;
    if (s == MenuScreen::None) inGame_ = true;
    else if (s != MenuScreen::Pause) inGame_ = false;
    menus_.show(s);
    menus_.refresh(*this);
    if (g_window) g_window->setMouseCaptured(s == MenuScreen::None && inGame_);
    if (wasPaused && s != MenuScreen::Pause) LOGI("game resumed", "game");
    if (s == MenuScreen::Pause && !wasPaused) LOGI("game paused", "game");
}

bool Game::traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const {
    return world_.traceSegment(a, b, point, normal, material, body);
}

void Game::updateGrenades(float dt) {
    for (auto& g : grenades_) {
        if (!g.alive) continue;
        g.fuse -= dt;
        g.vel.y -= 9.81f * dt;
        Vec3 next = g.pos + g.vel * dt;
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        if (world_.traceSegment(g.pos, next, hit, nrm, mat, &body)) {
            g.pos = hit + nrm * 0.06f;
            g.vel = glm::reflect(g.vel, nrm) * 0.45f;
            g.angVel *= 0.7f;
        } else g.pos = next;
        if (g.fuse <= 0) {
            g.alive = false;
            if (g.flash) {
                particles_.spawnExplosion(g.pos, 1.0f);
                audio_.play("snd/flashbang.ews", 1.0f);
                float d = glm::length(g.pos - player_.camera().pos);
                if (d < 14.0f) {
                    particles_.screenEffect("tex/flash.etx", 0.5f, 0.5f, 2.8f, clampf(3.5f - d*0.2f, 0.4f, 3.0f), Color(1,1,1,1));
                }
            } else {
                particles_.spawnExplosion(g.pos, 3.5f);
                audio_.play("snd/explosion.ews", 1.0f);
                float d = glm::length(g.pos - player_.camera().pos);
                if (d < 6.0f && !god_) player_.takeDamage((1.0f - d/6.0f) * 95.0f, now_, &particles_);
            }
            LOGD_C("game", "grenade detonated at " + std::to_string(g.pos.x) + "," + std::to_string(g.pos.z));
        }
    }
    grenades_.erase(std::remove_if(grenades_.begin(), grenades_.end(), [](auto& g){ return !g.alive; }), grenades_.end());
}

void Game::interactPickup() {
    // F — использовать: подобрать оружие/снять патроны у ближайшего предмета.
    for (auto& gw : groundWeapons_) {
        if (!gw.active) continue;
        if (glm::length(Vec2(gw.weapon.pos.x - player_.pos.x, gw.weapon.pos.z - player_.pos.z)) > 2.2f) continue;
        if (std::abs(gw.weapon.pos.y - (player_.pos.y + player_.eyeHeight())) > 2.2f) continue;
        const WeaponDef* gd = weaponLib_.get(gw.weapon.defName);
        const WeaponInstance* a = player_.active();
        bool identical = (a && a->identicalTo(gw.weapon)) ||
                         (player_.hasWeapon[0] && player_.hasWeapon[1] &&
                          (player_.slots[0].identicalTo(gw.weapon) || player_.slots[1].identicalTo(gw.weapon)));
        if (identical) { hud_.setMessage("ИДЕНТИЧНОЕ ОРУЖИЕ — ПОДБОР НЕВОЗМОЖЕН", now_); return; }
        bool sameClass = gd && ((a && gw.weapon.sameClassAs(*a, weaponLib_)) ||
                         (player_.hasWeapon[0] && player_.hasWeapon[1] &&
                          (player_.slots[0].sameClassAs(gw.weapon, weaponLib_) || player_.slots[1].sameClassAs(gw.weapon, weaponLib_))));
        if (sameClass) {
            if (gw.weapon.magAmmo > 0) {
                int& res = player_.reserve[gd->ammoName];
                const int scavenged = gw.weapon.magAmmo;
                res += scavenged;
                gw.weapon.magAmmo = 0;
                audio_.play("snd/pickup.ews", 0.6f);
                hud_.setMessage("ПАТРОНЫ ИЗ МАГАЗИНА: +" + std::to_string(scavenged), now_);
                LOGI("scavenged " + std::to_string(scavenged) + " rounds of " + gd->ammoName, "game");
            }
            return;
        }
        // Dissimilar weapon: own distinct instance; its magazine ammo is never inherited
        if (!a || !player_.hasWeapon[1] || player_.active() == &player_.slots[player_.activeSlot]) {
            player_.giveWeapon(gw.weapon, player_.hasWeapon[0] && player_.hasWeapon[1] ? player_.activeSlot : -1);
        }
        gw.active = false;
        audio_.play("snd/pickup.ews");
        hud_.setMessage("ПОДОБРАНО: " + gd->name, now_);
        LOGI("picked up " + gd->name, "game");
        return;
    }
}

void Game::updatePickup() {
    prompt_.clear();
    for (auto& gw : groundWeapons_) {
        if (!gw.active) continue;
        if (glm::length(Vec2(gw.weapon.pos.x - player_.pos.x, gw.weapon.pos.z - player_.pos.z)) > 2.2f) continue;
        if (std::abs(gw.weapon.pos.y - (player_.pos.y + player_.eyeHeight())) > 2.2f) continue;
        const WeaponDef* gd = weaponLib_.get(gw.weapon.defName);
        const WeaponInstance* a = player_.active();
        bool identical = (a && a->identicalTo(gw.weapon)) ||
                         (player_.hasWeapon[0] && player_.hasWeapon[1] &&
                          (player_.slots[0].identicalTo(gw.weapon) || player_.slots[1].identicalTo(gw.weapon)));
        if (identical) { prompt_ = "ИДЕНТИЧНОЕ ОРУЖИЕ — ПОДБОР НЕВОЗМОЖЕН"; return; }
        bool sameClass = gd && ((a && gw.weapon.sameClassAs(*a, weaponLib_)) ||
                         (player_.hasWeapon[0] && player_.hasWeapon[1] &&
                          (player_.slots[0].sameClassAs(gw.weapon, weaponLib_) || player_.slots[1].sameClassAs(gw.weapon, weaponLib_))));
        if (sameClass) {
            prompt_ = "F — ЗАБРАТЬ ПАТРОНЫ (" + std::to_string(gw.weapon.magAmmo) + ")   //   " + (gd ? gd->name : "?");
            return;
        }
        prompt_ = "F — ПОДОБРАТЬ: " + (gd ? gd->name : "?");
        return;
    }
}

Input& Game::input() {
    return g_window ? g_window->input() : dummyInput_;
}

void Game::tick(float dt) {
    fpsFrames_++;
    fpsAccum_ += dt;
    if (fpsAccum_ >= 0.5f) { fps_ = int(fpsFrames_ / fpsAccum_); fpsFrames_ = 0; fpsAccum_ = 0; }

    // Service the system clipboard before the input frame ends: the console requests a paste
    // (Ctrl+V) or a copy (Ctrl+C) and the window backend owns the OS clipboard.
    if (g_window) {
        Input& wi = g_window->input();
        if (wi.wantPaste()) {
            std::string clip = g_window->clipboardGet();
            std::string clean;
            for (char ch : clip) if (ch == '\t') clean += ' '; else if ((unsigned char)ch >= 32 || ch == '\n') clean += ch;
            // Single line console input: replace newlines with spaces.
            for (auto& ch : clean) if (ch == '\n' || ch == '\r') ch = ' ';
            wi.pasteText(clean);
        }
        std::string toCopy;
        if (wi.takeCopyRequest(toCopy)) g_window->clipboardSet(toCopy);
    }

    if (dedicated_) {
        now_ += dt;
        if (g_physics) g_physics->step(dt);
        if (g_ballistics) g_ballistics->update(dt);
        server_.pump();
        return;
    }
    // Pause: the world is frozen. Only the menu (and the console overlay) tick.
    if (paused_) {
        particles_.update(0.0f);
        return;
    }
    now_ += dt;
    if (g_physics) g_physics->step(dt);
    particles_.update(dt);
    audio_.update(dt);
    if (g_ballistics) g_ballistics->update(dt);
    if (inGame_) {
        Input& inp = g_window ? g_window->input() : dummyInput_;
        player_.update(dt, now_, inp, world_, weaponLib_, &particles_, *g_ballistics, audio_, !console_.fullOpen && !console_.stripOpen);
        updateGrenades(dt);
        updatePickup();
        server_.pump();
        client_.pump();
        if (inp.pressed(Key::F)) interactPickup();
        if (nightVisionReady_ && inp.pressed(Key::N)) player_.nightVision = !player_.nightVision;
        if (g_renderer) {
            g_renderer->setNightVision(player_.nightVision);
            g_renderer->setDamageFlash(player_.damageFlash);
        }
    } else {
        audio_.update(dt);
    }
}

void Game::render() {
    if (dedicated_ || !g_renderer) return;
    Renderer& r = *g_renderer;
    Text* txt = (Text*)g_gameText;
    Color sky = Color::hex(world_.level().skyHex);
    bool showGame = inGame_ && world_.loaded();
    if (showGame) {
        Camera cam = player_.camera();
        r.setCamera(cam);
        r.setFog(Color::hex(world_.level().fogHex), world_.level().fogStart, world_.level().fogEnd);
        r.setLightScale(world_.level().night ? 0.22f : 1.0f);
        r.setSky(world_.loaded() ? g_textureManager->get(world_.level().skyTex) : 0);
        r.beginFrame(sky);
        // Pass 0: world geometry, props, decals, particles and bullet impacts.
        r.beginPass(0);
        world_.render(r, *g_textureManager, *g_modelManager);
        // ground weapons
        for (auto& gw : groundWeapons_) {
            if (!gw.active) continue;
            const WeaponDef* d = weaponLib_.get(gw.weapon.defName);
            if (!d) continue;
            Mat4 m = glm::translate(glm::identity<Mat4>(), gw.weapon.pos + Vec3(0, 0.18f + std::sin(now_*2 + gw.bob)*0.02f, 0));
            m = glm::rotate(m, now_ * 0.4f + gw.bob, Vec3(0,1,0));
            const Model* model = g_modelManager->load(d->model);
            if (model) g_modelManager->draw(model, m);
            else r.drawBox(gw.weapon.pos + Vec3(0, 0.18f, 0), Vec3(0.12f, 0.14f, 0.55f), Color(0.25f,0.27f,0.30f));
        }
        // grenades
        for (auto& g : grenades_) {
            r.drawBox(g.pos, Vec3(0.09f), g.flash ? Color(0.8f,0.8f,0.85f) : Color(0.25f,0.32f,0.22f));
        }
        particles_.renderDecals(r, cam, *g_textureManager);
        particles_.render3D(r, cam, *g_textureManager);
        r.flushPass(0);
        // Pass 1: the weapon view model always sits on top (own depth buffer). Previously it
        // shared the depth buffer with the particles, so a muzzle flash quad in front of the
        // camera covered the gun and made it "disappear".
        r.beginPass(1);
        player_.renderViewModel(r, *g_modelManager, *g_textureManager, weaponLib_, float(r.width()) / float(r.height()));
        r.flushPass(1);
        r.endFrame();
        hud_.render(r, *txt, *g_textureManager, player_, world_, weaponLib_, prompt_, now_);
        particles_.render2D(r, *g_textureManager);
        if (showFps_) txt->draw(r, r.width() - 90, 4, std::to_string(fps_) + " FPS", 14, Color(0.6f,0.9f,0.4f));
        if (paused_) {
            // Freeze-frame: re-render the pause menu over the last game frame.
            menus_.renderPause(r, *g_textureManager, *txt, now_);
        }
    } else {
        Camera cam; cam.pos = Vec3(0, 1.7f, 10);
        r.setCamera(cam);
        r.setSky(0);
        r.beginFrame(Color(0.03f,0.04f,0.05f));
        r.endFrame();
        menus_.render(r, *g_textureManager, *txt, now_);
    }
    // Console overlay (full window or top strip)
    if (console_.fullOpen) {
        float W = float(r.width()), H = float(r.height());
        r.drawRect2D(0, 0, W, H, Color(0,0,0,0.80f));
        // Header bar
        r.drawRect2D(0, 0, W, 26, Color(0.05f,0.09f,0.05f,0.92f));
        txt->draw(r, 10, 5, "КОНСОЛЬ   TAB — дополнение   ↑↓ — история   Ctrl+C / Ctrl+V — копировать/вставить   ~ / ESC — закрыть",
                  12, Color(0.6f,0.85f,0.6f), false);
        const float lineH = 17.0f;
        int maxLines = std::max(4, int((H - 34.0f - 34.0f) / lineH));
        int total = int(console_.output.size());
        int first = std::max(0, total - maxLines);
        for (int i = first; i < total; ++i) {
            int row = i - first;
            const std::string& line = console_.output[i];
            bool isCmd = !line.empty() && line[0] == '>';
            Color c = isCmd ? Color(0.85f,0.92f,0.75f) : Color(0.72f,0.88f,0.64f);
            if (line.find("[ERROR]") != std::string::npos)
                c = Color(1.0f,0.55f,0.45f);
            else if (line.find("[WARN]") != std::string::npos)
                c = Color(0.95f,0.85f,0.5f);
            txt->draw(r, 12, 32 + row * lineH, line, 13, c, false);
        }
        r.drawRect2D(0, H - 34, W, 34, Color(0.05f,0.08f,0.05f,0.95f));
        // Input line (scroll so the caret stays visible on long commands)
        std::string shown = "> " + console_.input + "_";
        float maxW = W - 24.0f;
        while (txt->measure(shown, 16) > maxW && shown.size() > 4) shown = shown.substr(1);
        txt->draw(r, 12, H - 27, shown, 16, Color(0.75f,1.0f,0.5f), false);
        if (console_.copyNotice) txt->draw(r, W - 260, 8, "СКОПИРОВАНО", 12, Color(0.9f,0.9f,0.5f), false);
    } else if (console_.stripOpen) {
        float W = float(r.width());
        r.drawRect2D(0, 0, W, 30, Color(0.03f,0.06f,0.04f,0.88f));
        std::string shown = "> " + console_.input + "_";
        while (txt->measure(shown, 15) > W - 24.0f && shown.size() > 4) shown = shown.substr(1);
        txt->draw(r, 10, 6, shown, 15, Color(0.75f,1.0f,0.5f), false);
    }
    if (!console_.fullOpen && !console_.stripOpen && console_.unreadAlerts > 0 && inGame_) {
        // Small badge hint: last warning/error is hidden in the console.
        txt->draw(r, float(r.width()) - 190, 22, "ЖУРНАЛ: " + std::to_string(console_.unreadAlerts) + " ( ~ )",
                  11, Color(0.95f,0.8f,0.4f));
    }
}

// Console key handling shared by both console modes. Returns true if the input was consumed.
void Game::handleConsoleInput(Input& input) {
    // Open/close toggle: bare ~ opens the full console; Shift+~ opens/closes the strip.
    if (input.pressed(Key::Grave)) {
        if (!console_.fullOpen && !console_.stripOpen) {
            console_.fullOpen = true;
            console_.stripOpen = false;
            console_.clearInput();
            console_.unreadAlerts = 0;
            if (g_window) g_window->setMouseCaptured(false);
            LOGI("console opened", "console");
            return;
        }
        if (console_.fullOpen || console_.stripOpen) {
            console_.fullOpen = console_.stripOpen = false;
            console_.clearInput();
            if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
            return;
        }
    }
    if (!console_.fullOpen && !console_.stripOpen) return;

    // Typed characters (WM_CHAR stream). Backspace/Enter are edge triggered below and are
    // filtered out of the text stream by the window procedure.
    std::string typed = input.takeText();
    for (char ch : typed) {
        if (ch == '`' || ch == '~') continue;
        if ((unsigned char)ch >= 32) console_.insertText(std::string(1, (char)ch));
    }
    if (input.pressed(Key::Escape)) {
        console_.fullOpen = console_.stripOpen = false;
        console_.clearInput();
        if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
        return;
    }
    if (input.pressed(Key::Enter)) {
        std::string cmd = console_.input;
        console_.clearInput();
        console_.execute(cmd);
        if (console_.stripOpen) {
            console_.stripOpen = false;
            if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
        }
        return;
    }
    if (input.pressed(Key::Backspace) && !console_.input.empty()) console_.input.pop_back();
    // History (Up/Down), completion (Tab)
    if (input.pressed(Key::Up)) console_.historyUp();
    if (input.pressed(Key::Down)) console_.historyDown();
    if (input.pressed(Key::Tab)) console_.tabComplete();
    // Clipboard: Ctrl+C copies input/selection, Ctrl+V requests a paste from the window.
    bool ctrl = input.down(Key::Ctrl) || input.down(Key::CtrlLeft) || input.down(Key::CtrlRight);
    if (ctrl && input.pressed(Key::C)) {
        if (console_.copySelection()) {
            input.requestCopy(console_.clipboard);
            console_.copyNotice = true;
        }
    }
    if (ctrl && input.pressed(Key::V)) input.requestPaste();
}

void Game::handleInput(Input& input) {
    if (dedicated_) return;
    // The console swallows all game input while it is open (movement, fire, menu keys).
    handleConsoleInput(input);
    if (console_.fullOpen || console_.stripOpen) return;

    if (!inGame_) { menus_.update(input, *this); return; }
    if (paused_) { menus_.update(input, *this); return; }

    if (input.pressed(Key::Escape)) {
        setPaused(true);
        return;
    }
    if (input.pressed(Key::F3)) showFps_ = !showFps_;
    if (g_window && !g_window->mouseCaptured()) {
        if (input.mousePressed(MouseBtn::Left)) g_window->setMouseCaptured(true);
    }
}

} // namespace enc
