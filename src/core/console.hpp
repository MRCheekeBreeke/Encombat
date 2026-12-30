#pragma once
#include "common.hpp"

namespace enc {

class Console {
public:
    using Cmd = std::function<std::string(const std::vector<std::string>&)>;
    using Autocomplete = std::function<std::string(const std::string&)>;

    void registerCommand(const std::string& name, Cmd fn, const std::string& help = "");
    std::string execute(const std::string& line);
    std::vector<std::string> commandNames() const;
    std::string help(const std::string& name) const;

    // history / output
    std::vector<std::string> history;
    std::vector<std::string> output;
    size_t historyPos = 0;
    std::string input;
    bool stripOpen = false;
    bool fullOpen = false;
    void pushOutput(const std::string& s) { output.push_back(s); if (output.size() > 500) output.erase(output.begin()); }

private:
    std::map<std::string, Cmd> cmds_;
    std::map<std::string, std::string> helps_;
};

} // namespace enc
