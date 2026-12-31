#pragma once
#include "common.hpp"

namespace enc {

// In-game developer console. Output lines are stored pre-wrapped so long messages never
// run off the screen; input editing supports history (Up/Down), Tab completion,
// clipboard paste and selection/copy (Ctrl+C).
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
    // Set when Ctrl+C copies: the clipboard backend (window) reads and clears it.
    std::string clipboard;
    bool wantsPaste = false;      // Ctrl+V was pressed, game asks the window for text
    bool copyNotice = false;      // last action copied something to the clipboard
    int unreadAlerts = 0;         // warnings/errors logged while the console was closed

    void pushOutput(const std::string& s);
    void pushRaw(const std::string& s) { output.push_back(s); if (output.size() > 500) output.erase(output.begin()); }

    // Wrapping width in characters; updated by the renderer every frame from the real
    // window size so text fits whatever resolution the player uses.
    int wrapWidth = 96;
    static std::vector<std::string> wrapText(const std::string& s, int width);

    // Editing / navigation helpers (exposed so they can be unit tested).
    void historyUp();
    void historyDown();
    void tabComplete();
    void insertText(const std::string& s);
    void selectAll() { selStart_ = 0; selEnd_ = int(input.size()); }
    bool hasSelection() const { return selEnd_ > selStart_; }
    bool copySelection();          // copies selection, or the last output line if nothing selected
    void clearSelection() { selStart_ = selEnd_ = 0; }
    void clearInput() { input.clear(); selStart_ = selEnd_ = 0; }

private:
    std::map<std::string, Cmd> cmds_;
    std::map<std::string, std::string> helps_;
    int selStart_ = 0, selEnd_ = 0;
};

} // namespace enc
