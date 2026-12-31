#include "script.hpp"
#include "log.hpp"
#include "console.hpp"
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <filesystem>

namespace enc {
namespace fs = std::filesystem;

static Script* g_script = nullptr;
static Console* g_console = nullptr;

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

static int lua_hook(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!g_script || !name) return 0;
    if (lua_isfunction(L, 2)) {
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        auto old = g_script->hookRefs.find(name);
        if (old != g_script->hookRefs.end()) luaL_unref(L, LUA_REGISTRYINDEX, old->second);
        g_script->hookRefs[name] = ref;
        g_script->hooks[name] = "<lua function>";
    } else if (lua_isstring(L, 2)) {
        const char* code = lua_tostring(L, 2);
        if (luaL_loadstring(L, code) == LUA_OK) {
            int ref = luaL_ref(L, LUA_REGISTRYINDEX);
            auto old = g_script->hookRefs.find(name);
            if (old != g_script->hookRefs.end()) luaL_unref(L, LUA_REGISTRYINDEX, old->second);
            g_script->hookRefs[name] = ref;
            g_script->hooks[name] = code;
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

bool Script::init(const std::string& dataDir) {
    L_ = luaL_newstate();
    if (!L_) return false;
    luaL_openlibs((lua_State*)L_);
    g_script = this;
    lua_pushcfunction((lua_State*)L_, lua_print); lua_setglobal((lua_State*)L_, "print");
    lua_pushcfunction((lua_State*)L_, lua_register_command); lua_setglobal((lua_State*)L_, "register_command");
    lua_pushcfunction((lua_State*)L_, lua_hook); lua_setglobal((lua_State*)L_, "hook");
    lua_pushcfunction((lua_State*)L_, lua_define_weapon); lua_setglobal((lua_State*)L_, "define_weapon");
    lua_pushcfunction((lua_State*)L_, lua_define_attach); lua_setglobal((lua_State*)L_, "define_attach");

    std::string dir = dataDir + "/scripts";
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

void Script::callHook(const std::string& name, const std::vector<std::string>& args) {
    if (!L_) return;
    lua_State* L = (lua_State*)L_;
    auto it = hookRefs.find(name);
    if (it == hookRefs.end()) return;
    int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    for (auto& a : args) lua_pushstring(L, a.c_str());
    if (lua_pcall(L, (int)args.size(), 0, 0) != LUA_OK) {
        LOGE_C("script", std::string("hook ") + name + ": " + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?"));
        lua_pop(L, 1);
    }
    lua_settop(L, top);
}

std::vector<std::string> Script::hookNames() const {
    std::vector<std::string> out;
    for (auto& [k, _] : hookRefs) out.push_back(k);
    return out;
}

} // namespace enc
