#include "console.hpp"
#include "log.hpp"

namespace enc {

void Console::registerCommand(const std::string& name, Cmd fn, const std::string& help) {
    cmds_[lower(name)] = std::move(fn);
    helps_[lower(name)] = help;
}

std::vector<std::string> Console::wrapText(const std::string& s, int width) {
    std::vector<std::string> out;
    if (width < 8) width = 8;
    if (s.empty()) { out.push_back(""); return out; }
    // Preserve explicit newlines and wrap each paragraph on spaces where possible.
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find('\n', start);
        std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        // Count code points, not bytes, so Cyrillic text wraps at the same visual width.
        std::vector<size_t> cuts;   // byte offsets of code points
        for (size_t i = 0; i < para.size(); ) {
            unsigned char c = (unsigned char)para[i];
            size_t len = (c & 0x80) == 0 ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
            cuts.push_back(i);
            i += len;
        }
        cuts.push_back(para.size());
        size_t pos = 0;
        while (pos < cuts.size() - 1) {
            size_t endIdx = std::min(cuts.size() - 1, pos + size_t(width));
            // Prefer the last space inside the window for a clean word break.
            size_t breakIdx = endIdx;
            if (endIdx < cuts.size() - 1) {
                for (size_t k = endIdx; k > pos; --k) {
                    if (para[cuts[k]] == ' ') { breakIdx = k; break; }
                }
            }
            std::string line = para.substr(cuts[pos], cuts[breakIdx] - cuts[pos]);
            out.push_back(line);
            pos = breakIdx;
            while (pos < cuts.size() - 1 && para[cuts[pos]] == ' ') ++pos;
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
        if (start == s.size()) { out.push_back(""); break; }
    }
    if (out.empty()) out.push_back("");
    return out;
}

void Console::pushOutput(const std::string& s) {
    if (s.empty()) return;
    for (const auto& line : wrapText(s, wrapWidth)) pushRaw(line);
}

std::string Console::execute(const std::string& line) {
    std::string t = trim(line);
    if (t.empty()) return "";
    history.push_back(t);
    historyPos = history.size();
    // Echo the command so the console transcript reads naturally.
    pushOutput("> " + t);
    auto parts = split(t);
    std::string name = lower(parts[0]);
    std::vector<std::string> args(parts.begin() + 1, parts.end());
    auto it = cmds_.find(name);
    if (it == cmds_.end()) {
        std::string msg = "Unknown command: " + name + " (type 'help')";
        pushOutput(msg);
        LOGW_C("console", msg);
        return "Unknown command: " + name;
    }
    std::string result;
    try { result = it->second(args); }
    catch (const std::exception& e) { result = std::string("Error: ") + e.what(); LOGE_C("console", result); }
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

void Console::historyUp() {
    if (history.empty()) return;
    if (historyPos > 0) historyPos--;
    input = history[historyPos];
    clearSelection();
}
void Console::historyDown() {
    if (history.empty()) return;
    if (historyPos + 1 <= history.size()) historyPos++;
    input = historyPos < history.size() ? history[historyPos] : std::string();
    clearSelection();
}

void Console::tabComplete() {
    // Complete the first word against registered command names.
    std::string t = input;
    size_t sp = t.find(' ');
    std::string word = sp == std::string::npos ? t : t.substr(0, sp);
    std::string rest = sp == std::string::npos ? std::string() : t.substr(sp);
    if (word.empty()) return;
    std::string lw = lower(word);
    std::vector<std::string> matches;
    for (auto& [name, _] : cmds_) if (name.rfind(lw, 0) == 0) matches.push_back(name);
    if (matches.empty()) return;
    std::sort(matches.begin(), matches.end());
    std::string pick = matches[0];
    if (matches.size() > 1) {
        // Complete the longest common prefix across all matches.
        std::string common = matches[0];
        for (auto& m : matches) {
            size_t i = 0;
            while (i < common.size() && i < m.size() && common[i] == m[i]) ++i;
            common.resize(i);
        }
        pick = common.size() > lw.size() ? common : matches[0];
    }
    input = pick + rest;
    clearSelection();
}

void Console::insertText(const std::string& s) {
    input += s;
    clearSelection();
}

bool Console::copySelection() {
    if (hasSelection()) {
        int a = std::max(0, std::min(selStart_, selEnd_));
        int b = std::min(int(input.size()), std::max(selStart_, selEnd_));
        if (b > a) clipboard = input.substr(size_t(a), size_t(b - a));
        else clipboard = input;
    } else if (!input.empty()) {
        clipboard = input;
    } else if (!output.empty()) {
        clipboard = output.back();
    } else {
        return false;
    }
    copyNotice = true;
    return true;
}

} // namespace enc
