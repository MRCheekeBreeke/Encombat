#include "console.hpp"

namespace enc {

void Console::registerCommand(const std::string& name, Cmd fn, const std::string& help) {
    cmds_[lower(name)] = std::move(fn);
    helps_[lower(name)] = help;
}

std::string Console::execute(const std::string& line) {
    std::string t = trim(line);
    if (t.empty()) return "";
    history.push_back(t);
    historyPos = history.size();
    auto parts = split(t);
    std::string name = lower(parts[0]);
    std::vector<std::string> args(parts.begin() + 1, parts.end());
    auto it = cmds_.find(name);
    if (it == cmds_.end()) {
        pushOutput("Unknown command: " + name + " (type 'help')");
        return "Unknown command: " + name;
    }
    std::string result;
    try { result = it->second(args); } catch (const std::exception& e) { result = std::string("Error: ") + e.what(); }
    if (!result.empty()) pushOutput(result);
    return result;
}

std::vector<std::string> Console::commandNames() const {
    std::vector<std::string> out;
    for (auto& [k, _] : cmds_) out.push_back(k);
    return out;
}

std::string Console::help(const std::string& name) const {
    auto it = helps_.find(lower(name));
    return it == helps_.end() ? "" : it->second;
}

} // namespace enc
