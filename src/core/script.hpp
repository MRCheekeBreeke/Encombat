#pragma once
#include "common.hpp"

namespace enc {

// Lua scripting bridge. Scripts live in data/scripts/*.lua and can register
// console commands, hooks and weapon/attachment definitions.  Level logic lives inside the
// map file itself (`.elvl` v6 embeds Lua): the game installs the callbacks below in
// Game::init, and map scripts drive the engine through them (3D audio, captions, the
// player, the night vision, leaving the level).  No game logic is compiled into the exe.
class Script {
public:
    // Engine services a map script can call.  Everything a level needs at runtime goes
    // through these pointers so script.cpp stays free of Game/AudioEngine headers.
    struct LevelApi {
        // --- audio (3D mixer) ---
        void (*playAt)(const std::string& sound, float gain, float pitch, float x, float y, float z, bool loop) = nullptr;
        int  (*playAtVel)(const std::string& sound, float gain, float pitch, float x, float y, float z,
                          float vx, float vy, float vz, bool loop) = nullptr;
        void (*updateVoice)(int id, float x, float y, float z, float vx, float vy, float vz) = nullptr;
        void (*stopVoice)(int id) = nullptr;
        float (*soundDuration)(const std::string& sound) = nullptr;
        void (*play2D)(const std::string& sound, float gain, float pitch, bool loop) = nullptr;
        // --- runtime DSP chains (audio.hpp / dsp.hpp): target = "master" | "global" |
        // "voice:<id>" | "sound:<name>", value = preset name or chain spec.  A level script
        // can build any chain it wants while the level runs; sound rules and voice chains
        // are dropped when the level unloads.
        bool (*dspSet)(const std::string& target, const std::string& presetOrSpec, std::string* err) = nullptr;
        bool (*dspClear)(const std::string& target) = nullptr;
        std::string (*dspDescribe)(const std::string& target) = nullptr;
        std::string (*dspPresetList)() = nullptr;
        std::string (*dspTypeList)() = nullptr;
        std::string (*dspPresetHelp)(const std::string& preset) = nullptr;
        void (*dspReset)() = nullptr;
        // --- listener / player ---
        void (*getListener)(float* pos3, float* yaw, float* pitch) = nullptr;   // camera eye + angles
        void (*getPlayerPos)(float* out3) = nullptr;                             // feet position
        void (*setPlayerPos)(float x, float y, float z) = nullptr;               // hard place (feet)
        void (*freezePlayer)(bool on) = nullptr;                                 // hold the listener still
        // --- presentation ---
        void (*setCaption)(const std::string& text) = nullptr;     // big centre caption ("" hides)
        void (*setCaptionSub)(const std::string& text) = nullptr;  // small line under the caption
        void (*setHudVisible)(bool on) = nullptr;
        void (*setViewModelVisible)(bool on) = nullptr;
        void (*setNightVision)(bool on) = nullptr;
        void (*setDamageFlash)(float v) = nullptr;
        void (*setAmbience)(const std::string& sound) = nullptr;   // "" = no ambience bed
        void (*leaveLevel)() = nullptr;                            // return to the menu
        // --- logging ---
        void (*log)(const std::string& msg) = nullptr;
    };
    void setLevelApi(const LevelApi& api) { api_ = api; }
    const LevelApi& levelApi() const { return api_; }
    bool init(const std::string& dataDir, const std::string& assetsDir = "");
    bool runFile(const std::string& path);
    bool runString(const std::string& code);
    std::string evalToResult(const std::string& code);
    void callHook(const std::string& name, const std::vector<std::string>& args = {});
    // Number-argument hooks (on_level_tick(dt), ...): the generic callHook only passes strings.
    bool hasHook(const std::string& name) const;
    void callHookNum(const std::string& name, double arg);
    std::vector<std::string> hookNames() const;
    // Hook stack management for map scripts: a map runs its embedded Lua chunks on top of
    // the global scripts, and leaving the map drops every hook those chunks registered so
    // one level's logic can never leak into the next.
    void addHookRef(const std::string& name, int ref);
    int hookMark() const;
    void dropHooksFrom(int mark);
    int hookCount() const { return int(hookList.size()); }

    // registry filled by scripts
    std::map<std::string, std::string> weaponDefs;   // name -> json-ish def string
    std::map<std::string, std::string> attachDefs;   // name -> def string
    std::map<std::string, std::string> hooks;        // hook name -> description (lua source)
    std::map<std::string, int> hookRefs;             // hook name -> luaL_ref function reference

    void* luaState() const { return L_; }
private:
    void installLevelApi();
    std::vector<std::pair<std::string, int>> hookList;   // every handler in registration order
    void* L_ = nullptr;
    LevelApi api_;
};

} // namespace enc
