#pragma once
#include "common.hpp"
#include "console.hpp"
#include "script.hpp"
#include "world.hpp"
#include "player.hpp"
#include "lights.hpp"
#include "weapons.hpp"
#include "particles.hpp"
#include "hud.hpp"
#include "menus.hpp"
#include "survival.hpp"
#include "net.hpp"
#include "audio.hpp"
#include "log.hpp"
#include <cstdio>

namespace enc {

// A weapon lying in the world. It is a first-class physical object (rigid body) rather
// than a floating pickup: switching weapons or picking up a different gun drops the old one
// and it tumbles, slides and settles on the ground. `bodyId`/`ownerId` link it to its
// RigidBody in the physics world (ownerKind 1 = ground weapon).
struct GroundWeapon {
    WeaponInstance weapon;
    bool active = true;
    float bob = 0;
    uint32_t bodyId = 0;     // ownerId of the linked RigidBody (0 = not spawnable yet)
    bool hasBody = false;
};

class Game {
public:
    // What the listener currently stands in (0 open, 1 corridor, 2 room, 3 hall), the
    // open-air leak (0..1) and its direction (pan -1..1): the result of the environment
    // probe that drives the room reverb and the ambience leak.
    struct EnvReport {
        int zone = 0;
        float wet = 0.0f;
        float leak = 1.0f;
        float leakPan = 0.0f;
        float ceiling = -1.0f;        // meters above the listener's eyes (-1 = open sky)
        float openFrac = 1.0f;        // fraction of the 8 horizontal probes that are open
        float depth = 0.0f;           // average distance to the walls (m, 0 = open)
    };
    bool init(const std::string& dataDir, bool dedicated = false, bool softwareRenderer = false, bool readOnlyConfig = false);
    void shutdown();
    void tick(float dt);
    void render();
    void handleInput(Input& input);

    bool startMap(const std::string& name);
    void showMenu(MenuScreen s);
    // ---- Settings (the menu screen writes cvars through these) -------------------------
    // setSetting() writes the console cvar (so it takes effect right away through
    // applyCvars()) and remembers a non-default value in config.ini under [cvars], so the
    // choice survives a restart. toggleSetting()/nudgeSetting()/setSettingFraction() are
    // the switch / slider-step / slider-click helpers the settings screen uses.
    bool setSetting(const std::string& cvar, const std::string& value);
    bool toggleSetting(const std::string& cvar);
    bool nudgeSetting(const std::string& cvar, float dir);
    bool setSettingFraction(const std::string& cvar, float frac);
    bool resetSetting(const std::string& cvar);
    void persistCvar(const std::string& cvar);
    // Leave the current map: unload the world, clear physics/particles/weapons and stop the
    // gameplay audio bed, then show the menu the level was launched from (SpecOps /
    // Campaign / Multiplayer) with its music bed.
    void leaveToMenu();
    // True while a map load is in flight (the loading screen is showing).
    bool loading() const { return loading_; }
    float loadProgress() const { return loadProgress_; }
    // Jump straight to a map, drawing the loading screen while the world is prepared.
    // `seconds` > 0 shows the loading screen for that long before the world is swapped in
    // (0 loads immediately: tests and console commands).
    void requestMap(const std::string& name, float seconds = 0.6f);
    // Start the Special Operations survival mode: the town map in survival mode. The mode
    // is remembered in gameMode_ so the rest of the game (HUD, scripts, tests) can tell.
    void startSurvival(const std::string& map = "arab_town");
    const SurvivalMode& survivalMode() const { return survival_; }
    bool survivalRun() const { return survival_.active(); }
    // Game mode of the current/next level (SpecOps plate: survival / ops / zombies).
    GameMode gameMode() const { return gameMode_; }
    void setGameMode(GameMode m) { gameMode_ = m; }
    bool survival() const { return gameMode_ == GameMode::Survival && inGame_; }
    // Which mode submenu the current (or next) level was launched from; leaving a map to
    // the menu returns there instead of the splash screen.
    void setReturnScreen(MenuScreen s) { returnScreen_ = s; }
    MenuScreen returnScreen() const { return returnScreen_; }
    void setPaused(bool p);
    bool paused() const { return paused_; }
    void onWindowResize(int w, int h);
    const std::string& dataDir() const { return dataDir_; }
    void requestQuit() { quit_ = true; }
    bool wantsQuit() const { return quit_; }
    bool hasPlayed() const { return hasPlayed_; }
    bool inGame() const { return inGame_; }
    bool dedicated() const { return dedicated_; }
    // ---- map scripts (`.elvl` v6 embedded Lua) --------------------------------------------
    // A map's logic lives in the map file: beginPlay() runs the scripts of every layer
    // (base first, overlays after), and the hooks on_level_start / on_level_tick(dt) /
    // on_level_end drive them.  `scriptedLevel()` is true when the loaded map brought
    // scripts that took over the frame (snd_test: no weapon kit, no HUD, no walking).
    bool scriptedLevel() const { return mapScripted_; }
    bool levelWantsFreePlayer() const { return levelFreePlayer_; }   // script drives the camera
    const std::string& caption() const { return caption_; }
    const std::string& captionSub() const { return captionSub_; }
    bool viewModelVisible() const { return viewModelVisible_; }
    int mapScriptCount() const { return int(world_.level().scripts.size()); }
    Script& script() { return script_; }
    // Query a map-script Lua global/table for tests: runs `expr` and parses the numeric
    // values it returns (used to inspect the sound-test state: snd_state()).
    std::vector<float> mapScriptNumbers(const std::string& expr);

    LightSystem& lights() { return lights_; }
    void setFlashlight(bool on, bool shadow = false) { flashlightOn_ = on; flashlightShadow_ = shadow; }
    bool flashlightOn() const { return flashlightOn_; }
    Renderer& renderer();
    ParticleSystem& particles() { return particles_; }
    HUD& hud() { return hud_; }
    AudioEngine& audio() { return audio_; }
    bool fullscreenSetting() const { return settings_.fullscreen; }
    float sensitivitySetting() const { return settings_.sensitivity; }
    bool debugInput() const { return inDev_; }
    bool tracersEnabled() const { return fxTracers_; }
    int netRate() const { return netRate_; }
    NetServer& server() { return server_; }
    // Demo recording / playback (rec / demo_list / demo_play / demo_stop): the player's
    // pose is sampled at 30 Hz into data/demos/<name>.edm and can be replayed as a ghost
    // camera path over the same level.
    bool recording() const { return recActive_; }
    const std::string& recordingPath() const { return recPath_; }
    int recordedFrames() const { return recFrames_; }
    bool demoPlaying() const { return demoPlaying_; }
    const std::string& demoName() const { return demoName_; }
    int demoFrameCount() const { return int(demoFrames_.size()); }
    bool startRecording(const std::string& name = "");
    bool stopRecording();
    bool startDemoPlayback(const std::string& name);
    void stopDemoPlayback();
    std::vector<std::string> listDemos() const;
    Console& console() { return console_; }
    World& world() { return world_; }
    Player& player() { return player_; }
    WeaponLibrary& weapons() { return weaponLib_; }
    Menus& menus() { return menus_; }
    std::vector<GroundWeapon>& groundWeapons() { return groundWeapons_; }
    std::vector<Grenade>& grenades() { return grenades_; }
    // Drops a weapon into the world as a physical body (used on weapon switch and when
    // swapping a picked-up gun for the one in hand). Returns the new ground entry's index.
    size_t dropWeapon(const WeaponInstance& w, const Vec3& pos, const Vec3& vel);
    // Gives `w` to the player and makes sure whatever it displaces ends up on the ground
    // instead of vanishing.
    void giveWeaponDropping(const WeaponInstance& w, int slot = -1);
    // dynamic=true for weapons dropped in play (they fall and tumble); false for weapons the
    // map placed on stands — those are STATIC bodies (the two-type rule: physical/static),
    // so they stay displayed where authored.
    void spawnGroundWeaponBody(GroundWeapon& gw, bool dynamic = true);
    // Key 1/2: put the gun in hand on the floor (as a physics body), then swap to the other
    // slot — or pick up the other slot fresh. One gun in hand at a time: swapping leaves
    // the previous one lying where it fell instead of it vanishing into a second slot.
    void dropAndSwitchWeapon();
    void registerCommands();
    void applyCvars();
    // Dedicated server: log to its own session file (default data/server.log instead of
    // the client's data/encombat.log). Must be called before init().
    void setLogPath(const std::string& p) { serverLogPath_ = p; }
    // Periodic server status line (uptime, map, clients) for server.log.
    void logServerStatus();

private:
    std::string dataDir_;
    bool dedicated_ = false, quit_ = false, inGame_ = false, hasPlayed_ = false;
    float now_ = 0;
    int fpsFrames_ = 0;
    float fpsAccum_ = 0;
    int fps_ = 0;

    Console console_;
    Script script_;
    World world_;
    Player player_;
    WeaponLibrary weaponLib_;
    ParticleSystem particles_;
    LightSystem lights_;                 // map lamps + dynamic flashes (muzzle, blasts)
    float lightTime_ = 0.0f;
    float blinker_ = 0.0f;               // signal/tower beacon blink timer
    bool flashlightOn_ = false, flashlightShadow_ = false;
    bool sunShadow_ = true;             // r_shadows: projected sun shadows
    std::vector<int> litSel_;             // scratch for LightSystem::select
    std::vector<Vec4> lightPos_;            // scratch: uploaded point-light positions
    std::vector<Vec3> lightCol_;
    void spawnMapLights();              // scan map decos for lamp heads (once per load)
    void syncLights(float dt, float now); // update + upload nearest lights
    void renderSunShadows(Renderer& r);   // real projected shadows from the key light
    HUD hud_;
    Menus menus_;
    AudioEngine audio_;
    NetServer server_;
    NetClient client_;
    std::vector<GroundWeapon> groundWeapons_;
    std::vector<Grenade> grenades_;
    std::string prompt_;
    bool noclip_ = false, god_ = false, showFps_ = false, nightVisionReady_ = false;
    // Loading screen state. `pendingMap_` is the level being prepared, `loadSteps_` the
    // number of progress frames still to show before the level actually loads.
    bool loading_ = false;
    std::string pendingMap_;
    float loadRemain_ = 0.0f, loadTotal_ = 1.0f;
    float loadProgress_ = 0.0f;
    void finishMapLoad();
    void beginPlay(const std::string& name);
    void endMapSession();
    bool wasInGameQuiet() const;
    MenuScreen returnScreen_ = MenuScreen::Splash;   // which mode menu started the current level
    GameMode gameMode_ = GameMode::Ops;              // mode of the current/next level
    bool paused_ = false;
    float pauseShownAt_ = 0.0f;
    float occTimer_ = 0.0f;
    float envTimer_ = 0.0f;
    EnvReport envReport_;
    std::vector<int> rocketVoices_;      // rocket-loop voice ids kept alive this frame
    // ---- map scripts ---------------------------------------------------------------------
    bool mapScripted_ = false;          // the loaded map runs display-mode scripts
    bool levelFreePlayer_ = false;      // scripts hold the listener / drive the camera
    bool hudVisible_ = true;            // cl_hud + whatever the map script asked for
    bool deferLeave_ = false;           // script called leave_level(): leave after the tick
    std::string caption_, captionSub_;  // centre captions drawn instead of a HUD panel
    bool viewModelVisible_ = true;      // scripts may hide the first-person weapon
    int hookMark_ = 0;                  // hook stack depth before the map's scripts ran
    void installScriptApi();
    void runMapScripts();
    void renderScriptOverlay(class Text& txt, class Renderer& r);
    // Persisted settings (also editable from the pause menu / console).
    struct Settings {
        float sensitivity = 1.0f;
        bool fullscreen = false;
    } settings_;
    std::string configPath_;
    std::string serverLogPath_;
    float statusTimer_ = 0.0f;
    // cvar-driven runtime state (see applyCvars()): time overlay, ambient toggle and the
    // fx tuning knobs used by explosions / muzzle flashes.
    bool showTime_ = false;
    bool ambOn_ = true;
    float fxExplosionScale_ = 1.0f;
    float fxMuzzleLight_ = 1.0f;
    bool fxTracers_ = true;              // fx_tracer
    bool inDev_ = true;                  // in_developer
    // Batched mouse diagnostics (in_developer): accumulated delta, event count and timer.
    float mouseLogX_ = 0.0f, mouseLogY_ = 0.0f, mouseLogT_ = 0.25f;
    int mouseLogN_ = 0;
    int netRate_ = 30;                   // net_rate (server state broadcast Hz)
    float netTimer_ = 0.0f;
    // ---- demo record / playback state ----
    struct DemoFrame { float t = 0; Vec3 pos{0}; float yaw = 0, pitch = 0; int stance = 0, slot = 0; };
    bool recActive_ = false;
    FILE* recFile_ = nullptr;
    std::string recPath_;
    float recTimer_ = 0.0f;
    float recStart_ = 0.0f;
    int recFrames_ = 0;
    bool demoPlaying_ = false;
    std::string demoName_;
    std::vector<DemoFrame> demoFrames_;
    size_t demoIdx_ = 0;
    float demoClock_ = 0.0f;
    std::string demoDir() const;
    void writeDemoFrame();
    bool loadDemo(const std::string& name, std::string& mapOut);
    void applyDemoPose(const DemoFrame& f);
    void updateDemoPlayback(float dt);
    void saveSettings();
    // Writes the active DSP chains into config.ini ([audio] dsp_master / dsp_global /
    // dsp_sound.<name>) so a chain built in the console or by a level script survives a
    // restart.  Called after every chain change.
    void persistDsp();
    void applyWindowSettings();
    void handleConsoleInput(Input& input);
    void updateConsoleFromLog(enc::Log::Level lvl, const std::string& line);
    Input dummyInput_;
public:
    // Active input source (real window input, or the synthetic one in headless tests)
    Input& input();

    void spawnGroundWeapons();
    void updateGrenades(float dt);
    void onExplosion(const Vec3& pos, float radius, float damage, bool flash, int ownerId);
    void onBulletImpact(const Vec3& pos, const Vec3& normal, int material, int ownerId, bool heavy);
    // Ambient sound bed (wind/city/forest) chosen by the level; restarted when the map changes.
    void updateAmbience(float dt);
    // Environment acoustics (snd_env): probes the level around the listener (ceiling, open
    // directions, door leaks) and hands the result to the audio engine, ~10 Hz.
    void updateEnvironment(float dt);
    // What the listener currently stands in (0 open, 1 corridor, 2 room, 3 hall) and the
    // open-air leak (0..1) + its direction (pan -1..1).  Exposed for console/tests.
    EnvReport environmentReport() const { return envReport_; }
    std::string environmentLine() const;
    std::string ambSound_;
    float ambTimer_ = 4.0f;
    // Automated runs (the headless test suite, benchmarks) must neither rewrite nor read
    // back the user's config.ini: DSP commands call persistDsp()/saveSettings(), so a test
    // run would otherwise mutate the local configuration AND depend on whatever chains the
    // developer had saved there.  true for the player, false for Game::init(..., readOnlyConfig=true).
    bool persistConfig_ = true;
    void updatePickup();
    void handleSurvivalShot();
    void handleShopKey(Key k);
    void buyWeapon(const std::string& name);
    SurvivalMode survival_;
    bool survivalPending_ = false;      // the next beginPlay is a survival run
    int survivalLastWave_ = 0;
    void interactPickup();
    bool traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const;
};

} // namespace enc
