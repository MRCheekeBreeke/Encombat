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

bool Game::init(const std::string& dataDir, bool dedicated, bool softwareRenderer) {
    dataDir_ = dataDir;
    dedicated_ = dedicated;
    g_game = this;
    g_console = &console_;
    g_script = &script_;
    g_particles = &particles_;

    Config cfg; cfg.load(dataDir + "/config.ini");
    Log::init(dataDir + "/encombat.log");
    LOGI(std::string("Encombat starting (dedicated=") + (dedicated ? "yes" : "no") + ")");

    script_.init(dataDir_);
    weaponLib_.init(script_.weaponDefs, script_.attachDefs);
    LOGI("arsenal: " + std::to_string(weaponLib_.weaponCount()) + " weapons, " +
         std::to_string(weaponLib_.attachmentCount()) + " attachments");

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

    if (!dedicated) {
        g_renderer = new Renderer();
        g_renderer->resize(1280, 720);
        if (!g_renderer->init(softwareRenderer)) {
            LOGE("renderer init failed");
            return false;
        }
        player_.sensScale = clampf(cfg.getFloat("input", "sensitivity", 1.0f), 0.1f, 5.0f);
        Text* t = new Text();
        t->loadFont(dataDir + "/fonts/russo-one.ttf", 40);       // slot 0: Cyrillic military display
        t->loadFont(dataDir + "/fonts/tektur-bold.ttf", 40);     // slot 1: Cyrillic industrial
        t->loadFont(dataDir + "/fonts/orbitron.ttf", 40);        // slot 2: digital HUD numerals
        t->useFont(0);
        g_gameText = t;
        menus_.init(dataDir_, *g_textureManager, *t);
        menus_.show(MenuScreen::Splash);
    }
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
}

bool Game::startMap(const std::string& name) {
    if (!world_.load(dataDir_, name)) return false;
    hasPlayed_ = true;
    inGame_ = true;
    menus_.show(MenuScreen::None);
    player_ = Player{};
    player_.pos = world_.spawnPos(0);
    player_.yaw = world_.spawnYaw(0);
    player_.name = "Operator";
    // Starting kit: two distinct weapons in any slots (no primary/secondary distinction)
    auto w1 = weaponLib_.create("AK-M82");
    auto w2 = weaponLib_.create("Kestrel .45");
    player_.giveWeapon(w1, 0);
    player_.giveWeapon(w2, 1);
    player_.activeSlot = 0;
    player_.reserve["5.56x45"] = 180;
    player_.reserve[weaponLib_.get("AK-M82")->ammoName] = 180;
    player_.reserve[weaponLib_.get("Kestrel .45")->ammoName] = 72;
    particles_.clear();
    grenades_.clear();
    spawnGroundWeapons();
    server_.setMapName(name);
    nightVisionReady_ = world_.level().nvAvailable;
    hud_.setMessage("MAP: " + world_.level().name, now_);
    script_.callHook("on_map_load", {name});
    LOGI("spawned on " + name + " at " + std::to_string(player_.pos.x) + "," + std::to_string(player_.pos.y) + "," + std::to_string(player_.pos.z));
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
    menus_.show(s);
    menus_.refresh(*this);
    inGame_ = (s == MenuScreen::None);
    if (g_window) g_window->setMouseCaptured(false);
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
        }
    }
    grenades_.erase(std::remove_if(grenades_.begin(), grenades_.end(), [](auto& g){ return !g.alive; }), grenades_.end());
}

void Game::interactPickup() {
    // F — использовать: подобрать оружие/снять патроны у ближайшего предмета.
    for (auto& gw : groundWeapons_) {
        if (!gw.active) continue;
        if (glm::length(Vec2(gw.weapon.pos.x - player_.pos.x, gw.weapon.pos.z - player_.pos.z)) > 2.2f) continue;
        if (std::abs(gw.weapon.pos.y - player_.pos.y) > 2.2f) continue;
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
        return;
    }
}

void Game::updatePickup() {
    prompt_.clear();
    for (auto& gw : groundWeapons_) {
        if (!gw.active) continue;
        if (glm::length(Vec2(gw.weapon.pos.x - player_.pos.x, gw.weapon.pos.z - player_.pos.z)) > 2.2f) continue;
        if (std::abs(gw.weapon.pos.y - player_.pos.y) > 2.2f) continue;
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
    now_ += dt;
    fpsFrames_++;
    fpsAccum_ += dt;
    if (fpsAccum_ >= 0.5f) { fps_ = int(fpsFrames_ / fpsAccum_); fpsFrames_ = 0; fpsAccum_ = 0; }
    if (g_physics) g_physics->step(dt);
    particles_.update(dt);
    audio_.update(dt);
    if (g_ballistics) g_ballistics->update(dt);
    if (dedicated_) { server_.pump(); return; }
    if (inGame_) {
        player_.update(dt, now_, g_window ? g_window->input() : dummyInput_, world_, weaponLib_, &particles_, *g_ballistics, audio_, !console_.fullOpen);
        updateGrenades(dt);
        updatePickup();
        server_.pump();
        client_.pump();
        Input& inp = g_window ? g_window->input() : dummyInput_;
        if (inp.pressed(Key::F)) interactPickup();
        if (nightVisionReady_ && inp.pressed(Key::N)) player_.nightVision = !player_.nightVision;
        if (g_renderer) {
            g_renderer->setNightVision(player_.nightVision);
            g_renderer->setDamageFlash(player_.damageFlash);
        }
        // check target hits via ballistics impacts
        const auto& tail = console_.output;
        (void)tail;
    }
}

void Game::render() {
    if (dedicated_ || !g_renderer) return;
    Renderer& r = *g_renderer;
    Text* txt = (Text*)g_gameText;
    Color sky = Color::hex(world_.level().skyHex);
    if (inGame_) {
        Camera cam = player_.camera();
        r.setCamera(cam);
        r.setFog(Color::hex(world_.level().fogHex), 30.0f, 150.0f);
        r.setLightScale(world_.level().night ? 0.22f : 1.0f);
        r.beginFrame(sky);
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
        particles_.render3D(r, cam, *g_textureManager);
        player_.renderViewModel(r, *g_modelManager, *g_textureManager, weaponLib_, float(r.width()) / float(r.height()));
        r.endFrame();
        hud_.render(r, *txt, *g_textureManager, player_, world_, weaponLib_, prompt_, now_);
        particles_.render2D(r, *g_textureManager);
        if (showFps_) txt->draw(r, r.width() - 90, 4, std::to_string(fps_) + " FPS", 14, Color(0.6f,0.9f,0.4f));
    } else {
        Camera cam; cam.pos = Vec3(0, 1.7f, 10);
        r.setCamera(cam);
        r.beginFrame(Color(0.03f,0.04f,0.05f));
        r.endFrame();
        menus_.render(r, *g_textureManager, *txt, now_);
    }
    // Console overlay (full window or top strip)
    if (console_.fullOpen) {
        float W = float(r.width()), H = float(r.height());
        r.drawRect2D(0, 0, W, H, Color(0,0,0,0.78f));
        int n = 0;
        for (int i = std::max(0, int(console_.output.size()) - 22); i < int(console_.output.size()); ++i)
            txt->draw(r, 14, 14 + n++ * 18, console_.output[i], 13, Color(0.75f,0.9f,0.65f), false);
        r.drawRect2D(0, H - 34, W, 34, Color(0.05f,0.08f,0.05f,0.95f));
        txt->draw(r, 12, H - 27, "> " + console_.input + "_", 16, Color(0.75f,1.0f,0.5f), false);
    } else if (console_.stripOpen) {
        float W = float(r.width());
        r.drawRect2D(0, 0, W, 30, Color(0.03f,0.06f,0.04f,0.88f));
        txt->draw(r, 10, 6, "> " + console_.input + "_", 15, Color(0.75f,1.0f,0.5f), false);
    }
}

void Game::handleInput(Input& input) {
    if (dedicated_) return;
    // Console toggle: ~ strip, Shift+~ full window
    if (input.pressed(Key::Grave)) {
        console_.fullOpen = input.down(Key::Shift);
        console_.stripOpen = !console_.fullOpen;
        console_.input.clear();
        if (!console_.fullOpen && !console_.stripOpen && g_window) g_window->setMouseCaptured(inGame_);
        return;
    }
    if (console_.stripOpen || console_.fullOpen) {
        std::string typed = input.takeText();
        for (char ch : typed) if (ch != '`' && ch != '~' && ch >= 32 && ch < 127) console_.input += ch;
        if (input.pressed(Key::Escape)) { console_.stripOpen = console_.fullOpen = false; return; }
        if (input.pressed(Key::Enter)) {
            console_.execute(console_.input);
            console_.input.clear();
            if (console_.stripOpen) { console_.stripOpen = false; if (g_window) g_window->setMouseCaptured(inGame_); }
            return;
        }
        if (input.pressed(Key::Backspace) && !console_.input.empty()) console_.input.pop_back();
        return;
    }
    if (!inGame_) { menus_.update(input, *this); return; }
    if (input.pressed(Key::Escape)) { showMenu(MenuScreen::SpecOps); return; }
    if (input.pressed(Key::F3)) showFps_ = !showFps_;
    if (g_window && !g_window->mouseCaptured()) {
        if (input.mousePressed(MouseBtn::Left)) g_window->setMouseCaptured(true);
    }
}

} // namespace enc
