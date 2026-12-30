#pragma once
#include "common.hpp"

namespace enc {

// Lua scripting bridge. Scripts live in data/scripts/*.lua and can register
// console commands, hooks and weapon/attachment definitions.
class Script {
public:
    bool init(const std::string& dataDir);
    bool runFile(const std::string& path);
    bool runString(const std::string& code);
    std::string evalToResult(const std::string& code);
    void callHook(const std::string& name, const std::vector<std::string>& args = {});
    std::vector<std::string> hookNames() const;

    // registry filled by scripts
    std::map<std::string, std::string> weaponDefs;   // name -> json-ish def string
    std::map<std::string, std::string> attachDefs;   // name -> def string
    std::map<std::string, std::string> hooks;        // hook name -> description (lua source)
    std::map<std::string, int> hookRefs;             // hook name -> luaL_ref function reference

    void* luaState() const { return L_; }
private:
    void* L_ = nullptr;
};

} // namespace enc
