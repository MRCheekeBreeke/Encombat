#include "script.hpp"
#include "log.hpp"
#include "console.hpp"
#include "globals.hpp"
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <filesystem>
#include <cmath>

namespace enc {
namespace fs = std::filesystem;

// NOTE: g_script and g_console are the shared pointers from globals.hpp (set by Game::init
// before Script::init), so `register_command` from Lua reaches the real console and hooks
// land on the live Script instance.

static int lua_print(lua_State* L) {
    int n = lua_gettop(L);
    std::string s;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) s += " ";
        const char* t = lua_tostring(L, i);
        if (t) s += t;
    }
    LOGI_C("script", "[lua] " + s);
    return 0;
}

static int lua_register_command(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* help = luaL_optstring(L, 3, "");
    if (!lua_isfunction(L, 2)) return luaL_error(L, "command handler must be a function");
    lua_settop(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (g_console && name) {
        g_console->registerCommand(name, [ref, L](const std::vector<std::string>& args) -> std::string {
            int top = lua_gettop(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            for (auto& a : args) lua_pushstring(L, a.c_str());
            if (lua_pcall(L, (int)args.size(), 1, 0) != LUA_OK) {
                std::string err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "lua error";
                lua_settop(L, top);
                return err;
            }
            std::string out = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
            lua_settop(L, top);
            return out;
        }, help);
    }
    return 0;
}

// hook(name, fn|source): every handler registered for a hook name runs; level overlays
// can add their own handlers without replacing the base map's.
static int lua_hook(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!g_script || !name) return 0;
    if (lua_isfunction(L, 2)) {
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        g_script->hookRefs[name] = ref;
        g_script->hooks[name] = "<lua function>";
        g_script->addHookRef(name, ref);
    } else if (lua_isstring(L, 2)) {
        const char* code = lua_tostring(L, 2);
        if (luaL_loadstring(L, code) == LUA_OK) {
            int ref = luaL_ref(L, LUA_REGISTRYINDEX);
            g_script->hookRefs[name] = ref;
            g_script->hooks[name] = code;
            g_script->addHookRef(name, ref);
        } else {
            lua_pop(L, 1);
        }
    }
    return 0;
}

static int lua_define_weapon(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* def = luaL_checkstring(L, 2);
    if (g_script && name && def) g_script->weaponDefs[name] = def;
    return 0;
}

static int lua_define_attach(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* def = luaL_checkstring(L, 2);
    if (g_script && name && def) g_script->attachDefs[name] = def;
    return 0;
}

// ---- level script API: the engine services a map script (`.elvl` embedded Lua) can call ---
static const Script::LevelApi& api() { return g_script->levelApi(); }

static int lua_level_play_at(lua_State* L) {
    const char* snd = luaL_checkstring(L, 1);
    float gain = float(luaL_optnumber(L, 2, 1.0));
    float pitch = float(luaL_optnumber(L, 3, 1.0));
    float x = float(luaL_checknumber(L, 4));
    float y = float(luaL_checknumber(L, 5));
    float z = float(luaL_checknumber(L, 6));
    bool loop = lua_toboolean(L, 7) != 0;
    if (api().playAt) api().playAt(snd, gain, pitch, x, y, z, loop);
    return 0;
}
static int lua_level_play_at_vel(lua_State* L) {
    const char* snd = luaL_checkstring(L, 1);
    float gain = float(luaL_optnumber(L, 2, 1.0));
    float pitch = float(luaL_optnumber(L, 3, 1.0));
    float x = float(luaL_checknumber(L, 4));
    float y = float(luaL_checknumber(L, 5));
    float z = float(luaL_checknumber(L, 6));
    float vx = float(luaL_optnumber(L, 7, 0.0));
    float vy = float(luaL_optnumber(L, 8, 0.0));
    float vz = float(luaL_optnumber(L, 9, 0.0));
    bool loop = lua_toboolean(L, 10) != 0;
    int id = api().playAtVel ? api().playAtVel(snd, gain, pitch, x, y, z, vx, vy, vz, loop) : 0;
    lua_pushinteger(L, id);
    return 1;
}
static int lua_level_update_voice(lua_State* L) {
    int id = int(luaL_checkinteger(L, 1));
    float x = float(luaL_checknumber(L, 2)), y = float(luaL_checknumber(L, 3)), z = float(luaL_checknumber(L, 4));
    float vx = float(luaL_optnumber(L, 5, 0.0)), vy = float(luaL_optnumber(L, 6, 0.0)), vz = float(luaL_optnumber(L, 7, 0.0));
    if (api().updateVoice) api().updateVoice(id, x, y, z, vx, vy, vz);
    return 0;
}
static int lua_level_stop_voice(lua_State* L) {
    int id = int(luaL_checkinteger(L, 1));
    if (api().stopVoice) api().stopVoice(id);
    return 0;
}
static int lua_level_sound_duration(lua_State* L) {
    const char* snd = luaL_checkstring(L, 1);
    lua_pushnumber(L, api().soundDuration ? double(api().soundDuration(snd)) : 0.0);
    return 1;
}
static int lua_level_play_2d(lua_State* L) {
    const char* snd = luaL_checkstring(L, 1);
    float gain = float(luaL_optnumber(L, 2, 1.0));
    float pitch = float(luaL_optnumber(L, 3, 1.0));
    bool loop = lua_toboolean(L, 4) != 0;
    if (api().play2D) api().play2D(snd, gain, pitch, loop);
    return 0;
}
static int lua_level_dsp_set(lua_State* L) {
    const char* target = luaL_checkstring(L, 1);
    const char* spec = luaL_optstring(L, 2, "");
    std::string err;
    bool ok = api().dspSet ? api().dspSet(target, spec, &err) : false;
    lua_pushboolean(L, ok ? 1 : 0);
    if (!ok) lua_pushstring(L, api().dspSet ? err.c_str() : "no dsp api"); else lua_pushnil(L);
    return 2;
}
static int lua_level_dsp_clear(lua_State* L) {
    const char* target = luaL_optstring(L, 1, "all");
    bool ok = api().dspClear ? api().dspClear(target) : false;
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}
static int lua_level_dsp_describe(lua_State* L) {
    const char* target = luaL_optstring(L, 1, "master");
    std::string d = api().dspDescribe ? api().dspDescribe(target) : std::string();
    lua_pushstring(L, d.c_str());
    return 1;
}
static int lua_level_dsp_presets(lua_State* L) {
    std::string d = api().dspPresetList ? api().dspPresetList() : std::string();
    lua_pushstring(L, d.c_str());
    return 1;
}
static int lua_level_dsp_types(lua_State* L) {
    std::string d = api().dspTypeList ? api().dspTypeList() : std::string();
    lua_pushstring(L, d.c_str());
    return 1;
}
static int lua_level_dsp_preset_help(lua_State* L) {
    const char* p = luaL_checkstring(L, 1);
    std::string d = api().dspPresetHelp ? api().dspPresetHelp(p) : std::string();
    lua_pushstring(L, d.c_str());
    return 1;
}
static int lua_level_dsp_reset(lua_State* L) {
    if (api().dspReset) api().dspReset();
    return 0;
}
static int lua_level_listener(lua_State* L) {
    float p[3] = {0, 0, 0}, yaw = 0, pitch = 0;
    if (api().getListener) api().getListener(p, &yaw, &pitch);
    lua_pushnumber(L, p[0]); lua_pushnumber(L, p[1]); lua_pushnumber(L, p[2]);
    lua_pushnumber(L, yaw); lua_pushnumber(L, pitch);
    return 5;
}
static int lua_level_player_pos(lua_State* L) {
    float p[3] = {0, 0, 0};
    if (api().getPlayerPos) api().getPlayerPos(p);
    lua_pushnumber(L, p[0]); lua_pushnumber(L, p[1]); lua_pushnumber(L, p[2]);
    return 3;
}
static int lua_level_set_player_pos(lua_State* L) {
    if (api().setPlayerPos)
        api().setPlayerPos(float(luaL_checknumber(L, 1)), float(luaL_checknumber(L, 2)), float(luaL_checknumber(L, 3)));
    return 0;
}
static int lua_level_freeze_player(lua_State* L) {
    if (api().freezePlayer) api().freezePlayer(lua_toboolean(L, 1) != 0);
    return 0;
}
static int lua_level_set_caption(lua_State* L) {
    if (api().setCaption) api().setCaption(luaL_optstring(L, 1, ""));
    return 0;
}
static int lua_level_set_caption_sub(lua_State* L) {
    if (api().setCaptionSub) api().setCaptionSub(luaL_optstring(L, 1, ""));
    return 0;
}
static int lua_level_set_hud_visible(lua_State* L) {
    if (api().setHudVisible) api().setHudVisible(lua_toboolean(L, 1) != 0);
    return 0;
}
static int lua_level_set_viewmodel_visible(lua_State* L) {
    if (api().setViewModelVisible) api().setViewModelVisible(lua_toboolean(L, 1) != 0);
    return 0;
}
static int lua_level_set_night_vision(lua_State* L) {
    if (api().setNightVision) api().setNightVision(lua_toboolean(L, 1) != 0);
    return 0;
}
static int lua_level_set_damage_flash(lua_State* L) {
    if (api().setDamageFlash) api().setDamageFlash(float(luaL_optnumber(L, 1, 0.0)));
    return 0;
}
static int lua_level_set_ambience(lua_State* L) {
    if (api().setAmbience) api().setAmbience(luaL_optstring(L, 1, ""));
    return 0;
}
static int lua_level_leave(lua_State* L) {
    if (api().leaveLevel) api().leaveLevel();
    return 0;
}
static int lua_level_log(lua_State* L) {
    int n = lua_gettop(L);
    std::string s;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) s += " ";
        const char* t = lua_tostring(L, i);
        if (t) s += t;
    }
    if (api().log) api().log(s); else LOGI_C("script", "[lua] " + s);
    return 0;
}
// math helpers that map scripts use (kept here so the level chunk needs no libraries)
static int lua_level_sin(lua_State* L) { lua_pushnumber(L, std::sin(luaL_checknumber(L, 1))); return 1; }
static int lua_level_cos(lua_State* L) { lua_pushnumber(L, std::cos(luaL_checknumber(L, 1))); return 1; }
static int lua_level_sqrt(lua_State* L) { lua_pushnumber(L, std::sqrt(luaL_checknumber(L, 1))); return 1; }

void Script::installLevelApi() {
    lua_State* L = (lua_State*)L_;
    if (!L) return;
    struct Fn { const char* name; lua_CFunction fn; };
    static const Fn fns[] = {
        {"play_at", lua_level_play_at},
        {"play_at_vel", lua_level_play_at_vel},
        {"update_voice", lua_level_update_voice},
        {"stop_voice", lua_level_stop_voice},
        {"sound_duration", lua_level_sound_duration},
        {"play_2d", lua_level_play_2d},
        {"dsp_set", lua_level_dsp_set},
        {"dsp_clear", lua_level_dsp_clear},
        {"dsp_describe", lua_level_dsp_describe},
        {"dsp_presets", lua_level_dsp_presets},
        {"dsp_types", lua_level_dsp_types},
        {"dsp_preset_help", lua_level_dsp_preset_help},
        {"dsp_reset", lua_level_dsp_reset},
        {"listener", lua_level_listener},
        {"player_pos", lua_level_player_pos},
        {"set_player_pos", lua_level_set_player_pos},
        {"freeze_player", lua_level_freeze_player},
        {"set_caption", lua_level_set_caption},
        {"set_caption_sub", lua_level_set_caption_sub},
        {"set_hud_visible", lua_level_set_hud_visible},
        {"set_viewmodel_visible", lua_level_set_viewmodel_visible},
        {"set_night_vision", lua_level_set_night_vision},
        {"set_damage_flash", lua_level_set_damage_flash},
        {"set_ambience", lua_level_set_ambience},
        {"leave_level", lua_level_leave},
        {"script_log", lua_level_log},
        {"fsin", lua_level_sin},
        {"fcos", lua_level_cos},
        {"fsqrt", lua_level_sqrt},
    };
    for (auto& f : fns) { lua_pushcfunction(L, f.fn); lua_setglobal(L, f.name); }
}

bool Script::init(const std::string& dataDir, const std::string& assetsDir) {
    L_ = luaL_newstate();
    if (!L_) return false;
    luaL_openlibs((lua_State*)L_);
    g_script = this;
    lua_pushcfunction((lua_State*)L_, lua_print); lua_setglobal((lua_State*)L_, "print");
    lua_pushcfunction((lua_State*)L_, lua_register_command); lua_setglobal((lua_State*)L_, "register_command");
    lua_pushcfunction((lua_State*)L_, lua_hook); lua_setglobal((lua_State*)L_, "hook");
    lua_pushcfunction((lua_State*)L_, lua_define_weapon); lua_setglobal((lua_State*)L_, "define_weapon");
    lua_pushcfunction((lua_State*)L_, lua_define_attach); lua_setglobal((lua_State*)L_, "define_attach");
    installLevelApi();

    std::string dir = (assetsDir.empty() ? dataDir : assetsDir) + "/scripts";
    if (fs::exists(dir)) {
        for (auto& e : fs::directory_iterator(dir)) {
            if (e.path().extension() == ".lua") runFile(e.path().string());
        }
    }
    return true;
}

bool Script::runFile(const std::string& path) {
    if (luaL_dofile((lua_State*)L_, path.c_str()) != LUA_OK) {
        LOGE_C("script", std::string("lua error in ") + path + ": " + (lua_tostring((lua_State*)L_, -1) ? lua_tostring((lua_State*)L_, -1) : "?"));
        lua_pop((lua_State*)L_, 1);
        return false;
    }
    return true;
}

bool Script::runString(const std::string& code) {
    if (luaL_dostring((lua_State*)L_, code.c_str()) != LUA_OK) {
        LOGE_C("script", std::string("lua error: ") + (lua_tostring((lua_State*)L_, -1) ? lua_tostring((lua_State*)L_, -1) : "?"));
        lua_pop((lua_State*)L_, 1);
        return false;
    }
    return true;
}

std::string Script::evalToResult(const std::string& code) {
    // Console bridge: run the snippet as a chunk; capture returned values.
    // Bare expressions such as "6*7" are transparently wrapped in "return ...".
    lua_State* L = (lua_State*)L_;
    if (!L) return "no lua state";
    bool wrapped = false;
    if (luaL_loadstring(L, code.c_str()) != LUA_OK) {
        lua_pop(L, 1);
        if (luaL_loadstring(L, ("return " + code).c_str()) != LUA_OK) {
            std::string err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "lua error";
            lua_pop(L, 1);
            return err;
        }
        wrapped = true;
    }
    (void)wrapped;
    if (lua_pcall(L, 0, LUA_MULTRET, 0) != LUA_OK) {
        std::string err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "lua error";
        lua_pop(L, 1);
        lua_settop(L, 0);
        return err;
    }
    std::string out;
    int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += "\t";
        int t = lua_type(L, i);
        if (t == LUA_TBOOLEAN) out += lua_toboolean(L, i) ? "true" : "false";
        else if (t == LUA_TSTRING || t == LUA_TNUMBER) out += lua_tostring(L, i);
        else if (t == LUA_TNIL) out += "nil";
        else out += lua_typename(L, t);
    }
    lua_settop(L, 0);
    return out.empty() ? "ok" : out;
}

void Script::addHookRef(const std::string& name, int ref) {
    hookList.push_back({name, ref});
}

int Script::hookMark() const { return int(hookList.size()); }

void Script::dropHooksFrom(int mark) {
    lua_State* L = (lua_State*)L_;
    if (!L) return;
    for (size_t i = size_t(std::max(0, mark)); i < hookList.size(); ++i)
        luaL_unref(L, LUA_REGISTRYINDEX, hookList[i].second);
    if (mark >= 0 && size_t(mark) <= hookList.size()) hookList.resize(size_t(mark));
    // Rebuild the per-name summary from what is left.
    hookRefs.clear();
    hooks.clear();
    for (auto& h : hookList) hookRefs[h.first] = h.second;
    for (auto& h : hookList) hooks[h.first] = "<lua function>";
}

static void callRef(lua_State* L, int ref, const std::string& name, int nargs, bool pushNum, double arg) {
    int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (pushNum) lua_pushnumber(L, arg);
    if (lua_pcall(L, pushNum ? 1 : nargs, 0, 0) != LUA_OK) {
        LOGE_C("script", "hook " + name + ": " + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?"));
        lua_pop(L, 1);
    }
    lua_settop(L, top);
}

void Script::callHook(const std::string& name, const std::vector<std::string>& args) {
    if (!L_) return;
    lua_State* L = (lua_State*)L_;
    bool any = false;
    for (auto& h : hookList) {
        if (h.first != name) continue;
        any = true;
        int top = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, h.second);
        for (auto& a : args) lua_pushstring(L, a.c_str());
        if (lua_pcall(L, (int)args.size(), 0, 0) != LUA_OK) {
            LOGE_C("script", "hook " + name + ": " + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?"));
            lua_pop(L, 1);
        }
        lua_settop(L, top);
    }
    if (any) return;
    // Handlers may also be registered directly in hookRefs (legacy path / tests).
    auto it = hookRefs.find(name);
    if (it == hookRefs.end()) return;
    int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    for (auto& a : args) lua_pushstring(L, a.c_str());
    if (lua_pcall(L, (int)args.size(), 0, 0) != LUA_OK) {
        LOGE_C("script", "hook " + name + ": " + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?"));
        lua_pop(L, 1);
    }
    lua_settop(L, top);
}

bool Script::hasHook(const std::string& name) const {
    for (auto& h : hookList) if (h.first == name) return true;
    return hookRefs.find(name) != hookRefs.end();
}

void Script::callHookNum(const std::string& name, double arg) {
    if (!L_) return;
    lua_State* L = (lua_State*)L_;
    bool any = false;
    for (auto& h : hookList) {
        if (h.first != name) continue;
        any = true;
        callRef(L, h.second, name, 0, true, arg);
    }
    if (any) return;
    auto it = hookRefs.find(name);
    if (it != hookRefs.end()) callRef(L, it->second, name, 0, true, arg);
}

std::vector<std::string> Script::hookNames() const {
    std::vector<std::string> out;
    for (auto& h : hookList) {
        if (std::find(out.begin(), out.end(), h.first) == out.end()) out.push_back(h.first);
    }
    for (auto& [k, _] : hookRefs) {
        if (std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
    }
    return out;
}

} // namespace enc
