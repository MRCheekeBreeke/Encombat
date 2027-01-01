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
    bool init(const std::string& dataDir, bool dedicated = false, bool softwareRenderer = false);
    void shutdown();
    void tick(float dt);
    void render();
    void handleInput(Input& input);

    bool startMap(const std::string& name);
    void showMenu(MenuScreen s);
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
    // Scripted 3D-sound test (`snd_test`): active flag, the cue that is sounding right
    // now (index into the 18 directions, 19 = closing line, -1 = none) and its caption.
    bool soundTest() const { return soundTest_; }
    int soundTestCue() const { return soundTestSlot_; }
    int soundTestPhase() const { return soundTestPhase_; }
    const std::string& soundTestLabel() const { return soundTestLabel_; }
    int soundTestOrbitVoice() const { return soundTestOrbitVoice_; }
    float soundTestTime() const { return soundTestTime_; }
    float soundTestOrbitStart() const { return soundTestOrbitAt_; }
    float soundTestOrbitLength() const { return soundTestOrbitDur_; }
    float soundTestEndTime() const { return soundTestEndAt_; }
    size_t soundTestCueCount() const { return soundTestCues_.size(); }
    const Vec3& soundTestSource() const { return soundTestSource_; }
    const Vec3& soundTestSourceVel() const { return soundTestSourceVel_; }
    bool soundTestSourceVisible() const { return soundTestSourceVisible_; }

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
    bool paused_ = false;
    float pauseShownAt_ = 0.0f;
    float occTimer_ = 0.0f;
    std::vector<int> rocketVoices_;      // rocket-loop voice ids kept alive this frame
    // ---- scripted 3D-sound test level (`snd_test`) ---------------------------------------
    // The level is a plain closed room; the engine drives everything: the player cannot
    // move, carries no weapon and sees no HUD.  A fixed timeline plays 18 spoken directions
    // around the listener, then an orbiting loop source (pan sweep + Doppler) and the
    // closing phrase, and finally leaves the level for the menu it was started from.
    struct SoundTestCue {
        std::string label;   // on-screen caption (matches the spoken direction)
        std::string sound;   // .ews asset
        Vec3 dir;            // unit direction listener -> source, listener space (x right, y up, z forward)
        Vec3 offset;         // source offset from the listener's eye, metres (listener space)
    };
    bool soundTest_ = false;            // the current level is the sound test
    int soundTestPhase_ = 0;            // 0 directions, 1 orbit, 2 closing line, 3 finished
    int soundTestSlot_ = -1;            // -1 = none yet, 0..17 = direction, 18 = orbit, 19 = closing
    int soundTestOrbitVoice_ = 0;       // handle of the orbiting loop voice (0 = none)
    float soundTestTime_ = 0.0f;        // seconds since the level started playing
    std::string soundTestLabel_;        // caption currently on screen ("", then cue labels)
    std::vector<SoundTestCue> soundTestCues_;
    std::vector<float> soundTestAt_;    // start time of each direction cue (s)
    float soundTestOrbitAt_ = 0.0f, soundTestOrbitDur_ = 10.0f;
    float soundTestClosingAt_ = 0.0f, soundTestEndAt_ = 0.0f;
    Vec3 soundTestSource_{0}, soundTestSourceVel_{0};   // world pos / velocity of the source
    bool soundTestSourceVisible_ = false;
    void soundTestReset(const std::string& map);
    void soundTestUpdate(float dt);
    void renderSoundTestOverlay(class Text& txt, class Renderer& r);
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
    std::string ambSound_;
    float ambTimer_ = 4.0f;
    void updatePickup();
    void interactPickup();
    bool traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const;
};

} // namespace enc
