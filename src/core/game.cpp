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
#include <fstream>
#include <ctime>
#include <cstring>

namespace enc {
namespace fs = std::filesystem;

// Shared with player.cpp (which pushes thrown grenades into it)
std::vector<Grenade>* g_grenades = nullptr;
// Shared with hud.cpp (minimap shows pickups on the ground)
std::vector<GroundWeapon>* g_groundWeapons = nullptr;

void Game::updateConsoleFromLog(Log::Level lvl, const std::string& line) {
    // Mirror every engine log line into the in-game console, styled by level and tagged
    // with its source ([CLI] / [SRV]) and category so client and server messages are
    // distinguishable at a glance. Uses the raw (unwrapped) log line.
    if (lvl == Log::Level::Trace) return;
    console_.pushLog(line);
}

bool Game::init(const std::string& dataDir, bool dedicated, bool softwareRenderer, bool readOnlyConfig) {
    dataDir_ = dataDir;
    persistConfig_ = !readOnlyConfig;
    dedicated_ = dedicated;
    g_game = this;
    g_console = &console_;
    g_script = &script_;
    g_particles = &particles_;
    configPath_ = dataDir + "/config.ini";

    Config cfg; cfg.load(configPath_);
    settings_.sensitivity = clampf(cfg.getFloat("input", "sensitivity", 1.0f), 0.1f, 5.0f);
    settings_.fullscreen = lower(cfg.get("video", "mode", "windowed")) != "windowed";

    // Default log source for everything that does not tag itself: client for the game
    // app, server for the dedicated server build.
    Log::setDefaultSource(dedicated ? "server" : "client");
    // The dedicated server keeps its own log (data/server.log) so a client session log and a
    // server session log never overwrite each other in data/encombat.log. fs_logfile persists
    // its choice in config.ini ([log] file) and is read here, before the log is opened.
    std::string logName = cfg.get("log", "file", "encombat.log");
    if (logName.empty()) logName = "encombat.log";
    std::string logPath = serverLogPath_.empty() ? (dataDir + "/" + logName) : serverLogPath_;
    Log::init(logPath,
              std::string("renderer: ") + (dedicated ? "dedicated-server" : (softwareRenderer ? "software" : "opengl")));
    Log::setSink([this](Log::Level l, const std::string& line) { updateConsoleFromLog(l, line); });
    if (dedicated) {
        LOGS_I("core", "Encombat starting (dedicated=yes, headless)");
        LOGD_C("input", "dedicated server has no local input device");
    } else {
        LOGC_I("core", std::string("Encombat starting (dedicated=no, renderer=") + (softwareRenderer ? "software" : "opengl") + ")");
        LOGC_I("input", "sensitivity = " + std::to_string(settings_.sensitivity));
        LOGC_I("video", std::string("window mode = ") + (settings_.fullscreen ? "fullscreen" : "windowed"));
    }

    script_.init(dataDir_);
    installScriptApi();
    hookMark_ = script_.hookMark();      // global hooks; map scripts stack on top of these
    weaponLib_.init(script_.weaponDefs, script_.attachDefs);
    LOGI_C("weapons", "arsenal: " + std::to_string(weaponLib_.weaponCount()) + " weapons, " +
                      std::to_string(weaponLib_.attachmentCount()) + " attachments");

    registerCommands();
    // Settings saved by the settings screen live in config.ini under [cvars]; applying them
    // right after the cvars exist means the very first applyCvars() below sees them.
    if (persistConfig_) {
        int applied = 0;
        for (auto& k : cfg.keys("cvars")) {
            std::string v = cfg.get("cvars", k, "");
            if (v.empty() || !console_.hasCvar(k)) continue;
            if (console_.setCvar(k, v, true)) ++applied;
        }
        if (applied) LOGI_C("config", "applied " + std::to_string(applied) + " saved setting(s) from config.ini [cvars]");
    }
    g_physics = new PhysicsWorld();
    g_ballistics = new Ballistics();
    g_ballistics->setQuery([this](const Vec3& a, const Vec3& b, Vec3& p, Vec3& n, int& m, RigidBody** body) {
        return traceSegment(a, b, p, n, m, body);
    });
    // Ballistic ordnance detonations (grenade launchers, underbarrel 40 mm, rockets) and
    // bullet impacts are routed back into the game world for damage, effects and sound.
    g_ballistics->setExplosionCallback([this](const Vec3& pos, float radius, float damage, bool flash, int ownerId) {
        onExplosion(pos, radius, damage, flash, ownerId);
    });
    g_ballistics->setImpactCallback([this](const Vec3& pos, const Vec3& normal, int material, int ownerId, bool heavy) {
        onBulletImpact(pos, normal, material, ownerId, heavy);
    });
    g_ballistics->setBounceCallback([this](const Vec3& pos) {
        audio_.playAt("snd/grenade_bounce.ews", 0.8f, randf(0.9f, 1.1f), pos);
    });
    // Decal surface probes: each bullet hole is a small patch that is snapped onto the
    // geometry it hit (so a mark on a barrel or a car door bends around the shape instead of
    // hovering as a flat quad), and marks on dynamic bodies follow the body as it moves.
    particles_.setSurfaceQuery([this](const Vec3& from, const Vec3& dir, float reach, Vec3& hit, Vec3& nrm) {
        Vec3 point, n;
        int mat = 0; RigidBody* body = nullptr;
        if (!world_.traceSegment(from, from + dir * reach, point, n, mat, &body)) return false;
        if (mat < 0) return false;                 // invisible boundary: no surface
        hit = point; nrm = n;
        return true;
    });
    particles_.setBodyTransformQuery([](int kind, uint32_t id, Mat4& out) {
        if (!g_physics) return false;
        RigidBody* b = g_physics->bodyById(id, kind);
        if (!b) return false;
        out = b->transform();
        return true;
    });
    g_textureManager = new TextureManager();
    {
        // fs_assets: archive file name relative to the data directory (or an absolute path).
        // The choice is persisted in config.ini ([fs] assets) by the cvar change handler and
        // read back here, so a saved setting survives the restart it needs to take effect.
        std::string epk = console_.cvarValue("fs_assets");
        if (epk.empty() || epk == "assets.epk") {
            std::string fromCfg = cfg.get("fs", "assets", "");
            if (!fromCfg.empty()) epk = fromCfg;
        }
        if (epk.empty()) epk = "assets.epk";
        std::string cand = (!epk.empty() && (epk[0] == '/' || (epk.size() > 1 && epk[1] == ':'))) ? epk : (dataDir_ + "/" + epk);
        g_textureManager->init(dataDir_);
        if (epk != "assets.epk") {
            if (std::ifstream(cand, std::ios::binary).good()) {
                g_textureManager->archive().load(cand);
                LOGI_C("render", "assets archive: " + cand);
            } else {
                LOGW_C("render", "fs_assets: " + cand + " not readable, using assets.epk");
            }
        }
    }
    g_modelManager = new ModelManager();
    g_modelManager->init(dataDir_, g_textureManager);
    // g_audio points at the live engine owned by Game: main() starts the OS audio sink on
    // it, the console talks to it, and the mixer actually has voices to play. (An earlier
    // version allocated a second, empty AudioEngine here, so every game sound went into
    // an engine nobody was listening to.)
    g_audio = &audio_;
    audio_.init(dataDir_);
    // Persisted DSP chains ([audio] dsp_master / dsp_global / dsp_sound.<name>) come back
    // before the first map starts, so a saved sound design is active from the menu on.
    if (persistConfig_) {
        std::string m = cfg.get("audio", "dsp_master", "");
        if (!m.empty()) {
            std::string e;
            if (!audio_.setMasterChain(m, &e)) LOGW_C("audio", "config [audio] dsp_master: " + e);
        }
        std::string g = cfg.get("audio", "dsp_global", "");
        if (!g.empty()) {
            std::string e;
            if (!audio_.setGlobalChain(g, &e)) LOGW_C("audio", "config [audio] dsp_global: " + e);
        }
        for (auto& k : cfg.keys("audio")) {
            if (k.rfind("dsp_sound.", 0) != 0) continue;
            std::string spec = cfg.get("audio", k, "");
            if (spec.empty()) continue;
            std::string e;
            if (!audio_.setSoundChain(k.substr(10), spec, &e)) LOGW_C("audio", "config [audio] " + k + ": " + e);
        }
        if (!audio_.masterChainName().empty() || !audio_.globalChainName().empty() || !audio_.soundChainRules().empty())
            LOGI_C("audio", "DSP chains restored from config: " + audio_.dspSummary());
    }
    g_grenades = &grenades_;
    g_groundWeapons = &groundWeapons_;

    if (!dedicated) {
        g_renderer = new Renderer();
        g_renderer->resize(1280, 720);
        if (!g_renderer->init(softwareRenderer)) {
            LOGE_C("render", "renderer init failed");
            return false;
        }
        player_.sensScale = settings_.sensitivity;
        // cvars loaded by registerCommands() -> apply the persisted/console values to the
        // engine subsystems once the window and physics exist.
        applyCvars();
        Text* t = new Text();
        t->loadFont(dataDir + "/fonts/russo-one.ttf", 40);       // slot 0: Cyrillic military display
        t->loadFont(dataDir + "/fonts/tektur-bold.ttf", 40);     // slot 1: Cyrillic industrial
        t->loadFont(dataDir + "/fonts/orbitron.ttf", 40);        // slot 2: digital HUD numerals
        t->useFont(0);
        g_gameText = t;
        console_.attachText(t);
        menus_.init(dataDir_, *g_textureManager, *t);
        menus_.show(MenuScreen::Splash);
    }
    if (dedicated) LOGS_I("core", "init complete (dedicated server)");
    else LOGC_I("core", "init complete");
    return true;
}

// Pushes the current cvar values into the engine subsystems. Called after the cvars are
// registered (window/physics now exist) and whenever a cvar changes from the console.
void Game::applyCvars() {
    auto getI = [&](const char* n, int d) {
        if (!console_.hasCvar(n)) return d;
        try { return std::stoi(console_.cvarValue(n)); } catch (...) { return d; }
    };
    auto getF = [&](const char* n, float d) {
        if (!console_.hasCvar(n)) return d;
        try { return std::stof(console_.cvarValue(n)); } catch (...) { return d; }
    };
    if (g_physics) {
        float g = -getF("phys_gravity", 9.81f);
        if (console_.hasCvar("sv_gravity")) g = -getF("sv_gravity", 800.0f) / 100.0f;
        g_physics->setGravity(Vec3(0, g, 0));
        g_physics->setFrictionScale(getF("phys_friction", 0.8f));
        g_physics->setAirScale(getF("phys_airspeed", 30.0f) / 30.0f);
        g_physics->setSubsteps(getI("phys_substeps", 0));
        g_physics->setTimeScale(getF("phys_timescale", 1.0f));
    }
    // Player locomotion is tuned by the same physics cvar family: the world bodies use
    // phys_gravity / sv_gravity, the player has its own weight (phys_playergravity) plus
    // explicit speed / jump / traction knobs.
    player_.gravity = getF("phys_playergravity", 15.0f);
    player_.jumpSpeed = getF("phys_jump", 5.4f);
    player_.runSpeed = getF("phys_runspeed", 4.8f);
    player_.sprintSpeed = getF("phys_sprintspeed", 7.2f);
    player_.crouchSpeed = getF("phys_crouchspeed", 3.0f);
    player_.proneSpeed = getF("phys_pronespeed", 1.5f);
    player_.moveAccel = getF("phys_accel", 12.0f);
    player_.airAccel = getF("phys_airaccel", 3.0f);
    player_.friction = getF("phys_playerfriction", 1.0f);
    player_.airControl = getF("phys_aircontrol", 1.0f);
    player_.stepHeight = getF("phys_stepheight", 0.45f);
    player_.slideSlope = getF("phys_slideslope", 1.0f);
    if (g_ballistics) {
        // wind is a standalone command; keep whatever was set.
    }
    float sndVol = clampf(getF("snd_volume", 1.0f), 0.0f, 1.0f);
    if (getI("snd_mute", 0) != 0) sndVol = 0.0f;
    audio_.setMasterGain(sndVol);
    audio_.setMusicGain(clampf(getF("snd_musicvolume", 0.5f), 0.0f, 1.0f));
    audio_.setMaxVoices(size_t(std::max(1, getI("snd_channels", 64))));
    audio_.set3DEnabled(getI("snd_3d", 1) != 0);
    audio_.setBinauralEnabled(getI("snd_hrtf", 1) != 0);
    audio_.setDopplerEnabled(getI("snd_doppler", 1) != 0);
    audio_.setOcclusionEnabled(getI("snd_occlusion", 1) != 0);
    audio_.setSpeedOfSoundDelay(getI("snd_speed_of_sound", 1) != 0);
    audio_.setDspEnabled(getI("snd_dsp", 1) != 0);
    audio_.setEnvironmentEnabled(getI("snd_env", 1) != 0);
    settings_.sensitivity = clampf(getF("sensitivity", 1.0f), 0.1f, 5.0f);
    player_.sensScale = settings_.sensitivity;
    if (g_renderer) {
        g_renderer->setVignette(clampf(getF("r_vignette", 0.0f), 0.0f, 1.0f));
        g_renderer->setGamma(getF("r_gamma", 1.0f));
        g_renderer->setWireframe(getI("r_wireframe", 0) != 0);
    }
    // ---- player / camera ----
    // cl_fov is the canonical FOV cvar (r_fov mirrors it for the old command name).
    float fov = getF("r_fov", 75.0f);
    if (console_.hasCvar("cl_fov") && !console_.cvarValue("cl_fov").empty()) fov = getF("cl_fov", fov);
    if (console_.hasCvar("cl_fovscale") && !console_.cvarValue("cl_fovscale").empty()) {
        float k = getF("cl_fovscale", 1.0f);
        if (k > 0.1f) fov *= k;                           // fovscale is a multiplier, fov the base
    }
    player_.baseFov = clampf(fov, 40.0f, 140.0f);
    player_.zoomFov = clampf(getF("r_zoom", 1.0f), 0.3f, 4.0f);
    player_.autoReload = getI("cl_autoreload", 0) != 0;
    player_.autoJump = getI("phys_autojump", 0) != 0;
    player_.sprintToggle = getI("cl_sprinttoggle", 0) != 0;
    player_.frozen = getI("cl_freeze", 0) != 0;
    player_.thirdPerson = getI("cl_thirdperson", 0) != 0;
    player_.nightVision = getI("r_nightvision", 0) != 0;
    // ---- audio extras ----
    audio_.setPitchScale(clampf(getF("snd_pitch", 1.0f), 0.25f, 4.0f));
    audio_.setSfxGain(clampf(getF("snd_sfxvolume", 1.0f), 0.0f, 2.0f));
    if (console_.hasCvar("snd_ambient") && !console_.cvarValue("snd_ambient").empty()) ambOn_ = getI("snd_ambient", 1) != 0;
    // ---- renderer options ----
    if (g_renderer) {
        if (console_.hasCvar("r_drawdistance") && !console_.cvarValue("r_drawdistance").empty())
            g_renderer->setDrawDistance(getF("r_drawdistance", 0.0f));
    }
    if (g_renderer) {
        if (console_.hasCvar("r_nvg_gain") && !console_.cvarValue("r_nvg_gain").empty())
            g_renderer->setNightVisionGain(getF("r_nvg_gain", 1.0f));
    }
    // ---- fx ----
    if (console_.hasCvar("fx_maxparticles") && !console_.cvarValue("fx_maxparticles").empty())
        particles_.setMaxParticles(int(clampf(getF("fx_maxparticles", 1200.0f), 50.0f, 20000.0f)));
    if (console_.hasCvar("fx_decal_life") && !console_.cvarValue("fx_decal_life").empty())
        particles_.setDecalLife(getF("fx_decal_life", 12.0f));
    if (console_.hasCvar("fx_explosionscale") && !console_.cvarValue("fx_explosionscale").empty())
        fxExplosionScale_ = clampf(getF("fx_explosionscale", 1.0f), 0.1f, 4.0f);
    if (console_.hasCvar("fx_muzzlelight") && !console_.cvarValue("fx_muzzlelight").empty())
        fxMuzzleLight_ = clampf(getF("fx_muzzlelight", 1.0f), 0.0f, 3.0f);
    // ---- misc display ----
    showTime_ = getI("cl_showtime", 0) != 0;
    hud_.setVisible(getI("cl_hud", 1) != 0);
    hud_.setScale(clampf(getF("cl_hudscale", 1.0f), 0.5f, 2.0f));
    hud_.setCrosshair(getI("cl_crosshair", 1) != 0);
    if (console_.hasCvar("showfps") && !console_.cvarValue("showfps").empty()) showFps_ = getI("showfps", 0) != 0;
    else if (console_.hasCvar("r_showfps") && !console_.cvarValue("r_showfps").empty()) showFps_ = getI("r_showfps", 0) != 0;
    if (console_.hasCvar("god")) god_ = getI("god", 0) != 0;
    // ---- material / renderer options ----
    if (g_renderer) {
        g_renderer->setFogEnabled(getI("mat_fog", 1) != 0);
        g_renderer->setBumpMap(getI("mat_bumpmap", 1) != 0);
        g_renderer->setPicmip(getI("mat_picmip", 0));
        g_renderer->setFullbright(getI("mat_fullbright", 0) != 0);
    }
    // ---- misc wiring ----
    fxTracers_ = getI("fx_tracer", 1) != 0;
    inDev_ = getI("in_developer", 1) != 0;
    netRate_ = std::max(5, std::min(128, getI("net_rate", 30)));
    if (g_window) g_window->setVSync(getI("r_vsync", 1) != 0);
    // input_sensitivity / cl_sensitivity are aliases of the persisted sensitivity cvar.
    (void)getI;
}

void Game::shutdown() {
    if (recActive_) stopRecording();
    if (demoPlaying_) stopDemoPlayback();
    server_.stop(); client_.disconnect();
    delete g_ballistics; g_ballistics = nullptr;
    delete g_physics; g_physics = nullptr;
    g_audio = nullptr;
    delete g_modelManager; g_modelManager = nullptr;
    delete g_textureManager; g_textureManager = nullptr;
    delete g_renderer; g_renderer = nullptr;
    g_grenades = nullptr;
    g_groundWeapons = nullptr;
    if (dedicated_) LOGS_I("core", "shutdown complete"); else LOGC_I("core", "shutdown complete");
    // Drop the console sink before the Game object dies: the window/renderer retry path
    // logs (window creation) after a failed init, and a stale sink would call into a
    // destroyed Game. Log::shutdown right here would also be premature: after a failed
    // OpenGL attempt the fallback attempt calls Log::init again (appends to the same file).
    Log::setSink(nullptr);
    if (g_game == this) g_game = nullptr;
}

void Game::saveSettings() {
    if (configPath_.empty() || !persistConfig_) return;
    Config cfg; cfg.load(configPath_);
    cfg.setFloat("input", "sensitivity", settings_.sensitivity);
    cfg.set("video", "mode", settings_.fullscreen ? "fullscreen" : "windowed");
    if (!cfg.save(configPath_)) LOGW_C("config", "could not save " + configPath_);
    else LOGI_C("config", "settings saved to " + configPath_);
}

// ---------------------------------------------------------------------------------------
// Settings helpers (menus.cpp Settings screen): one cvar = one setting.  The value is
// clamped to the cvar's own range by Console::setCvar(), so the UI cannot push a knob out
// of its declared bounds.
// ---------------------------------------------------------------------------------------
// Integer-valued settings: a slider on these steps in whole units (quality 0..3, picmip
// 0..3, voice count, particle budget, decal lifetime) instead of fractions of a unit.
static bool scopeIsIntegerCvar(const std::string& cvar) {
    static const char* kInt[] = {"r_quality", "mat_picmip", "snd_channels", "fx_maxparticles", "fx_decal_life",
                                 "r_fullscreen", "r_vsync", "r_showfps", "cl_showtime", "cl_showpos",
                                 "mat_fog", "mat_bumpmap", "r_shadows", "r_models", "r_nightvision",
                                 "r_wireframe", "snd_mute", "snd_ambient", "snd_3d", "snd_hrtf",
                                 "snd_doppler", "snd_occlusion", "snd_speed_of_sound", "snd_dsp",
                                 "cl_autoreload", "cl_sprinttoggle", "phys_autojump", "cl_thirdperson",
                                 "cl_hud", "cl_crosshair", "cl_consolecolor", "cl_consolefilter",
                                 "in_developer", "fx_tracer", "developer"};
    for (const char* n : kInt) if (cvar == n) return true;
    return false;
}

bool Game::setSetting(const std::string& cvar, const std::string& value) {
    if (!console_.hasCvar(cvar)) return false;
    bool ok = console_.setCvar(cvar, value, true);
    if (ok) persistCvar(cvar);
    return ok;
}

void Game::persistCvar(const std::string& cvar) {
    if (configPath_.empty() || !persistConfig_) return;
    Config cfg; cfg.load(configPath_);
    std::string val = console_.cvarValue(cvar);
    if (val == console_.cvarDefault(cvar)) cfg.erase("cvars", cvar);   // keep the file minimal
    else cfg.set("cvars", cvar, val);
    if (!cfg.save(configPath_)) LOGW_C("config", "could not save " + configPath_);
}

bool Game::toggleSetting(const std::string& cvar) {
    if (!console_.hasCvar(cvar)) return false;
    std::string cur = lower(trim(console_.cvarValue(cvar)));
    bool on = cur == "1" || cur == "true" || cur == "yes" || cur == "on";
    return setSetting(cvar, on ? "0" : "1");
}

bool Game::nudgeSetting(const std::string& cvar, float dir) {
    float mn = 0.0f, mx = 0.0f;
    if (!console_.hasCvar(cvar) || !console_.cvarRange(cvar, mn, mx)) return false;
    float cur = 0.0f;
    try { cur = std::stof(console_.cvarValue(cvar)); } catch (...) { return false; }
    const float span = mx - mn;
    const bool integerKnob = scopeIsIntegerCvar(cvar);
    float step = span * 0.05f;                       // 5 % of the range per press
    if (integerKnob) step = std::max(1.0f, std::round(span / 20.0f));
    else if (span >= 100.0f) step = std::max(1.0f, std::round(span / 20.0f / 10.0f) * 10.0f);
    float v = clampf(cur + dir * step, mn, mx);
    char buf[32];
    if (integerKnob) std::snprintf(buf, sizeof(buf), "%d", int(std::round(v)));
    else std::snprintf(buf, sizeof(buf), "%.3g", v);
    return setSetting(cvar, buf);
}

bool Game::setSettingFraction(const std::string& cvar, float frac) {
    float mn = 0.0f, mx = 0.0f;
    if (!console_.hasCvar(cvar) || !console_.cvarRange(cvar, mn, mx)) return false;
    frac = clampf(frac, 0.0f, 1.0f);
    float v = mn + (mx - mn) * frac;
    // Integer knobs (quality 0..3, channels 1..256) snap; continuous ones keep decimals.
    const bool integerKnob = std::fabs(mn - std::round(mn)) < 1e-4f && std::fabs(mx - std::round(mx)) < 1e-4f &&
                             scopeIsIntegerCvar(cvar);
    char buf[32];
    if (integerKnob) std::snprintf(buf, sizeof(buf), "%d", int(std::round(v)));
    else std::snprintf(buf, sizeof(buf), "%.3g", v);
    return setSetting(cvar, buf);
}

bool Game::resetSetting(const std::string& cvar) {
    if (!console_.hasCvar(cvar)) return false;
    return setSetting(cvar, console_.cvarDefault(cvar));
}

void Game::persistDsp() {
    if (configPath_.empty() || !persistConfig_) return;
    Config cfg; cfg.load(configPath_);
    cfg.set("audio", "dsp_master", audio_.masterChainName());
    cfg.set("audio", "dsp_global", audio_.globalChainName());
    for (auto& k : cfg.keys("audio"))
        if (k.rfind("dsp_sound.", 0) == 0) cfg.set("audio", k, "");
    for (auto& r : audio_.soundChainRules()) {
        auto eq = r.find(" = ");
        if (eq == std::string::npos) continue;
        cfg.set("audio", "dsp_sound." + lower(trim(r.substr(0, eq))), r.substr(eq + 3));
    }
    if (!cfg.save(configPath_)) LOGW_C("config", "could not save " + configPath_);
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
        LOGC_I("game", "game paused");
    } else {
        menus_.show(MenuScreen::None);
        if (g_window && inGame_) g_window->setMouseCaptured(true);
        LOGC_I("game", "game resumed");
    }
}

void Game::onWindowResize(int w, int h) {
    LOGC_I("video", "window resized to " + std::to_string(w) + "x" + std::to_string(h));
    if (g_renderer) g_renderer->resize(w, h);
}

bool Game::startMap(const std::string& name) {
    if (!world_.load(dataDir_, name)) {
        LOGE_C("world", "failed to load map: " + name);
        // A map that cannot be read must not leave the game in a half-started state: drop
        // whatever the previous level owned and sit in the mode menu.
        endMapSession();
        showMenu(returnScreen_);
        return false;
    }
    beginPlay(name);
    return true;
}

// Common tail of a level start: reset the player, kit, ambience and per-map subsystems.
void Game::beginPlay(const std::string& name) {
    const bool survivalRunNow = survivalPending_;
    survivalPending_ = false;
    hasPlayed_ = true;
    inGame_ = true;
    paused_ = false;
    loading_ = false;
    loadProgress_ = 1.0f;
    menus_.show(MenuScreen::None);
    audio_.stopMusic();
    player_ = Player{};
    player_.noclip = noclip_;                              // keep the console 'noclip' state across map loads
    player_.pos = world_.spawnPos(0) - Vec3(0, 1.7f, 0);   // spawn points are eye positions
    player_.eyeBlend = player_.eyeHeight();
    player_.yaw = world_.spawnYaw(0);
    player_.name = "Operator";
    player_.sensScale = settings_.sensitivity;
    player_.stamina = player_.staminaMax;
    player_.exhausted = false;
    // Footstep noise hook: the surface under the player decides which step sample is played;
    // this callback also exposes it for the console (scripted audio needs no extra state).
    player_.onFootstep = [this](const std::string& surf, float gain) {
        (void)gain;
        LOGD_C("audio", "footstep on " + surf);
    };
    // Key 1/2 drops the gun in hand on the floor (physics body) and switches, so nothing
    // in the player's hands ever disappears.
    // Keys 1/2 swap the weapon in hand; the gun in the other slot stays in the inventory
    // (it used to be dropped on the floor as a physics body, which was never wanted).
    player_.onSwitchRequest = [this]() { player_.switchWeapon(); };
    player_.onMuzzleFlash = [this](const Vec3& p) { if (fxMuzzleLight_ > 0.01f) lights_.muzzleFlash(p, fxMuzzleLight_); };
    // ---- map scripts (Lua embedded in the level file) -----------------------------------
    // The scripts run FIRST: a display level (snd_test) freezes the listener and hides the
    // HUD/kit through the API, an ordinary level leaves everything alone and may just add
    // ambience hooks.  Engine defaults follow, overridden by what the script asked for.
    hudVisible_ = console_.cvarValue("cl_hud").empty() || console_.cvarValue("cl_hud") != "0";
    ambSound_ = std::string("snd/amb_wind.ews");
    if (name == "city_block") ambSound_ = "snd/amb_city.ews";
    else if (name == "forest_mountain") ambSound_ = "snd/amb_forest.ews";
    else if (name == "winter_base") ambSound_ = "snd/amb_wind.ews";
    else if (name == "arab_town") ambSound_ = "snd/amb_desert.ews";
    deferLeave_ = false;
    runMapScripts();
    if (mapScripted_) script_.callHook("on_level_start", {name});
    hud_.setVisible(hudVisible_);
    // Starting kit: two distinct weapons in any slots (no primary/secondary distinction).
    // A level whose script freezes the listener is a display/test level: no kit is issued.
    if (!levelFreePlayer_) {
        auto w1 = weaponLib_.create("AK-M82");
        auto w2 = weaponLib_.create("Kestrel .45");
        player_.giveWeapon(w1, 0);
        player_.giveWeapon(w2, 1);
        player_.activeSlot = 0;
        player_.reserve["5.56x45"] = 180;
        if (weaponLib_.get("AK-M82")) player_.reserve[weaponLib_.get("AK-M82")->ammoName] = 180;
        if (weaponLib_.get("Kestrel .45")) player_.reserve[weaponLib_.get("Kestrel .45")->ammoName] = 72;
    }
    // Survival: only the difficulty's pistol, full magazine and a reserve, no starting kit.
    survivalLastWave_ = 0;
    if (survivalRunNow && !levelFreePlayer_) {
        const SurvivalDifficulty d = survivalDifficultyFor(name);
        const std::string pistol = survivalPistolFor(d);
        player_.giveWeapon(weaponLib_.create(pistol), 0);
        player_.activeSlot = 0;
        player_.hasWeapon[1] = false;
        if (const WeaponDef* pd = weaponLib_.get(pistol)) player_.reserve[pd->ammoName] = 200;
        std::vector<Vec3> entries;
        for (const auto& sp : world_.enemySpawns()) entries.push_back(sp.pos);
        // Walkable grid for the opponents: every solid box of the level that stands in the
        // walking band blocks the ground (the invisible boundary walls are included).
        std::vector<NavBox> navBoxes;
        for (const auto& b : world_.level().boxes) {
            if (!b.solid) continue;
            navBoxes.push_back({b.pos.x - b.size.x * 0.5f, b.pos.y - b.size.y * 0.5f, b.pos.z - b.size.z * 0.5f,
                                b.pos.x + b.size.x * 0.5f, b.pos.y + b.size.y * 0.5f, b.pos.z + b.size.z * 0.5f});
        }
        NavGrid nav;
        const Vec3 bmin = world_.level().hasBounds ? world_.level().boundsMin : Vec3(-70.0f, 0.0f, -70.0f);
        const Vec3 bmax = world_.level().hasBounds ? world_.level().boundsMax : Vec3(70.0f, 0.0f, 70.0f);
        nav.build(navBoxes, bmin, bmax);
        survival_.setNavigation(nav);
        survival_.begin(name, d, entries, survivalShopFor(name), now_);
        survivalLastWave_ = survival_.wave();
        menus_.noteSurvivalWave(name, survivalLastWave_);
        LOGI_C("survival", "run started on '" + name + "' with " + pistol);
    } else {
        survival_.end();
    }
    particles_.clear();
    grenades_.clear();
    if (g_ballistics) g_ballistics->clear();
    spawnGroundWeapons();
    server_.setMapName(name);
    nightVisionReady_ = world_.level().nvAvailable;
    spawnMapLights();
    // Pre-decode the ambience bed here (during the loading screen) instead of lazily on the
    // first gameplay tick: the .ews is deflate-compressed PCM, and decoding it inside
    // updateAmbience() froze the first second of play for ~15 ms. The same applies to the
    // common weapon foley so the first shot does not hitch either.
    if (!ambSound_.empty()) audio_.has(ambSound_);
    for (const char* sfx : {"snd/rifle_556.ews", "snd/pistol_45.ews", "snd/suppressed.ews",
                            "snd/shell_insert.ews", "snd/mag_out.ews", "snd/mag_in.ews",
                            "snd/weapon_switch.ews", "snd/dry_fire.ews", "snd/bolt_rack.ews",
                            "snd/step_concrete1.ews", "snd/step_concrete2.ews", "snd/step_concrete3.ews",
                            "snd/step_concrete4.ews", "snd/impact_concrete.ews", "snd/hitmarker.ews"}) {
        audio_.has(sfx);
    }
    ambTimer_ = 0.2f;
    if (hudVisible_) hud_.setMessage("MAP: " + world_.level().name, now_);
    script_.callHook("on_map_load", {name});
    LOGI_C("game", "spawned on " + name + " at " + std::to_string(player_.pos.x) + "," + std::to_string(player_.pos.y) + "," +
           std::to_string(player_.pos.z));
}

// =====================================================================================
// Map scripts: embedded Lua from the level file (`.elvl` v6)
// =====================================================================================
// A map's logic lives inside the map: every layer (base + overlays) may carry Lua chunks
// that are executed here, in load order (base first).  The scripts talk to the engine
// through the `level` API installed in Game::init (play_at / update_voice / set_caption /
// freeze_player / leave_level / ...).  The engine itself knows nothing about any specific
// map: `snd_test` drives its whole timeline from Lua inside data/maps/snd_test.elvl.
void Game::installScriptApi() {
    Script::LevelApi a;
    a.playAt = [](const std::string& snd, float gain, float pitch, float x, float y, float z, bool loop) {
        if (g_audio) g_audio->playAt(snd, gain, pitch, Vec3(x, y, z), loop);
    };
    a.playAtVel = [](const std::string& snd, float gain, float pitch, float x, float y, float z,
                     float vx, float vy, float vz, bool loop) -> int {
        return g_audio ? g_audio->playAtVel(snd, gain, pitch, Vec3(x, y, z), Vec3(vx, vy, vz), loop) : 0;
    };
    a.updateVoice = [](int id, float x, float y, float z, float vx, float vy, float vz) {
        if (g_audio) g_audio->updateVoice(id, Vec3(x, y, z), Vec3(vx, vy, vz));
    };
    a.stopVoice = [](int id) { if (g_audio) g_audio->stopVoice(id); };
    a.soundDuration = [](const std::string& snd) -> float {
        return g_audio ? g_audio->soundDuration(snd) : 0.0f;
    };
    a.play2D = [](const std::string& snd, float gain, float pitch, bool loop) {
        if (g_audio) g_audio->play(snd, gain, pitch, loop);
    };
    a.dspSet = [](const std::string& target, const std::string& presetOrSpec, std::string* err) -> bool {
        if (!g_audio) return false;
        if (lower(trim(target)) == "reset") { g_audio->resetDsp(); return true; }
        return g_audio->setChain(target, presetOrSpec, err);
    };
    a.dspClear = [](const std::string& target) -> bool {
        if (!g_audio) return false;
        if (lower(trim(target)) == "all") { g_audio->resetDsp(); return true; }
        if (lower(trim(target)) == "level") { g_audio->clearLevelDsp(); return true; }
        return g_audio->clearChain(target);
    };
    a.dspDescribe = [](const std::string& target) -> std::string {
        return g_audio ? g_audio->describeChain(target) : std::string();
    };
    a.dspPresetList = []() -> std::string {
        auto names = dsp::presetNames();
        std::string s;
        for (size_t i = 0; i < names.size(); ++i) { if (i) s += " "; s += names[i]; }
        return s;
    };
    a.dspTypeList = []() -> std::string { return dspTypeList(); };
    a.dspPresetHelp = [](const std::string& preset) -> std::string {
        std::string spec = dsp::presetSpec(lower(preset));
        if (spec.empty()) return std::string();
        const char* h = dsp::presetHelp(lower(preset));
        return std::string(h ? h : "") + " | " + spec;
    };
    a.dspReset = []() { if (g_audio) g_audio->resetDsp(); };
    a.getListener = [](float* p3, float* yaw, float* pitch) {
        if (!g_game) return;
        Camera c = g_game->player_.camera();
        p3[0] = c.pos.x; p3[1] = c.pos.y; p3[2] = c.pos.z;
        *yaw = g_game->player_.yaw; *pitch = g_game->player_.pitch;
    };
    a.getPlayerPos = [](float* out3) {
        if (!g_game) { out3[0] = out3[1] = out3[2] = 0.0f; return; }
        out3[0] = g_game->player_.pos.x; out3[1] = g_game->player_.pos.y; out3[2] = g_game->player_.pos.z;
    };
    a.setPlayerPos = [](float x, float y, float z) {
        if (!g_game) return;
        // `y` is the FEET height; the player object stores the feet, the camera adds the eye.
        g_game->player_.pos = Vec3(x, y, z);
        g_game->player_.vel = Vec3(0);
    };
    a.freezePlayer = [](bool on) {
        if (!g_game) return;
        g_game->player_.frozen = on;
        g_game->levelFreePlayer_ = on;
    };
    a.setCaption = [](const std::string& text) { if (g_game) g_game->caption_ = text; };
    a.setCaptionSub = [](const std::string& text) { if (g_game) g_game->captionSub_ = text; };
    a.setHudVisible = [](bool on) { if (g_game) { g_game->hudVisible_ = on; g_game->hud_.setVisible(on); } };
    a.setViewModelVisible = [](bool on) { if (g_game) g_game->viewModelVisible_ = on; };
    a.setNightVision = [](bool on) {
        if (g_game) g_game->player_.nightVision = on;
        if (g_renderer) g_renderer->setNightVision(on);
    };
    a.setDamageFlash = [](float v) { if (g_renderer) g_renderer->setDamageFlash(v); };
    a.setAmbience = [](const std::string& snd) { if (g_game) g_game->ambSound_ = snd; };
    a.leaveLevel = []() {
        if (g_game) g_game->deferLeave_ = true;   // leave after the current tick/frame completes
    };
    a.log = [](const std::string& msg) { LOGI_C("level", msg); };
    script_.setLevelApi(a);
}

void Game::runMapScripts() {
    // Drop any hooks a previous level registered, then execute this map's chunks.
    script_.dropHooksFrom(hookMark_);
    hookMark_ = script_.hookMark();
    caption_.clear();
    captionSub_.clear();
    mapScripted_ = false;
    levelFreePlayer_ = false;
    viewModelVisible_ = true;
    const auto& scripts = world_.level().scripts;
    if (scripts.empty()) return;
    for (const auto& sc : scripts) {
        std::string chunk = "--[[" + sc.name + "]]\n" + sc.source;
        if (!script_.runString(chunk)) {
            LOGE_C("level", "script '" + sc.name + "' failed to load");
        }
    }
    mapScripted_ = true;
    // The scripts themselves declare their intent through the API (hide_hud, freeze...).
    // A map that only registers ambient hooks (birds, traffic) is NOT a display level, so
    // the engine keeps the normal gameplay frame; a map that calls freeze_player(true)
    // or set_hud_visible(false) takes over the frame.
    LOGI_C("level", "ran " + std::to_string(scripts.size()) + " map script(s): " + [&] {
        std::string names;
        for (size_t i = 0; i < scripts.size(); ++i) { if (i) names += ", "; names += scripts[i].name; }
        return names;
    }());
}

std::vector<float> Game::mapScriptNumbers(const std::string& expr) {
    std::vector<float> out;
    // A bare call such as `snd_state()` is a valid Lua *statement* and would return nothing:
    // force expression form so the returned values come back to us.
    std::string code = expr.rfind("return", 0) == 0 ? expr : ("return " + expr);
    std::string res = script_.evalToResult(code);
    size_t i = 0;
    while (i < res.size()) {
        // skip separators
        while (i < res.size() && (res[i] == '\t' || res[i] == ' ')) ++i;
        size_t j = i;
        while (j < res.size() && res[j] != '\t') ++j;
        if (j > i) {
            std::string tok = res.substr(i, j - i);
            try { out.push_back(std::stof(tok)); } catch (...) {}
        }
        i = (j < res.size()) ? j + 1 : j;
    }
    return out;
}

void Game::renderScriptOverlay(Text& txt, Renderer& r) {
    // Caption layer for scripted levels (snd_test): the big caption in the middle of the
    // screen and a small line under it, drawn instead of the HUD and the weapon model.
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    txt.useFont(0);
    float cx = W * 0.5f;
    if (caption_.empty()) return;
    txt.drawCentered(r, cx, H * 0.40f, caption_, 62.0f * s, Color(0.98f, 0.96f, 0.88f));
    if (!captionSub_.empty())
        txt.drawCentered(r, cx, H * 0.40f + 80.0f * s, captionSub_, 18.0f * s, Color(0.72f, 0.80f, 0.90f, 0.85f));
}

// Tear down everything the active level owns so leaving it really unloads the map:
// physics statics + dynamic bodies, ground weapons, grenades, particles, ballistics and the
// gameplay sound bed.  Texture/model caches stay (they are data, not level state).
void Game::endMapSession() {
    survival_.end();
    if (recActive_) stopRecording();
    if (demoPlaying_) stopDemoPlayback();
    if (g_physics) g_physics->clear();
    lights_.clear();
    flashlightOn_ = false;
    flashlightShadow_ = false;
    groundWeapons_.clear();
    grenades_.clear();
    particles_.clear();
    if (g_ballistics) g_ballistics->clear();
    world_.unload();
    ambTimer_ = 999.0f;
    audio_.stopAll();            // ambience + every looping gameplay voice
    // on_level_end runs BEFORE the per-level DSP chains are dropped, so a level script can
    // still stop voices / clear its own chains (dsp_clear("level"); dsp_clear("all") would
    // wipe the session's master/global chains too, so we drop ours AFTER the hook).
    if (mapScripted_) {
        script_.callHook("on_level_end");
        script_.dropHooksFrom(hookMark_);
        hookMark_ = script_.hookMark();
    }
    audio_.clearLevelDsp();      // sound:* rules + voice chains a level set never leak out
    mapScripted_ = false;
    levelFreePlayer_ = false;
    viewModelVisible_ = true;
    caption_.clear();
    captionSub_.clear();
    deferLeave_ = false;
    player_.frozen = false;
    inGame_ = false;
    loading_ = false;
    pendingMap_.clear();
}

// Leave a level for the menu it was started from: the world is unloaded (no map in memory,
// no ambience bed, no gameplay voices) and the mode submenu's music comes back.
void Game::leaveToMenu() {
    std::string old = world_.currentMap();
    bool wasInGame = inGame_;
    endMapSession();
    paused_ = false;
    showMenu(returnScreen_);
    if (wasInGame) LOGI_C("game", "left map '" + old + "' -> menu (world unloaded)");
}

// Start a map through the loading screen: the world is loaded immediately so the level
// itself is what renders behind the overlay, then the screen is held for `seconds` while
// the progress bar fills before play begins.
void Game::requestMap(const std::string& name, float seconds) {
    // Drop the previous level first (its statics and dynamic bodies would otherwise stay in
    // the physics world under the new map).
    endMapSession();
    if (!world_.load(dataDir_, name)) {
        LOGE_C("world", "failed to load map: " + name);
        endMapSession();
        showMenu(returnScreen_);
        return;
    }
    pendingMap_ = name;
    loading_ = true;
    // The loading screen shows the map from its spawn point: park the camera there so the
    // live render behind the overlay is a real view of the level about to start.
    player_.pos = world_.spawnPos(0) - Vec3(0, 1.7f, 0);
    player_.yaw = world_.spawnYaw(0);
    player_.pitch = 0.0f;
    player_.eyeBlend = player_.eyeHeight();
    loadTotal_ = seconds > 0.001f ? seconds : 0.001f;
    loadRemain_ = seconds;
    loadProgress_ = 1.0f - clampf(loadRemain_ / loadTotal_, 0.0f, 1.0f);
    menus_.showLoading(name, *g_textureManager);
    menus_.setLoadingProgress(loadProgress_);
    if (g_window) g_window->setMouseCaptured(false);
    audio_.stopMusic();
    if (seconds <= 0.001f) finishMapLoad();
}

// Special Operations -> Survival: the arab_town map (the survival playground) through the
// normal loading screen. The map is the only survival map for now; it carries the enemy
// entry points along its edges (level v7 spawn sets).
void Game::startSurvival(const std::string& map) {
    gameMode_ = GameMode::Survival;
    const std::string target = map.empty() ? std::string("arab_town") : map;
    survivalPending_ = false;
    requestMap(target, 0.6f);
    // Only a load that is really in progress starts a survival run (a failed load must not
    // turn the next campaign map into one).
    survivalPending_ = loading_ && pendingMap_ == target;
}

void Game::finishMapLoad() {
    std::string name = pendingMap_;
    loading_ = false;
    pendingMap_.clear();
    beginPlay(name);
}

void Game::spawnGroundWeapons() {
    // Remove the bodies of any weapons from the previous map before clearing the list.
    if (g_physics) {
        for (auto& gw : groundWeapons_)
            if (gw.hasBody) g_physics->removeBodyById(gw.bodyId, 1);
    }
    groundWeapons_.clear();
    const auto& wdefs = world_.groundWeapons();
    for (size_t i = 0; i < wdefs.size(); ++i) {
        GroundWeapon gw;
        gw.weapon = weaponLib_.create(wdefs[i].defName, wdefs[i].attachments);
        gw.weapon.pos = wdefs[i].pos;
        gw.weapon.onGround = true;
        gw.bob = float(i) * 0.7f;
        // Map-placed weapons are physical bodies too.  A gun authored sitting on a rack or a
        // table must stay put (a static body: it is level dressing, and a dynamic one
        // balanced on a shelf edge would rock forever).  A gun authored in mid-air with
        // nothing underneath used to stay frozen there ("guns floating in the air"), so it
        // falls: support is tested at spawn and an unsupported weapon becomes dynamic.
        gw.weapon.vel = Vec3(0);
        groundWeapons_.push_back(gw);
        bool supported = false;
        if (g_physics) {
            Vec3 hit, nrm;
            const float probe = 0.60f;     // reach below the receiver: the magazine hangs low
            supported = g_physics->raycastStatic(gw.weapon.pos, Vec3(0, -1, 0), probe, hit, nrm);
            if (supported) {
                // Rest the LOWEST point of the model on the surface.  The .emd weapons are
                // modelled with the origin at the receiver: the magazine/grip hang below
                // (boundsMin.y is -0.13..-0.24), so snapping the ORIGIN to the surface sank
                // the magazine into the shelf and left the rest of the gun looking like it
                // hovered a hand's width above it.
                float low = 0.0f;
                const WeaponDef* d = weaponLib_.get(gw.weapon.defName);
                if (g_modelManager && d)
                    if (const Model* mdl = g_modelManager->load(d->model)) low = mdl->boundsMin.y;
                float want = hit.y - low + 0.004f;      // 4 mm clearance so it is not embedded
                float gap = want - gw.weapon.pos.y;
                if (gap > -0.35f && gap < probe) gw.weapon.pos.y = want;
            }
        }
        spawnGroundWeaponBody(groundWeapons_.back(), !supported);
    }
}

// ---------------------------------------------------------------------------------------
// Dropped weapons as physical objects
// ---------------------------------------------------------------------------------------
// Switching weapons or swapping a pickup used to just overwrite the slot, so the previous
// gun vanished. Now the displaced weapon becomes a GroundWeapon backed by a RigidBody: it
// leaves the hand with the player's velocity, tumbles, lands and can be picked up again.
static void weaponBodySize(const WeaponDef* d, Vec3& halfExtents, float& mass) {
    // Long guns are a long thin box, pistols a short one; mass scaled by class so a sniper
    // rifle thuds down heavier than a sidearm.
    switch (d ? d->cls : WeaponClass::AssaultRifle) {
        case WeaponClass::Pistol:         halfExtents = Vec3(0.035f, 0.075f, 0.13f); mass = 1.1f; break;
        case WeaponClass::MachinePistol:  halfExtents = Vec3(0.040f, 0.080f, 0.16f); mass = 1.4f; break;
        case WeaponClass::PDW:            halfExtents = Vec3(0.035f, 0.070f, 0.30f); mass = 2.4f; break;
        case WeaponClass::Shotgun:        halfExtents = Vec3(0.035f, 0.060f, 0.42f); mass = 3.4f; break;
        case WeaponClass::Sniper:         halfExtents = Vec3(0.038f, 0.065f, 0.52f); mass = 5.0f; break;
        case WeaponClass::LMG:            halfExtents = Vec3(0.050f, 0.090f, 0.46f); mass = 7.0f; break;
        case WeaponClass::Launcher:       halfExtents = Vec3(0.070f, 0.070f, 0.50f); mass = 6.0f; break;
        default:                          halfExtents = Vec3(0.035f, 0.070f, 0.36f); mass = 3.2f; break;
    }
}

void Game::spawnGroundWeaponBody(GroundWeapon& gw, bool dynamic) {
    if (!g_physics) return;
    const WeaponDef* d = weaponLib_.get(gw.weapon.defName);
    Vec3 he; float mass = 3.0f;
    weaponBodySize(d, he, mass);
    RigidBody rb;
    rb.shape = BodyShape::Box;
    rb.halfExtents = he;
    // The gun's collision shape is its actual mesh: the model is drawn from pos/orient and
    // the mesh lives in the same space, so the stock, the magazine and the barrel collide
    // exactly where they are visible.  The box above stays as the broadphase fallback for
    // models without a mesh.
    rb.model = d ? d->model : std::string();
    // The .emd weapon meshes are NOT centred on their origin: the receiver sits at (0,0,0),
    // the barrel reaches +Z and the magazine/grip hang below -Y (e.g. AK-M82 bounds
    // y -0.174..+0.065, z -0.493..+0.566).  A collider centred on the origin therefore
    // sticks 0.12 m *below* the visible gun and covers only half of its barrel: the gun
    // looked like it was hovering or sunk into the floor, and it tipped over a point that
    // did not exist on the mesh.  Fit the box to the model bounds and keep the offset as the
    // body's local centre, so rendering (pos/orient = mesh origin) and collision agree.
    if (g_modelManager && d) {
        if (const Model* mdl = g_modelManager->load(d->model)) {
            Vec3 c = (mdl->boundsMin + mdl->boundsMax) * 0.5f;
            Vec3 half = (mdl->boundsMax - mdl->boundsMin) * 0.5f;
            const float minHalf = 0.012f;      // never collapse a degenerate axis to zero
            if (half.x > minHalf && half.y > minHalf && half.z > minHalf) {
                rb.halfExtents = half;
                rb.localCenter = c;
            }
        }
    }
    if (auto mesh = sharedTriMesh(rb.model)) {
        // Mesh collision: real triangles, real volume, real inertia tensor.
        PhysicsWorld::setBodyMesh(rb, mesh);
    }
    rb.setMass(mass);
    if (!dynamic) { rb.kind = BodyKind::Static; rb.dynamic = false; }
    rb.pos = gw.weapon.pos;
    rb.orient = gw.weapon.orient;
    rb.linVel = gw.weapon.vel;
    rb.restitution = 0.14f;
    rb.friction = 0.78f;
    rb.linearDamping = 0.10f;
    rb.angularDamping = 0.35f;
    rb.model = d ? d->model : std::string();
    rb.color = Color(0.22f, 0.24f, 0.27f).rgb();
    rb.ownerKind = 1;                 // ground weapon
    rb.ownerId = gw.weapon.uid ? gw.weapon.uid : uint32_t(groundWeapons_.size() + 1);
    // uid collisions are possible across maps; find a free one
    while (g_physics->bodyById(rb.ownerId, 1)) rb.ownerId++;
    gw.bodyId = rb.ownerId;
    g_physics->addBody(rb);
    gw.hasBody = true;
}

size_t Game::dropWeapon(const WeaponInstance& w, const Vec3& pos, const Vec3& vel) {
    GroundWeapon gw;
    gw.weapon = w;
    gw.weapon.pos = pos;
    gw.weapon.vel = vel;
    gw.weapon.onGround = false;
    gw.active = true;
    gw.bob = 0;
    groundWeapons_.push_back(gw);
    // A dropped weapon is a DYNAMIC body (it falls, tumbles and settles); the default
    // argument was static, which made every dropped gun a fixed obstacle at the drop
    // point.  Callers that want a static prop pass false explicitly.
    spawnGroundWeaponBody(groundWeapons_.back(), true);
    LOGC_I("game", "dropped " + gw.weapon.defName + " as body #" + std::to_string(gw.bodyId));
    return groundWeapons_.size() - 1;
}

void Game::dropAndSwitchWeapon() {
    WeaponInstance* a = player_.active();
    if (!a) return;
    WeaponInstance old = *a;
    Camera c = player_.camera();
    Vec3 right = c.right();
    Vec3 p = player_.pos + Vec3(0, 0.95f, 0) + c.forward() * 0.45f + right * 0.28f;
    Vec3 v = player_.vel * 0.85f + Vec3(0, 0.6f, 0) + right * 0.35f;
    // Empty the hand, then let Player::switchWeapon move to the other slot (if any).
    player_.hasWeapon[player_.activeSlot] = false;
    player_.switchWeapon();
    dropWeapon(old, p, v);
    hud_.setMessage("ВЫБРОШЕНО: " + old.defName, now_);
    audio_.play("snd/weapon_drop.ews", 0.55f);
}

void Game::giveWeaponDropping(const WeaponInstance& w, int slot) {
    // Work out which slot the new gun lands in (Player::giveWeapon picks it the same way).
    int s = slot;
    if (s < 0 || s > 1) s = !player_.hasWeapon[0] ? 0 : (!player_.hasWeapon[1] ? 1 : player_.activeSlot);
    bool displaced = player_.hasWeapon[s] && !player_.slots[s].identicalTo(w);
    WeaponInstance old = player_.slots[s];
    player_.giveWeapon(w, s);
    if (displaced) {
        // Drop forward and slightly down from the hands: the old gun falls in front of the
        // player instead of teleporting to their feet.
        Camera c = player_.camera();
        Vec3 right = c.right();
        Vec3 p = player_.pos + Vec3(0, 0.95f, 0) + c.forward() * 0.45f + right * 0.28f;
        Vec3 v = player_.vel * 0.85f + Vec3(0, 0.6f, 0) + right * 0.35f;
        dropWeapon(old, p, v);
        hud_.setMessage("ВЫБРОШЕНО: " + old.defName, now_);
        audio_.play("snd/weapon_drop.ews", 0.55f);
    }
}

bool Game::wasInGameQuiet() const { return inGame_ || world_.loaded(); }

void Game::showMenu(MenuScreen s) {
    bool wasPaused = paused_;
    paused_ = (s == MenuScreen::Pause);
    if (s == MenuScreen::Pause) pauseShownAt_ = now_;
    if (s == MenuScreen::None) inGame_ = true;
    else if (s != MenuScreen::Pause) inGame_ = false;
    // Remember which mode menu owns the current session so leaving a level returns there
    // (SpecOps / Campaign / Multiplayer) rather than to the splash screen.
    if (s == MenuScreen::SpecOps || s == MenuScreen::Campaign || s == MenuScreen::Multiplayer)
        returnScreen_ = s;
    // Any menu screen means the level is no longer being played: the gameplay ambience bed
    // must stop with the game, otherwise it keeps humming under the menu.
    if (s != MenuScreen::None && s != MenuScreen::Pause) {
        ambTimer_ = 999.0f;
        if (wasInGameQuiet()) audio_.stopAll();
    }
    menus_.show(s);
    menus_.refresh(*this);
    if (g_window) g_window->setMouseCaptured(s == MenuScreen::None && inGame_);
    // Music beds per screen: the main splash theme, a distinct bed for each mode submenu,
    // and silence in-game/paused (the gameplay ambience takes over there).
    if (s == MenuScreen::Splash) audio_.playMusic("mus_menu_main");
    else if (s == MenuScreen::SpecOps) audio_.playMusic("mus_menu_so");
    else if (s == MenuScreen::Multiplayer) audio_.playMusic("mus_menu_mp");
    else if (s == MenuScreen::Campaign) audio_.playMusic("mus_menu_sp");
    else audio_.stopMusic();
    if (wasPaused && s != MenuScreen::Pause) LOGC_I("game", "game resumed");
    if (s == MenuScreen::Pause && !wasPaused) LOGC_I("game", "game paused");
}

bool Game::traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const {
    return world_.traceSegment(a, b, point, normal, material, body);
}

void Game::onExplosion(const Vec3& pos, float radius, float damage, bool flash, int ownerId) {
    (void)ownerId;
    float r = std::max(0.5f, radius);
    if (flash) {
        particles_.spawnExplosion(pos, 1.0f);
        lights_.addDynamic(pos, Vec3(0.92f, 0.96f, 1.0f), 26.0f, 3.2f, 0.28f);
        particles_.screenEffect("tex/flash.etx", 0.5f, 0.5f, 2.8f, 1.2f, Color(1, 1, 1, 0.85f));
        audio_.playAt("snd/explosion_flash.ews", 1.0f, randf(0.95f, 1.05f), pos);
        float d = glm::length(pos - player_.camera().pos);
        if (d < 16.0f) {
            float k = clampf(1.0f - d / 16.0f, 0.0f, 1.0f);
            particles_.screenEffect("tex/flash.etx", 0.5f, 0.5f, 2.8f, clampf(3.0f * k + 0.4f, 0.4f, 3.0f), Color(1, 1, 1, 1));
            if (!god_) player_.takeDamage(k * 25.0f, now_, &particles_);
        }
        LOGC_I("game", "flashbang detonated at " + std::to_string(pos.x) + "," + std::to_string(pos.z));
        return;
    }
    particles_.spawnExplosion(pos, clampf(r * 0.75f * fxExplosionScale_, 1.2f, 12.0f));
    lights_.explosion(pos, r, clampf(r * 0.16f, 0.8f, 1.6f) * fxExplosionScale_);
    // Scorch mark: trace from the blast centre down first (the common case), then in the
    // remaining axis directions so a rocket that went off against a wall or a barrel leaves
    // its soot on THAT surface.  It is placed only where a trace really hits something - and
    // ParticleSystem::spawnExplosion() no longer drops a scorch at the blast centre, which
    // hung in the air whenever the detonation happened above the ground.
    {
        static const Vec3 dirs[7] = {
            Vec3(0, -1, 0), Vec3(0, 1, 0), Vec3(1, 0, 0), Vec3(-1, 0, 0),
            Vec3(0, 0, 1), Vec3(0, 0, -1), Vec3(0, -1, 0) };
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        const float reach = r + 2.0f;
        for (int di = 0; di < 6; ++di) {
            if (world_.traceSegment(pos, pos + dirs[di] * reach, hit, nrm, mat, &body) && mat >= 0) {
                particles_.addScorch(hit, clampf(r * 0.35f, 0.5f, 2.2f), nrm);
                break;
            }
        }
    }
    for (int i = 0; i < 14; ++i) {
        Vec3 v(randf(-1, 1), randf(0.2f, 1.4f), randf(-1, 1));
        particles_.spawn(ParticleKind::Debris, pos, glm::normalize(v) * randf(4.0f, 12.0f), 0.7f);
    }
    // Explosion sound scaled by how big the warhead is.
    std::string snd = "snd/explosion_frag.ews";
    if (r >= 6.5f) snd = "snd/explosion_rpg.ews";
    else if (r <= 4.6f) snd = "snd/explosion_40mm.ews";
    audio_.playAt(snd, 1.0f, randf(0.95f, 1.05f) * (0.95f + clampf(r * 0.01f, 0.0f, 0.1f)), pos);
    // Blast damage with linear falloff: the player (friendly fire on) and every dynamic prop.
    float pd = glm::length(pos - player_.camera().pos);
    if (pd < r && !god_) {
        float k = 1.0f - pd / r;
        player_.takeDamage(k * damage * 0.9f, now_, &particles_);
    }
    if (g_physics) {
        // bodies() is read-only; collect the ids of dynamic bodies inside the blast, then
        // apply the impulses through the mutable physics world.
        std::vector<int> hitIds;
        for (const auto& b : g_physics->bodies()) {
            if (!b.dynamic) continue;
            Vec3 d = b.pos - pos;
            float dist = glm::length(d);
            if (dist > r * 1.4f || dist < 1e-3f) continue;
            hitIds.push_back(b.id);
        }
        for (int bid : hitIds) {
            for (auto& b : g_physics->bodiesMut()) {
                if (b.id != bid) continue;
                Vec3 d = b.pos - pos;
                float dist = std::max(1e-3f, glm::length(d));
                float k = 1.0f - dist / (r * 1.4f);
                Vec3 dir = glm::normalize(d + Vec3(0, 0.35f, 0));
                Vec3 push = dir * (k * 55.0f * std::min(20.0f, b.mass) * 0.05f);
                g_physics->applyImpulseAt(b, push, b.pos);
                break;
            }
        }
    }
    // Blast also marks any target inside the radius as hit.
    const auto& lv = world_.level();
    for (size_t i = 0; i < lv.targets.size(); ++i) {
        if (glm::length(lv.targets[i].pos - pos) < r) world_.hitTarget(int(i));
    }
    LOGC_D("game", "explosion r=" + std::to_string(r) + " at " + std::to_string(pos.x) + "," + std::to_string(pos.z));
}

void Game::onBulletImpact(const Vec3& pos, const Vec3& normal, int material, int ownerId, bool heavy) {
    (void)normal; (void)ownerId;
    // Impact sound chosen by surface material (0 hard/stone, 1 concrete, 2 metal, 3 wood, 4 target).
    std::string snd = "snd/impact_concrete.ews";
    if (material == 2) snd = "snd/impact_metal.ews";
    else if (material == 3) snd = "snd/impact_wood.ews";
    else if (material == 4) snd = "snd/impact_wood.ews";     // shooting-target boards
    audio_.playAt(snd, heavy ? 1.0f : 0.8f, randf(0.92f, 1.08f), pos);
    if (material == 0 && randf() < 0.22f) audio_.playAt("snd/ricochet.ews", 0.6f, randf(0.9f, 1.2f), pos);
    if (material == 4) {
        // A hit on a shooting target registers it and pings the hit marker.
        const auto& lv = world_.level();
        int best = -1; float bestD = 3.0f;
        for (size_t i = 0; i < lv.targets.size(); ++i) {
            float d = glm::length(lv.targets[i].pos - pos);
            if (d < bestD) { bestD = d; best = int(i); }
        }
        if (best >= 0) { world_.hitTarget(best); hud_.hitMarker(now_); }
    }
}

void Game::updateGrenades(float dt) {
    for (auto& g : grenades_) {
        if (!g.alive) continue;
        g.fuse -= dt;
        g.vel.y -= 9.81f * dt;
        Vec3 next = g.pos + g.vel * dt;
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        if (world_.traceSegment(g.pos, next, hit, nrm, mat, &body)) {
            float speed = glm::length(g.vel);
            g.pos = hit + nrm * 0.06f;
            g.vel = glm::reflect(g.vel, nrm) * 0.45f;
            g.vel.x *= 0.75f; g.vel.z *= 0.75f;        // rolling friction
            g.angVel *= 0.7f;
            if (speed > 1.4f) audio_.playAt("snd/grenade_bounce.ews", 0.85f, randf(0.9f, 1.15f), hit);
            if (g.fuse > 0.9f && mat != 4) { g.fuse = std::min(g.fuse, 0.55f); }   // impact-fused when it bounces off a solid
        } else {
            g.pos = next;
            // Soft rolling on the ground: damp vertical velocity near the floor.
            if (g.pos.y < -80.0f) g.alive = false;
        }
        if (g.fuse <= 0) {
            g.alive = false;
            onExplosion(g.pos, g.flash ? 1.5f : 6.0f, g.flash ? 25.0f : 95.0f, g.flash, 0);
            LOGC_D("game", "grenade detonated at " + std::to_string(g.pos.x) + "," + std::to_string(g.pos.z));
        }
    }
    grenades_.erase(std::remove_if(grenades_.begin(), grenades_.end(), [](auto& g){ return !g.alive; }), grenades_.end());
}

void Game::updateAmbience(float dt) {
    // Menu screens have no ambience bed: only an active, running level owns the loop.
    if (!inGame_ || !world_.loaded()) return;
    // snd_ambient 0 silences the bed (and stops an already-running loop); the value is
    // read into ambOn_ by applyCvars().
    if (!ambOn_) {
        ambTimer_ = 1.0f;
        return;
    }
    ambTimer_ -= dt;
    if (ambTimer_ <= 0.0f) {
        ambTimer_ = 999.0f;   // played once as a long loop; restarted when the map changes
        if (!ambSound_.empty()) audio_.playAmbience(ambSound_, 0.35f, 1.0f, true);
    }
}

// =====================================================================================
// Environment acoustics (snd_env)
// =====================================================================================
// The listener stands somewhere: open sky, a corridor/alley, a room or a huge hall.  The
// probe casts 8 horizontal rays at eye height plus one straight up (two-way traced from the
// geometry, the same query occlusion uses) and turns the result into the acoustic room the
// mixer reverbs into:
//   * ceiling height + how far the nearest walls are decide the zone (corridor / room / hall),
//   * open directions (no wall within 40 m) decide how much of the outdoor ambience leaks in
//     and WHERE from: the leak pans toward the opening, so a shot heard through a doorway on
//     the right puts the street ambience on the right,
//   * a closed room also gets its own low room tone (the "indoor ambience" the room has of
//     its own, distinct from the street bed outside).
void Game::updateEnvironment(float dt) {
    envTimer_ -= dt;
    if (envTimer_ > 0.0f) return;
    envTimer_ = 0.10f;                       // ~10 Hz, same budget class as occlusion
    AudioEngine::Environment e;              // defaults = open sky, dry
    e.wet = 0.0f; e.roomTone = 0.0f; e.outsideLeak = 1.0f; e.leakPan = 0.0f; e.zone = 0;
    e.dry = 1.0f; e.tail = 0.30f; e.damp = 0.60f; e.size = 0.40f; e.predelay = 0.0f;
    e.lowCut = 0.10f; e.brightness = 0.85f; e.roomSend = 0.0f;
    // Outside the playable bounds there is no room (the terrain apron, the border ring).
    EnvReport rep;
    const auto& lvBounds = world_.level();
    const Vec3 feet = player_.pos;
    const bool inBounds = feet.x >= lvBounds.boundsMin.x && feet.x <= lvBounds.boundsMax.x &&
                          feet.z >= lvBounds.boundsMin.z && feet.z <= lvBounds.boundsMax.z;
    if (!world_.loaded() || !inGame_ || !inBounds) {
        audio_.setEnvironment(e);            // menus / no level / outside: no room
        envReport_ = rep;
        return;
    }
    const Vec3 L = player_.camera().pos;
    static const float kAng[8] = {0.0f, 45.0f, 90.0f, 135.0f, 180.0f, 225.0f, 270.0f, 315.0f};
    const float kReach = 60.0f;
    float dist[8];
    int nOpen = 0, nNear = 0, nHit = 0;
    float distSum = 0.0f;
    Vec3 openSum(0.0f);
    for (int i = 0; i < 8; ++i) {
        float a = kAng[i] * (3.14159265f / 180.0f);
        Vec3 dir(std::sin(a), 0.0f, std::cos(a));
        Vec3 from = L + Vec3(0.0f, 0.10f, 0.0f);
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        float d = kReach;
        if (traceSegment(from, from + dir * kReach, hit, nrm, mat, &body) && mat >= 0)
            d = glm::length(hit - from);
        dist[i] = d;
        if (d >= 40.0f) { ++nOpen; openSum += dir; }
        else {
            ++nHit; distSum += d;
            if (d < 6.0f) ++nNear;
        }
    }
    // Ceiling: straight up (also two-way is unnecessary - the roof is a real box).
    Vec3 upHit, upN; int upMat = 0; RigidBody* upBody = nullptr;
    float ceiling = -1.0f;
    if (traceSegment(L + Vec3(0.0f, 0.15f, 0.0f), L + Vec3(0.0f, kReach, 0.0f), upHit, upN, upMat, &upBody) &&
        upMat >= 0) {
        ceiling = upHit.y - L.y;
    }
    // Only real walls count toward the mean depth: a probe that ran out past 40 m is "far".
    const float depth = nHit > 0 ? distSum / float(nHit) : kReach;
    // A real roof is at least ~1.6 m above the eyes; anything closer is the top of a box
    // the probe is standing in (a crate, a low wall) and means "open sky".
    const bool indoor = ceiling > 1.6f && ceiling < 18.0f;
    int zone;                                 // 0 open, 1 corridor, 2 room, 3 hall
    if (!indoor) {
        if (nNear >= 5 && depth <= 9.0f) zone = 1;   // an alley between walls, sky above
        else zone = 0;
    } else if (ceiling >= 4.2f && depth >= 9.0f) {
        zone = 3;                                    // a tall, wide hall (warehouse / prayer hall)
    } else if (nNear >= 4 && depth <= 7.0f) {
        zone = 1;                                    // a corridor: walls close on both sides
    } else {
        zone = 2;                                    // an ordinary room
    }
    // Direction of the opening relative to the listener: a door on the right must put the
    // outdoor leak on the right (pan +1), not somewhere behind the camera.
    float leakPan = 0.0f;
    if (nOpen > 0) {
        Vec3 flat = Vec3(openSum.x, 0.0f, openSum.z);
        float len = glm::length(flat);
        if (len > 1e-4f) {
            flat /= len;
            float cy = std::cos(player_.yaw), sy = std::sin(player_.yaw);
            Vec3 right(cy, 0.0f, -sy);          // same basis as AudioEngine::computeSpatial
            leakPan = glm::dot(flat, right);
        }
    }
    // Per-zone acoustic profile.  `size` scales the reverb delays, `tail` its feedback,
    // `damp` the high-frequency loss inside the loop, `lowCut` the low end of the return.
    switch (zone) {
        case 0:                               // open ground: no tail at all, a hint of far field
            e.wet = 0.0f; e.tail = 0.30f; e.damp = 0.65f; e.size = 0.40f;
            e.predelay = 0.0f; e.lowCut = 0.25f; e.brightness = 0.80f; e.roomTone = 0.0f;
            break;
        case 1:                               // corridor / alley: short bright slap, no lows
            e.wet = 0.32f; e.tail = 0.46f; e.damp = 0.42f; e.size = 0.34f;
            e.predelay = 5.0f; e.lowCut = 0.55f; e.brightness = 1.20f; e.roomTone = 0.18f;
            break;
        case 2:                               // room: tight, fairly bright decay
            e.wet = 0.50f; e.tail = 0.60f; e.damp = 0.52f; e.size = 0.56f;
            e.predelay = 9.0f; e.lowCut = 0.30f; e.brightness = 0.95f; e.roomTone = 0.34f;
            break;
        default:                              // hall: long, darker tail
            e.wet = 0.62f; e.tail = 0.80f; e.damp = 0.30f; e.size = 0.92f;
            e.predelay = 22.0f; e.lowCut = 0.12f; e.brightness = 1.05f; e.roomTone = 0.22f;
            break;
    }
    // How much of the outdoor bed gets through: none from a sealed bunker, everything in
    // the open, and proportionally more the more openings there are.
    const float openFrac = float(nOpen) / 8.0f;
    if (zone == 0) e.outsideLeak = 1.0f;
    else if (zone == 1 && !indoor) e.outsideLeak = 0.72f;             // open alley
    else e.outsideLeak = clampf(0.16f + 0.62f * openFrac, 0.10f, 0.85f);
    e.leakPan = (nOpen > 0) ? clampf(leakPan, -1.0f, 1.0f) : 0.0f;
    e.roomSend = 1.0f;
    // A bigger measured ceiling/floor makes the hall physically bigger (longer delays).
    if (zone == 3) e.size = clampf(0.80f + (ceiling - 4.5f) * 0.02f, 0.80f, 1.0f);
    e.zone = zone;
    audio_.setEnvironment(e);
    rep.zone = zone; rep.wet = e.wet; rep.leak = e.outsideLeak; rep.leakPan = e.leakPan;
    rep.ceiling = ceiling; rep.openFrac = openFrac; rep.depth = depth;
    envReport_ = rep;
}

std::string Game::environmentLine() const {
    const EnvReport& r = envReport_;
    std::string s = std::string("env zone=") + AudioEngine::environmentZoneName(r.zone) +
                    " wet=" + std::to_string(int(r.wet * 100.0f + 0.5f)) + "% leak=" +
                    std::to_string(int(r.leak * 100.0f + 0.5f)) + "% leakPan=" +
                    std::to_string(int(r.leakPan * 100.0f)) + "% ceiling=" +
                    (r.ceiling < 0.0f ? std::string("sky") : std::to_string(r.ceiling)) +
                    " open=" + std::to_string(int(r.openFrac * 100.0f + 0.5f)) + "% depth=" +
                    std::to_string(r.depth);
    return s;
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
                LOGC_I("game", "scavenged " + std::to_string(scavenged) + " rounds of " + gd->ammoName);
            }
            return;
        }
        // Dissimilar weapon: own distinct instance; its magazine ammo is never inherited.
        // The gun it replaces is dropped on the ground as a physical body, so the swap is
        // visible instead of the old weapon evaporating.
        if (gw.hasBody && g_physics) g_physics->removeBodyById(gw.bodyId, 1);
        gw.hasBody = false;
        gw.active = false;
        giveWeaponDropping(gw.weapon, player_.hasWeapon[0] && player_.hasWeapon[1] ? player_.activeSlot : -1);
        audio_.play("snd/pickup.ews");
        hud_.setMessage("ПОДОБРАНО: " + gd->name, now_);
        LOGC_I("game", "picked up " + gd->name);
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
        // Demo recording on the dedicated server: sample the (spawned) player pose too so
        // `rec` produces a real file there as well.
        if (recActive_) {
            recTimer_ += dt;
            const float step = 1.0f / 30.0f;
            int guard = 0;
            while (recTimer_ >= step && guard++ < 8) { recTimer_ -= step; writeDemoFrame(); }
        }
        server_.pump();
        statusTimer_ += dt;
        if (statusTimer_ >= 30.0f) { statusTimer_ = 0.0f; logServerStatus(); }
        return;
    }
    // Loading screen: the level is already resident and renders behind the overlay; the
    // progress bar fills with the remaining timer and play starts when it runs out.
    if (loading_) {
        now_ += dt;
        loadRemain_ -= dt;
        loadProgress_ = 1.0f - clampf(loadRemain_ / loadTotal_, 0.0f, 1.0f);
        menus_.setLoadingProgress(loadProgress_);
        if (loadRemain_ <= 0.0f) finishMapLoad();
        return;
    }
    // Pause: the world is frozen. Only the menu (and the console overlay) tick.
    if (paused_) {
        particles_.update(0.0f);
        return;
    }
    now_ += dt;
    lights_.update(dt, now_);           // transient flashes (muzzle, blasts) burn down here
    if (g_physics) g_physics->step(dt);
    particles_.update(dt);
    audio_.setListener(player_.camera().pos, player_.yaw, player_.pitch);
    audio_.setListenerVel(player_.vel);
    // Occlusion is probed from the game thread (never from the audio thread): a cheap
    // two-way segment trace listener <-> emitter, ~20 Hz.
    occTimer_ -= dt;
    if (occTimer_ <= 0.0f) {
        occTimer_ = 0.05f;
        audio_.refreshOcclusion([this](const Vec3& from, const Vec3& to) -> float {
            Vec3 rel = to - from;
            float d = glm::length(rel);
            if (d < 1.5f) return 0.0f;
            Vec3 dir = rel / d;
            Vec3 p, n; int mat = 0; RigidBody* body = nullptr;
            if (!traceSegment(from + dir * 0.2f, to - dir * 0.3f, p, n, mat, &body)) return 0.0f;
            if (mat < 0) return 0.0f;                     // invisible boundary wall
            Vec3 p2, n2; int mat2 = 0; RigidBody* body2 = nullptr;
            if (!traceSegment(to - dir * 0.2f, from + dir * 0.2f, p2, n2, mat2, &body2)) return 0.5f;
            return 1.0f;
        });
    }
    updateAmbience(dt);
    updateEnvironment(dt);
    audio_.update(dt);
    if (g_ballistics && inGame_) g_ballistics->update(dt);
    // Flying rockets: a moving 3D emitter (rocket_loop) whose pitch shifts with the Doppler
    // effect as it closes on / recedes from the listener.
    if (g_ballistics) {
        std::vector<int> live;
        for (auto& p : g_ballistics->projectilesMut()) {
            if (p.kind != ProjectileKind::Rocket) continue;
            if (p.audioVoice == 0) {
                p.audioVoice = audio_.playAtVel("snd/rocket_loop.ews", 0.9f, 1.0f, p.pos, p.vel, true);
                if (p.audioVoice == 0) continue;
            } else {
                audio_.updateVoice(p.audioVoice, p.pos, p.vel);
            }
            live.push_back(p.audioVoice);
        }
        for (int id : rocketVoices_) {
            if (std::find(live.begin(), live.end(), id) == live.end()) audio_.stopVoice(id);
        }
        rocketVoices_.swap(live);
    }
    if (inGame_ && levelFreePlayer_) {
        // A scripted display level (snd_test) owns the frame: the listener never moves,
        // nothing is simulated for the player, and the map's Lua hooks drive the timeline.
        script_.callHookNum("on_level_tick", double(dt));
    } else if (inGame_) {
        Input& inp = g_window ? g_window->input() : dummyInput_;
        // Surface material under the player's feet drives the footstep sample (concrete/metal/
        // wood/gravel/grass/snow). Resolved from the floor box the capsule stands on.
        {
            std::string surf = "concrete";
            const auto& lv = world_.level();
            for (const auto& b : lv.boxes) {
                if (!b.solid || !b.visible) continue;
                if (std::abs(b.pos.x - player_.pos.x) > b.size.x * 0.5f + 0.4f) continue;
                if (std::abs(b.pos.z - player_.pos.z) > b.size.z * 0.5f + 0.4f) continue;
                float top = b.pos.y + b.size.y * 0.5f;
                if (top > player_.pos.y + 0.35f || top < player_.pos.y - 1.4f) continue;
                if (b.texture.find("metal") != std::string::npos || b.texture.find("rust") != std::string::npos) surf = "metal";
                else if (b.texture.find("wood") != std::string::npos) surf = "wood";
                else if (b.texture.find("gravel") != std::string::npos || b.texture.find("dirt") != std::string::npos || b.texture.find("mud") != std::string::npos) surf = "gravel";
                else if (b.texture.find("grass") != std::string::npos || b.texture.find("forest") != std::string::npos || b.texture.find("moss") != std::string::npos) surf = "grass";
                else if (b.texture.find("snow") != std::string::npos || b.texture.find("ice") != std::string::npos) surf = "snow";
                break;
            }
            if (surf == "concrete" && world_.hasTerrain()) {
                const std::string& tt = world_.terrain().texture;
                if (tt.find("snow") != std::string::npos) surf = "snow";
                else if (tt.find("forest") != std::string::npos || tt.find("grass") != std::string::npos) surf = "grass";
                else if (tt.find("dirt") != std::string::npos || tt.find("gravel") != std::string::npos || tt.find("sand") != std::string::npos) surf = "gravel";
            }
            player_.surfaceSound = surf;
        }
        // Survival: remember the weapon in hand, a shot is a magazine round spent this frame.
        const int slotBefore = player_.activeSlot;
        const WeaponInstance* aw0 = player_.active();
        const int magBefore = aw0 ? aw0->magAmmo : -1;
        const std::string defBefore = aw0 ? aw0->defName : std::string();
        player_.update(dt, now_, inp, world_, weaponLib_, &particles_, *g_ballistics, audio_,
                       !console_.fullOpen && !console_.stripOpen && !survival_.shopOpen());
        if (survival_.active() && magBefore >= 0) {
            const WeaponInstance* aw1 = player_.active();
            if (aw1 && player_.activeSlot == slotBefore && aw1->defName == defBefore && aw1->magAmmo < magBefore)
                handleSurvivalShot();
        }
        // A frag that cooked off in the hand detonates right where the player stands.
        if (player_.grenadeBlowupPending) {
            player_.grenadeBlowupPending = false;
            Camera c = player_.camera();
            Vec3 pos = c.pos + c.forward() * 0.30f - Vec3(0, 0.25f, 0);
            onExplosion(pos, player_.grenadeBlowupFlash ? 1.5f : 6.0f,
                        player_.grenadeBlowupFlash ? 25.0f : 95.0f, player_.grenadeBlowupFlash, player_.id);
        }
        updateGrenades(dt);
        updatePickup();
        if (survival_.active()) {
            // Opponents see the player through the level geometry; their damage lands here.
            SurvivalTarget tgt;
            tgt.present = true;
            tgt.pos = player_.pos;
            tgt.clearLine = [this](Vec3 a, Vec3 b) {
                Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
                return !world_.traceSegment(a, b, hit, nrm, mat, &body);
            };
            survival_.update(dt, now_, inp.pressed(Key::F5), tgt);
            const float incoming = survival_.drainPlayerDamage();
            if (incoming > 0.0f && !god_) player_.takeDamage(incoming, now_, &particles_);
            if (survival_.wave() != survivalLastWave_) {
                survivalLastWave_ = survival_.wave();
                menus_.noteSurvivalWave(survival_.map(), survivalLastWave_);
            }
            if (!survival_.shopOpen() && survival_.nearShop(player_.pos) && prompt_.empty())
                prompt_ = survival_.shopUnlocked() ? "F — АРСЕНАЛ ВООРУЖЕНИЯ" : "АРСЕНАЛ ЗАКРЫТ — ПРОЙДИТЕ ПЕРВУЮ ВОЛНУ";
        }
        if (demoPlaying_) updateDemoPlayback(dt);
        // Demo recording samples the player pose at 30 Hz while a level is running.
        if (recActive_) {
            recTimer_ += dt;
            const float step = 1.0f / 30.0f;
            int guard = 0;
            while (recTimer_ >= step && guard++ < 8) { recTimer_ -= step; writeDemoFrame(); }
        }
        server_.pump();
        client_.pump();
        // Server state broadcast paced by net_rate (server must be running).
        if (server_.running()) {
            netTimer_ -= dt;
            if (netTimer_ <= 0.0f) {
                netTimer_ = 1.0f / float(std::max(5, std::min(128, netRate_)));
                NetPlayerState ps;
                ps.id = player_.id;
                ps.pos = player_.pos;
                ps.vel = player_.vel;
                ps.yaw = player_.yaw;
                ps.pitch = player_.pitch;
                ps.activeSlot = player_.activeSlot;
                ps.stance = int(player_.stance);
                std::snprintf(ps.name, sizeof(ps.name), "%s", player_.name.c_str());
                server_.broadcastState({ps});
            }
        }
        if (inp.pressed(Key::F) && !survival_.shopOpen()) {
            if (survival_.active() && survival_.nearShop(player_.pos)) {
                if (survival_.shopUnlocked()) survival_.openShop();
            } else {
                interactPickup();
            }
        }
        if (nightVisionReady_ && inp.pressed(Key::N)) player_.nightVision = !player_.nightVision;
        if (g_renderer) {
            g_renderer->setNightVision(player_.nightVision);
            g_renderer->setDamageFlash(player_.damageFlash);
        }
        // Ordinary level scripts: ambient hooks (insects, distant aircraft, timers).
        if (mapScripted_) script_.callHookNum("on_level_tick", double(dt));
    }
    // A script asked to leave the level (leave_level()): do it now, after the tick.
    if (deferLeave_) {
        deferLeave_ = false;
        leaveToMenu();
    }
    // Menus: nothing to advance (the audio bed keeps ticking above; music is handled by the
    // audio engine itself), the menu input is serviced in handleInput().
}

// --- survival -----------------------------------------------------------------------------
// A shot that spent a round is a hitscan against the opponents, up to the first world hit.
void Game::handleSurvivalShot() {
    const WeaponInstance* w = player_.active();
    if (!w) return;
    const WeaponDef* d = weaponLib_.get(w->defName);
    if (!d || d->cls == WeaponClass::Launcher) return;
    Camera c = player_.camera();
    Vec3 o = c.pos;
    Vec3 dir = glm::normalize(c.forward());
    Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
    float dist = 300.0f;
    if (world_.traceSegment(o, o + dir * 300.0f, hit, nrm, mat, &body)) dist = glm::length(hit - o);
    const float dmg = d->ammo.damage > 1.0f ? d->ammo.damage : 25.0f;
    if (survival_.shotHit(o, dir, dist, dmg)) hud_.hitMarker(now_);
}

void Game::handleShopKey(Key k) {
    const auto& cats = shopCategories();
    std::vector<std::string> names;
    int listSize = int(cats.size());
    if (survival_.shopLevel() == 1) {
        names = weaponLib_.names(cats[size_t(survival_.shopCat())].cls);
        listSize = int(names.size());
    }
    SurvivalMode::ShopAction a = survival_.shopKey(k, listSize, names);
    if (a.buy) buyWeapon(a.weapon);
    if (a.close) {
        if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
    }
}

// Pays for a weapon and puts it in the second slot (if empty) or in the hand.
void Game::buyWeapon(const std::string& name) {
    const WeaponDef* d = weaponLib_.get(name);
    if (!d) return;
    int price = 0;
    for (const auto& c : shopCategories()) if (c.cls == d->cls) price = c.price;
    if (!survival_.spend(price)) {
        hud_.setMessage("НЕДОСТАТОЧНО ДЕНЕГ", now_);
        return;
    }
    const int slot = !player_.hasWeapon[1] ? 1 : player_.activeSlot;
    player_.giveWeapon(weaponLib_.create(name), slot);
    if (player_.reserve[d->ammoName] < d->magSize * 2) player_.reserve[d->ammoName] = d->magSize * 2;
    hud_.setMessage("КУПЛЕНО: " + name, now_);
}

// --- lighting ----------------------------------------------------------------------------
// Map lights are derived from the static decoration list: any street lamp gets a warm sodium
// pool under its head (the model's arm puts the head 1.55 m to the -Z side of the pole), and
// watchtowers get a small working light. Night maps get a moon key light instead of the
// afternoon sun; the beacon lamps on towers blink.
void Game::spawnMapLights() {
    lights_.clear();
    blinker_ = 0.0f;
    const auto& decos = world_.level().decos;
    bool night = world_.level().night;
    int lampIdx = 0;
    for (const auto& d : decos) {
        if (d.model.empty()) continue;
        if (d.model.find("lamp") != std::string::npos) {
            float cr = std::cos(d.yaw), sr = std::sin(d.yaw);
            // Decoration models are yawed around Y; the arm points down local -Z.
            Vec3 head = d.pos + Vec3(1.55f * d.scale * sr, (6.5f - 0.02f) * d.scale, 1.55f * d.scale * cr);
            PointLight l;
            l.pos = head;
            l.color = night ? Vec3(1.0f, 0.72f, 0.38f) : Vec3(1.0f, 0.86f, 0.62f);
            l.radius = night ? 19.0f : 13.0f;
            l.intensity = night ? 2.1f : 1.05f;
            l.flicker = (lampIdx % 5 == 3) ? 0.12f : 0.0f;   // every fifth lamp buzzes a little
            l.phase = float(lampIdx) * 1.7f;
            l.dynamic = false;
            lights_.add(l);
            lampIdx++;
            continue;
        }
        if (d.model.find("watchtower") != std::string::npos) {
            PointLight l;
            l.pos = d.pos + Vec3(0, 5.9f * d.scale, 0);
            l.color = Vec3(1.0f, 0.80f, 0.52f);
            l.radius = 15.0f;
            l.intensity = night ? 1.4f : 0.8f;
            l.flicker = 0.06f;
            l.phase = randf(0.0f, 6.0f);
            l.dynamic = false;
            lights_.add(l);
            continue;
        }
        if (d.model.find("tower") != std::string::npos && night) {
            // Beacon on tall mast structures: slow red blink handled in syncLights.
            PointLight l;
            l.pos = d.pos + Vec3(0, 11.0f * d.scale, 0);
            l.color = Vec3(1.0f, 0.16f, 0.10f);
            l.radius = 12.0f;
            l.intensity = 0.0f;             // driven by the blink below
            l.dynamic = false;
            l.phase = 1.0f;                 // sentinel: beacon (see syncLights)
            lights_.add(l);
        }
    }
    LOGI_C("render", "map lights: " + std::to_string(lights_.count()) + (!decos.empty() ? "" : " (no decos)"));
}

void Game::syncLights(float dt, float now) {
    // A pool of dynamic lights that must not grow without bound: keep the permanent map
    // lights plus the most recent transient flashes (muzzle, blasts).
    static thread_local float s_last = 0.0f;
    float d = now - s_last;
    if (d < 0.0f) d = 0.0f;
    s_last = now;
    lights_.update(std::min(dt, 0.1f), now);
    int transient = 0;
    for (const auto& l : lights_.lights()) if (l.dynamic) transient++;
    if (transient > 14) {
        int drop = transient - 14;
        auto& ls = lights_.lightsMut();
        for (auto it = ls.begin(); it != ls.end() && drop > 0;) {
            if (it->dynamic) { it = ls.erase(it); drop--; }
            else ++it;
        }
    }
    // Tower beacons (phase == 1 sentinel): slow red pulse, bright for a third of a second.
    float blink = std::fmod(now, 2.2f) < 0.35f ? 2.2f : 0.0f;
    for (auto& l : lights_.lightsMut())
        if (!l.dynamic && l.phase == 1.0f && !l.shadow) l.intensity = blink;

    // Muzzle / flashlight: a light held at the camera, slightly ahead of the view. The
    // flashlight cone is wider than a muzzle flash and follows the player's aim.
    Vec3 camPos = player_.camera().pos;
    if (flashlightOn_) {
        Camera c = player_.camera();
        Vec3 fwd = c.forward();
        Vec3 lp = c.pos + fwd * 0.55f + Vec3(0, -0.12f, 0);
        lights_.addDynamic(lp, Vec3(1.0f, 0.93f, 0.80f), 22.0f, 1.55f, 0.001f, false, false);
        lights_.lightsMut().back().life = 0.02f;
        lights_.lightsMut().back().maxLife = 0.02f;
        lights_.lightsMut().back().intensity = 1.55f;
    }
    lights_.select(camPos, Renderer::kMaxPointLights, litSel_);
    lightPos_.clear();
    lightCol_.clear();
    for (int idx : litSel_) {
        const PointLight& l = lights_.lights()[size_t(idx)];
        Vec3 col = LightSystem::effective(l, now);
        lightPos_.push_back(Vec4(l.pos, l.radius));
        lightCol_.push_back(col);
    }
    if (g_renderer) g_renderer->setPointLights(lightPos_, lightCol_);
}

// Real projected shadows: every solid box / prop in view throws its full silhouette along
// the key light onto whatever is below it. The silhouette is the convex hull of the box's 8
// corners projected onto the horizontal plane of its base; the shadow volume is that hull
// translated along the light direction by the height the box reaches. This replaces the old
// two-nested-quads blob (which did not depend on the light direction at all, so shadows did
// not move as the sun did, and flat quads never matched a rotated object's outline).
void Game::renderSunShadows(Renderer& r) {
    if (!sunShadow_) return;
    const Vec3 L = r.lightDir();                     // direction TOWARDS the light
    Vec3 toSun = L;
    if (toSun.y < 0.16f) {
        toSun.y = 0.16f;                             // grazing sun: clamp so shadows stay finite
        toSun = glm::normalize(toSun);
    }
    const Camera& cam = r.camera();
    const float range = 120.0f;
    // The shadow of a convex footprint translated along the light ray is the convex hull of
    // the base footprint and its translated copy.  Emitting the base polygon AND the swept
    // quads as separate multiply triangles double-darkened every overlap (base vs swept side
    // is ~70% overlap for a 1.2 m box) — that is what turned a soft shadow into a dark slab
    // with a hard rectangular edge.  One hull + the feather ring is both correct and cheap.
    auto hull = [](const Vec2* pts, int n, Vec2* out) -> int {
        Vec2 a[16];
        for (int i = 0; i < n; ++i) a[i] = pts[i];
        std::sort(a, a + n, [](const Vec2& p, const Vec2& q) { return p.x < q.x || (p.x == q.x && p.y < q.y); });
        Vec2 h[32];
        int k = 0;
        for (int i = 0; i < n; ++i) {
            while (k >= 2 && (h[k-1].x - h[k-2].x) * (a[i].y - h[k-2].y) - (h[k-1].y - h[k-2].y) * (a[i].x - h[k-2].x) <= 0.0f) k--;
            h[k++] = a[i];
        }
        for (int i = n - 2, t = k + 1; i >= 0; --i) {
            while (k >= t && (h[k-1].x - h[k-2].x) * (a[i].y - h[k-2].y) - (h[k-1].y - h[k-2].y) * (a[i].x - h[k-2].x) <= 0.0f) k--;
            h[k++] = a[i];
        }
        int m = std::max(0, k - 1);
        for (int i = 0; i < m && i < 16; ++i) out[i] = h[i];
        return m;
    };
    const float kx = -toSun.x / toSun.y, kz = -toSun.z / toSun.y;
    r.beginShadowBatch();
    for (const auto& b : world_.level().boxes) {
        if (!b.visible || !b.solid) continue;
        if (std::max(b.size.x, b.size.z) > 48.0f) continue;
        float ground = b.pos.y - b.size.y * 0.5f;
        if (ground > 14.0f || ground < -6.0f) continue;
        Vec3 toCam = b.pos - cam.pos;
        if (glm::dot(toCam, toCam) > range * range) continue;
        if (!r.sphereInFrame(b.pos, std::max(b.size.x, std::max(b.size.y, b.size.z)) * 0.9f + 2.0f)) continue;
        float hx = b.size.x * 0.5f, hz = b.size.z * 0.5f;
        float cr = std::cos(b.yaw), sr = std::sin(b.yaw);
        const float height = std::min(b.size.y, 40.0f);
        Vec2 pts[16];
        int n = 0;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sz = -1; sz <= 1; sz += 2) {
                float x = b.pos.x + sx * hx * cr + sz * hz * sr;
                float z = b.pos.z - sx * hx * sr + sz * hz * cr;
                pts[n++] = Vec2(x, z);                                  // base corner
                pts[n++] = Vec2(x + kx * height, z + kz * height);      // its shadow end
            }
        Vec2 hp[16];
        int hn = hull(pts, n, hp);
        if (hn < 3) continue;
        const float y = ground + 0.035f;
        Vec3 poly[16];
        for (int i = 0; i < hn; ++i) poly[i] = Vec3(hp[i].x, y, hp[i].y);
        float strength = std::min(0.62f, 0.30f + height * 0.012f);
        // Higher objects cast a softer (wider relative) penumbra; a kerb-length shadow stays
        // fairly crisp so the contact still reads.
        float feather = std::max(0.16f, std::min(1.4f, 0.14f + height * 0.10f));
        r.pushShadowPoly(poly, hn, strength, feather);
    }
    // Props and dynamic crates/bodies: the REAL silhouette of the body's model along the
    // key light, rebuilt every frame (a rolling barrel's shadow has to move with it; the
    // old hull was built from an axis-aligned box and its 0.035 m ground lift meant the
    // shadow snapped away whenever the body's collision box changed with its rotation -
    // a barrel lying on its side has a different AABB than a standing one).
    if (g_physics) {
        for (const auto& rb : g_physics->bodies()) {
            if (!rb.dynamic && rb.kind != BodyKind::Dynamic) continue;
            if (glm::dot(rb.pos - cam.pos, rb.pos - cam.pos) > range * range) continue;
            Vec3 he = rb.worldHalfExtents();
            Vec3 ctr = rb.com();          // collision box centre (offset for weapon bodies)
            float ground = ctr.y - he.y;
            if (ground > 14.0f) continue;
            if (!r.sphereInFrame(ctr, std::max(he.x, std::max(he.y, he.z)) * 2.0f + 2.0f)) continue;
            const float h = std::min(he.y * 2.0f, 20.0f);
            bool drew = false;
            if (!rb.model.empty() && rb.model != "box" && g_modelManager) {
                const Model* mdl = g_modelManager->load(rb.model);
                if (mdl) {
                    const Mat4 m = rb.transform();
                    std::vector<float> tris;
                    tris.reserve(512);
                    for (const SubMesh& sm : mdl->submeshes) {
                        if (sm.verts.empty()) continue;
                        const size_t n = sm.verts.size();
                        if (sm.indices.size() == n) {
                            for (size_t v = 0; v + 2 < n; v += 3)
                                for (int k = 0; k < 3; ++k) {
                                    Vec3 p = Vec3(m * Vec4(sm.verts[v + k].pos, 1.0f));
                                    tris.push_back(p.x); tris.push_back(p.y); tris.push_back(p.z);
                                }
                        } else {
                            for (size_t t = 0; t + 2 < sm.indices.size(); t += 3)
                                for (int k = 0; k < 3; ++k) {
                                    uint32_t vi = sm.indices[t + k];
                                    if (vi >= n) continue;
                                    Vec3 p = Vec3(m * Vec4(sm.verts[vi].pos, 1.0f));
                                    tris.push_back(p.x); tris.push_back(p.y); tris.push_back(p.z);
                                }
                        }
                    }
                    if (!tris.empty()) {
                        // Ground under the body: terrain if present, else its lowest point.
                        float gy = ground;
                        if (world_.hasTerrain()) {
                            float gh = world_.terrainHeight(ctr.x, ctr.z);
                            if (gh > -1e8f && std::abs(gh - ground) < 2.0f) gy = gh;
                        }
                        float feather = std::max(0.14f, std::min(1.0f, 0.12f + h * 0.12f));
                        Renderer::ShadowMesh sm = Renderer::buildShadowSilhouette(
                            tris.data(), int(tris.size() / 3), toSun, gy + 0.035f, 0.40f, feather, 14);
                        r.pushShadowMesh(sm);
                        drew = !sm.pos.empty();
                    }
                }
            }
            if (drew) continue;
            // Box bodies / missing models: keep the projected hull as the fallback.
            Vec2 pts[8];
            int n = 0;
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sz = -1; sz <= 1; sz += 2) {
                    float x = ctr.x + sx * he.x, z = ctr.z + sz * he.z;
                    pts[n++] = Vec2(x, z);
                    pts[n++] = Vec2(x + kx * h, z + kz * h);
                }
            Vec2 hp[8];
            int hn = hull(pts, n, hp);
            if (hn < 3) continue;
            const float y = ground + 0.035f;
            Vec3 poly[8];
            for (int i = 0; i < hn; ++i) poly[i] = Vec3(hp[i].x, y, hp[i].y);
            float feather = std::max(0.14f, std::min(1.0f, 0.12f + h * 0.12f));
            r.pushShadowPoly(poly, hn, 0.40f, feather);
        }
    }
    r.flushShadowBatch();
}

// --- demo recording / playback ----------------------------------------------------------
// File layout: magic "ENCDEMO1" (8 bytes), map name (32 bytes, NUL padded), then frames of
// { float t; float x, y, z; float yaw, pitch; int8 stance, slot; } (30 bytes) until EOF.
static constexpr const char* kDemoMagic = "ENCDEMO1";

std::string Game::demoDir() const {
    return dataDir_ + "/demos";
}

bool Game::startRecording(const std::string& name) {
    if (recActive_) stopRecording();
    std::error_code ec;
    fs::create_directories(demoDir(), ec);
    std::string fname = name.empty() ? std::string() : name;
    if (fname.empty()) {
        std::time_t tt = std::time(nullptr);
        char buf[64];
        std::strftime(buf, sizeof(buf), "demo_%Y%m%d_%H%M%S", std::localtime(&tt));
        fname = buf;
    }
    if (fname.size() < 4 || fname.substr(fname.size() - 4) != ".edm") fname += ".edm";
    std::string path = demoDir() + "/" + fname;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { LOGW_C("game", "could not open demo file " + path); return false; }
    char mapName[32] = {};
    std::snprintf(mapName, sizeof(mapName), "%s", world_.currentMap().c_str());
    std::fwrite(kDemoMagic, 1, 8, f);
    std::fwrite(mapName, 1, 32, f);
    recFile_ = f;
    recActive_ = true;
    recPath_ = path;
    recFrames_ = 0;
    recTimer_ = 0.0f;
    recStart_ = now_;
    LOGI_C("game", "recording demo " + path);
    return true;
}

void Game::writeDemoFrame() {
    if (!recActive_ || !recFile_) return;
    // Frame times are relative to the moment recording started so playback can start at 0.
    float hdr[7] = { now_ - recStart_, player_.pos.x, player_.pos.y, player_.pos.z, player_.yaw, player_.pitch, 0.0f };
    int8_t tail[2] = { int8_t(player_.stance), int8_t(player_.activeSlot) };
    std::fwrite(hdr, sizeof(float), 7, recFile_);
    std::fwrite(tail, 1, 2, recFile_);
    ++recFrames_;
}

bool Game::stopRecording() {
    if (!recActive_) return false;
    if (recFile_) { std::fclose(recFile_); recFile_ = nullptr; }
    recActive_ = false;
    LOGI_C("game", "demo recorded: " + recPath_ + " (" + std::to_string(recFrames_) + " frames)");
    return true;
}

bool Game::loadDemo(const std::string& name, std::string& mapOut) {
    demoFrames_.clear();
    std::string fname = name;
    if (fname.size() < 4 || fname.substr(fname.size() - 4) != ".edm") fname += ".edm";
    std::string path = demoDir() + "/" + fname;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8] = {};
    char mapName[32] = {};
    if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, kDemoMagic, 8) != 0 ||
        std::fread(mapName, 1, 32, f) != 32) {
        std::fclose(f);
        return false;
    }
    mapName[31] = 0;
    mapOut = mapName;
    float hdr[7];
    while (std::fread(hdr, sizeof(float), 7, f) == 7) {
        int8_t tail[2] = {0, 0};
        if (std::fread(tail, 1, 2, f) != 2) break;
        DemoFrame fr;
        fr.t = hdr[0];
        fr.pos = Vec3(hdr[1], hdr[2], hdr[3]);
        fr.yaw = hdr[4];
        fr.pitch = hdr[5];
        fr.stance = tail[0];
        fr.slot = tail[1];
        demoFrames_.push_back(fr);
    }
    std::fclose(f);
    return !demoFrames_.empty();
}

std::vector<std::string> Game::listDemos() const {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::exists(demoDir(), ec)) return out;
    for (const auto& e : fs::directory_iterator(demoDir(), ec)) {
        if (!e.is_regular_file()) continue;
        std::string n = e.path().filename().string();
        if (n.size() >= 4 && n.substr(n.size() - 4) == ".edm") out.push_back(n);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void Game::applyDemoPose(const DemoFrame& f) {
    player_.pos = f.pos;
    player_.yaw = f.yaw;
    player_.pitch = f.pitch;
    player_.vel = Vec3(0);
    if (f.stance >= 0 && f.stance <= 2) player_.stance = Stance(f.stance);
}

bool Game::startDemoPlayback(const std::string& name) {
    if (recActive_) stopRecording();
    if (demoPlaying_) stopDemoPlayback();
    if (name.empty()) return false;
    std::string mapName;
    if (!loadDemo(name, mapName)) {
        demoFrames_.clear();
        return false;
    }
    if (!mapName.empty() && (!world_.loaded() || world_.currentMap() != mapName)) {
        if (!startMap(mapName)) { demoFrames_.clear(); return false; }
    }
    // Optional map load above ended the old session (which clears the buffer list too),
    // so re-read to be safe when a map was switched.
    if (demoFrames_.empty() && !loadDemo(name, mapName)) return false;
    demoName_ = name;
    demoIdx_ = 0;
    demoClock_ = 0.0f;
    demoPlaying_ = true;
    applyDemoPose(demoFrames_.front());
    LOGI_C("game", "demo playback: " + name + " (" + std::to_string(demoFrames_.size()) + " frames)");
    return true;
}

void Game::stopDemoPlayback() {
    if (!demoPlaying_) return;
    demoPlaying_ = false;
    demoFrames_.clear();
    demoIdx_ = 0;
    demoClock_ = 0.0f;
}

void Game::updateDemoPlayback(float dt) {
    if (demoFrames_.empty()) { stopDemoPlayback(); return; }
    demoClock_ += dt;
    // Frames stay sorted by t; advance the cursor to the frame at/after the playback clock.
    size_t i = demoIdx_;
    while (i + 1 < demoFrames_.size() && demoFrames_[i + 1].t <= demoClock_) ++i;
    demoIdx_ = i;
    if (demoClock_ >= demoFrames_.back().t) {
        applyDemoPose(demoFrames_.back());
        const std::string nm = demoName_;
        stopDemoPlayback();
        LOGI_C("game", "demo playback finished: " + nm);
        return;
    }
    // Interpolate between frame i and i+1 for a smooth ghost camera.
    if (i + 1 < demoFrames_.size()) {
        const DemoFrame& a = demoFrames_[i];
        const DemoFrame& b = demoFrames_[i + 1];
        float span = std::max(1e-4f, b.t - a.t);
        float k = clampf((demoClock_ - a.t) / span, 0.0f, 1.0f);
        DemoFrame f = a;
        f.pos = glm::mix(a.pos, b.pos, k);
        f.yaw = lerpf(a.yaw, b.yaw, k);
        f.pitch = lerpf(a.pitch, b.pitch, k);
        // Take the stance from whichever frame is closer (discrete).
        if (k > 0.5f) f.stance = b.stance;
        applyDemoPose(f);
    } else {
        applyDemoPose(demoFrames_[i]);
    }
}

void Game::logServerStatus() {
    LOGS_I("core", "status: uptime=" + std::to_string(int(now_)) + "s map=" +
            (world_.currentMap().empty() ? std::string("(none)") : world_.currentMap()) +
            " clients=" + std::to_string(server_.clientCount()) +
            " port=" + std::to_string(server_.port()) +
            " bodies=" + std::to_string(g_physics ? g_physics->bodyCount() : 0));
}

Renderer& Game::renderer() { return *g_renderer; }

void Game::render() {
    if (dedicated_ || !g_renderer) return;
    Renderer& r = *g_renderer;
    Text* txt = (Text*)g_gameText;
    Color sky = Color::hex(world_.level().skyHex);
    // While a level is loading its world is already resident and is what renders behind the
    // loading overlay (the map is the loading screen's background).
    const bool loadingView = loading_ && world_.loaded();
    bool showGame = (inGame_ && world_.loaded()) || loadingView;
    if (showGame) {
        Camera cam = player_.camera();
        r.setCamera(cam);
        r.setFog(Color::hex(world_.level().fogHex), world_.level().fogStart, world_.level().fogEnd);
        r.setLightScale(world_.level().night ? 0.22f : 1.0f);   // mat_fullbright overrides inside the renderer
        // The key light direction: high sun by day, a steep cold moon by night. It drives
        // both the diffuse term and the projected shadow geometry, so shadows move with it.
        if (world_.level().night) r.setLightDir(Vec3(0.22f, 0.78f, 0.58f));
        else r.setLightDir(Vec3(0.44f, 0.74f, 0.51f));
        syncLights(0.0f, now_);
        r.setSky(world_.loaded() ? g_textureManager->get(world_.level().skyTex) : 0);
        r.beginFrame(sky);
        // Pass 0: world geometry, props, decals, particles and bullet impacts.
        r.beginPass(0);
        world_.render(r, *g_textureManager, *g_modelManager);
        if (survival_.active()) {
            // Survival opponents: a soldier model, standing or fallen when shot.
            const Model* sm = g_modelManager->load("models/soldier.emd");
            for (const auto& e : survival_.enemies()) {
                Mat4 m = glm::translate(glm::identity<Mat4>(), e.pos);
                m = glm::rotate(m, e.yaw, Vec3(0, 1, 0));
                m = glm::scale(m, Vec3(e.scale));
                if (!e.alive) m = glm::rotate(m, std::min(1.0f, e.deadT / 0.5f) * 1.45f, Vec3(1, 0, 0));
                if (sm) g_modelManager->draw(sm, m);
            }
        }
        renderSunShadows(r);
        // ground weapons: physical bodies. Position and orientation come from the rigid
        // body (they fall, tumble and settle on the floor); a weapon placed in the map with
        // no body yet keeps the old resting pose.
        const float gwCullDist = r.farDistance(std::max(world_.level().fogEnd, 120.0f) * 1.15f);
        for (auto& gw : groundWeapons_) {
            if (!gw.active) continue;
            const WeaponDef* d = weaponLib_.get(gw.weapon.defName);
            if (!d) continue;
            {
                Vec3 toCam = gw.weapon.pos - cam.pos;
                if (glm::dot(toCam, toCam) > gwCullDist * gwCullDist) continue;
                if (!r.sphereInFrame(gw.weapon.pos, 1.2f)) continue;
            }
            Mat4 m = glm::translate(glm::identity<Mat4>(), gw.weapon.pos + Vec3(0, 0.18f + std::sin(now_*2 + gw.bob)*0.02f, 0));
            m = glm::rotate(m, now_ * 0.4f + gw.bob, Vec3(0,1,0));
            if (gw.hasBody && g_physics) {
                // Sync the instance from its body (also used by the pickup prompt).
                const RigidBody* rb = g_physics->bodyById(gw.bodyId, 1);
                if (rb) {
                    gw.weapon.pos = rb->pos;
                    gw.weapon.orient = rb->orient;
                    gw.weapon.vel = rb->linVel;
                    gw.weapon.onGround = rb->grounded || rb->sleeping;
                    // The mesh is modelled with the barrel down -Z and the origin at the
                    // receiver, so the body's centre is the gun's centre of mass: draw it
                    // straight from the body transform.
                    m = rb->transform();
                }
            }
            const Model* model = g_modelManager->load(d->model);
            if (model) g_modelManager->draw(model, m);
            else r.drawBox(gw.weapon.pos + Vec3(0, 0.18f, 0), Vec3(0.12f, 0.14f, 0.55f), Color(0.25f,0.27f,0.30f));
        }
        // grenades (with a blinking red LED when the fuse is nearly out)
        for (auto& g : grenades_) {
            Color gc = g.flash ? Color(0.80f, 0.80f, 0.86f) : Color(0.26f, 0.32f, 0.22f);
            r.drawBox(g.pos, Vec3(0.09f), gc);
            r.drawBox(g.pos + Vec3(0, 0.075f, 0), Vec3(0.035f), Color(0.16f, 0.16f, 0.14f));
            if (g.fuse < 1.2f && std::fmod(now_, 0.28f) < 0.14f)
                r.drawBox(g.pos, Vec3(0.10f), Color(1.0f, 0.15f, 0.10f));
        }
        // fx_tracer: a short glowing streak behind every bullet in flight.
        if (fxTracers_ && g_ballistics) {
            for (const auto& pr : g_ballistics->projectiles()) {
                if (pr.kind != ProjectileKind::Bullet) continue;
                const Vec3 tail = pr.prevPos - glm::normalize(pr.vel + Vec3(1e-6f)) * 1.2f;
                r.drawLine(tail, pr.pos, Color(1.0f, 0.82f, 0.42f, 0.85f));
            }
        }
        particles_.renderDecals(r, cam, *g_textureManager);
        particles_.render3D(r, cam, *g_textureManager);
        r.flushPass(0);
        // Pass 1: the weapon view model always sits on top (own depth buffer). Previously it
        // shared the depth buffer with the particles, so a muzzle flash quad in front of the
        // camera covered the gun and made it "disappear".
        r.beginPass(1);
        if (!loadingView && viewModelVisible_)
            player_.renderViewModel(r, *g_modelManager, *g_textureManager, weaponLib_, float(r.width()) / float(r.height()));
        r.flushPass(1);
        r.endFrame();
        if (loadingView) {
            // Loading overlay: gradient + map name + progress bar over the live map view.
            menus_.renderLoading(r, *txt, now_);
            return;
        }
        // HUD + menus + console are all 2D quads: one batched stream (one upload, a handful
        // of draws) instead of one glBufferData + draw call per glyph.
        r.beginBatch2D();
        if (levelFreePlayer_) {
            // Scripted display level: the script's caption instead of the HUD.
            renderScriptOverlay(*txt, r);
        } else {
            hud_.render(r, *txt, *g_textureManager, player_, world_, weaponLib_, prompt_, now_);
        }
        if (survival_.active()) renderSurvivalHud(r, *txt, survival_, now_);
        particles_.render2D(r, *g_textureManager);
        if (survival_.active()) {
            renderSurvivalFade(r, survival_);
            renderSurvivalShop(r, *txt, survival_, weaponLib_, survival_.money());
        }
        if (showFps_ && !levelFreePlayer_) txt->drawRight(r, float(r.width()) - 14.0f, 6.0f, std::to_string(fps_) + " FPS", 14, Color(0.6f,0.9f,0.4f));
        if (showTime_ && !levelFreePlayer_) {
            int sec = int(now_);
            char tb[32];
            std::snprintf(tb, sizeof(tb), "%02d:%02d", sec / 60, sec % 60);
            txt->drawRight(r, float(r.width()) - 14.0f, 24.0f, std::string("T+") + tb, 13, Color(0.75f,0.85f,0.95f));
        }
        if (paused_) {
            // Freeze-frame: re-render the pause menu over the last game frame.
            menus_.renderPause(r, *g_textureManager, *txt, now_);
        }
        r.flushBatches2D();
    } else {
        Camera cam; cam.pos = Vec3(0, 1.7f, 10);
        r.setCamera(cam);
        r.setSky(0);
        r.beginFrame(Color(0.03f,0.04f,0.05f));
        r.endFrame();
        r.beginBatch2D();
        menus_.render(r, *g_textureManager, *txt, now_);
        r.flushBatches2D();
    }
    // Console overlay (full window or top strip). Styled transcript with source badges,
    // caret editing, mouse selection and scrollback live in Console::render().
    if (txt) {
        console_.attachText(txt);
        console_.wrapWidth = std::max(40, int(float(r.width()) / 8.2f));
        r.beginBatch2D();
        if (console_.fullOpen) console_.render(r, *txt);
        else if (console_.stripOpen) console_.renderStrip(r, *txt);
        r.flushBatches2D();
        if (!console_.fullOpen && !console_.stripOpen && console_.unreadAlerts > 0 && inGame_ && !levelFreePlayer_) {
            // Small badge hint: warnings/errors are hidden in the console.
            txt->draw(r, float(r.width()) - 200, 22, "ЖУРНАЛ: " + std::to_string(console_.unreadAlerts) + " ( ~ )",
                      11, Color(0.95f, 0.8f, 0.4f));
        }
    }
}

// Console key/mouse handling shared by both console modes.
void Game::handleConsoleInput(Input& input) {
    // Open/close toggle: bare ~ opens the full console; Shift+~ opens/closes the strip.
    if (input.pressed(Key::Grave)) {
        if (!console_.fullOpen && !console_.stripOpen) {
            console_.fullOpen = true;
            console_.stripOpen = false;
            console_.clearInput();
            console_.scrollBack = 0;
            console_.unreadAlerts = 0;
            if (g_window) g_window->setMouseCaptured(false);
            LOGC_I("console", "console opened");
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

    // Typed characters (WM_CHAR stream) are inserted at the caret. Backspace/Enter come
    // through WM_KEYDOWN edge-triggered below and are filtered out of the text stream.
    std::string typed = input.takeText();
    if (!typed.empty()) {
        std::string clean;
        for (char ch : typed) {
            if (ch == '`' || ch == '~') continue;
            if ((unsigned char)ch >= 32) clean += ch;
        }
        if (!clean.empty()) console_.insertText(clean);
    }
    bool ctrl = input.down(Key::Ctrl) || input.down(Key::CtrlLeft) || input.down(Key::CtrlRight);
    bool shift = input.down(Key::Shift);

    if (input.pressed(Key::Escape)) {
        console_.fullOpen = console_.stripOpen = false;
        console_.clearInput();
        console_.clearOutputSelection();
        if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
        return;
    }
    if (input.pressed(Key::Enter)) {
        std::string cmd = console_.input;
        console_.clearInput();
        console_.scrollBack = 0;
        console_.execute(cmd);
        if (console_.stripOpen) {
            console_.stripOpen = false;
            if (g_window) g_window->setMouseCaptured(inGame_ && !paused_);
        }
        return;
    }

    // --- clipboard / selection hotkeys
    if (ctrl && input.pressed(Key::A)) {
        console_.selectAll();
    }
    if (ctrl && input.pressed(Key::C)) {
        if (console_.copySelection()) {
            input.requestCopy(console_.clipboard);
            console_.copyNotice = true;
        }
    }
    if (ctrl && input.pressed(Key::X)) {
        if (console_.hasSelection()) {
            std::string s = console_.cutSelection();
            input.requestCopy(s);
        }
    }
    if (ctrl && input.pressed(Key::V)) input.requestPaste();
    if (ctrl && input.pressed(Key::Z)) {
        // Undo is not tracked; clear the current line instead (press Ctrl+Z again = last cmd).
    }

    // --- caret movement (UTF-8 safe). Shift extends the selection; Ctrl jumps by word.
    if (input.pressed(Key::Left))  { if (ctrl) console_.moveWord(-1, shift); else console_.moveCursor(-1, shift); }
    if (input.pressed(Key::Right)) { if (ctrl) console_.moveWord(1, shift);  else console_.moveCursor(1, shift); }
    if (input.pressed(Key::Home))  console_.moveHome(shift);
    if (input.pressed(Key::End))   console_.moveEnd(shift);
    if (input.pressed(Key::Delete)) console_.deleteForward();
    if (input.pressed(Key::Backspace)) console_.backspace();

    // --- history / completion
    if (input.pressed(Key::Up)) console_.historyUp();
    if (input.pressed(Key::Down)) console_.historyDown();
    if (input.pressed(Key::Tab)) console_.tabComplete();

    // --- scrollback
    if (input.pressed(Key::PageUp)) console_.scrollLines(console_.lay.visible > 0 ? console_.lay.visible - 1 : 10);
    if (input.pressed(Key::PageDown)) console_.scrollLines(-(console_.lay.visible > 0 ? console_.lay.visible - 1 : 10));
    float wheel = input.takeWheel();
    if (wheel != 0.0f) console_.mouseWheel(wheel);

    // --- mouse: click to place caret, drag to select (input and transcript).
    bool mouseUsed = false;
    if (console_.fullOpen) {
        float mx = input.mouseX(), my = input.mouseY();
        if (input.mousePressed(MouseBtn::Left)) {
            console_.mousePress(mx, my);
            mouseUsed = true;
        } else if (input.mouseDown(MouseBtn::Left) && (console_.draggingInput || console_.draggingOut)) {
            console_.mouseDrag(mx, my);
            mouseUsed = true;
        } else if (input.mouseDown(MouseBtn::Left) && console_.hitsInput(mx, my)) {
            // The press was consumed by the window (focus click / first click after capture):
            // keep the caret under the pointer while the button is held.
            console_.mousePress(mx, my);
            mouseUsed = true;
        } else if (!input.mouseDown(MouseBtn::Left) && (console_.draggingInput || console_.draggingOut)) {
            console_.mouseRelease();
        } else if (input.mousePressed(MouseBtn::Right)) {
            // Right click with something selected copies it; otherwise selects the word under
            // the cursor and copies it.
            if (console_.hasOutputSelection() || console_.hasSelection()) {
                if (console_.copySelection()) { input.requestCopy(console_.clipboard); console_.copyNotice = true; }
            } else if (console_.selectWordAtPoint(mx, my)) {
                if (console_.copySelection()) { input.requestCopy(console_.clipboard); console_.copyNotice = true; }
            }
            mouseUsed = true;
        }
    }
    if (mouseUsed) input.consumePresses();
}

void Game::handleInput(Input& input) {
    if (dedicated_) return;
    // in_developer: log the raw mouse look deltas before anything consumes them. The
    // mouse moves on almost every frame while the player plays, so writing a line per
    // event drowned the session log (thousands of DEBUG lines a second, an fflush each) and
    // grew the console mirror with it. Diagnostics keep the data but batch it: one line per
    // 250 ms with the accumulated travel and the number of events.
    if (inDev_) {
        float dx = input.peekMouseDX(), dy = input.peekMouseDY();
        if (std::abs(dx) > 0.0f || std::abs(dy) > 0.0f) {
            mouseLogX_ += dx; mouseLogY_ += dy; mouseLogN_++;
        }
        mouseLogT_ -= 1.0f / 60.0f;
        if (mouseLogT_ <= 0.0f) {
            mouseLogT_ = 0.25f;
            if (mouseLogN_ > 0) {
                LOGD_C("input", "mouse dx=" + std::to_string(mouseLogX_) + " dy=" + std::to_string(mouseLogY_) +
                                " events=" + std::to_string(mouseLogN_));
                mouseLogX_ = mouseLogY_ = 0.0f; mouseLogN_ = 0;
            }
        }
    }
    // The console swallows all game input while it is open (movement, fire, menu keys).
    handleConsoleInput(input);
    if (console_.fullOpen || console_.stripOpen) return;

    if (!inGame_) {
        // F2 opens the settings screen from anywhere in the menus (splash, mode lists).
        if (input.pressed(Key::F2) && !menus_.settingsOpen()) menus_.openSettings(*this);
        menus_.update(input, *this);
        return;
    }
    if (paused_) {
        if (input.pressed(Key::F2) && !menus_.settingsOpen()) menus_.openSettings(*this);
        menus_.update(input, *this);
        return;
    }

    if (survival_.shopOpen()) {
        static const Key shopKeys[] = {Key::Up, Key::Down, Key::Enter, Key::Escape, Key::Backspace};
        for (Key k : shopKeys) if (input.pressed(k)) handleShopKey(k);
        return;
    }
    if (input.pressed(Key::Escape)) {
        // A scripted display level (snd_test) cannot be paused meaningfully: Esc leaves it
        // for the menu it was started from.
        if (levelFreePlayer_) leaveToMenu();
        else setPaused(true);
        return;
    }
    if (levelFreePlayer_) return;    // no F3 FPS counter / mouse capture juggling while it runs
    if (input.pressed(Key::F3)) showFps_ = !showFps_;
    if (g_window && !g_window->mouseCaptured()) {
        if (input.mousePressed(MouseBtn::Left)) g_window->setMouseCaptured(true);
    }
}

} // namespace enc
