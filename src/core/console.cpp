#include "console.hpp"
#include "log.hpp"
#include "text.hpp"
#include "renderer.hpp"

#include <cstdio>

namespace enc {

// ---------------------------------------------------------------------------------------
// Palette: one colour per situation so the transcript reads at a glance.
// ---------------------------------------------------------------------------------------
static const Color kColOut(0.78f, 0.90f, 0.70f, 1.0f);       // normal command result
static const Color kColCmd(0.95f, 0.98f, 0.82f, 1.0f);       // echoed command
static const Color kColHint(0.62f, 0.70f, 0.58f, 1.0f);      // dim list / completion hints
static const Color kColWarn(1.00f, 0.84f, 0.42f, 1.0f);
static const Color kColError(1.00f, 0.48f, 0.40f, 1.0f);
static const Color kColSys(0.52f, 0.82f, 1.00f, 1.0f);       // engine/system notices
static const Color kColDbg(0.56f, 0.62f, 0.68f, 1.0f);
static const Color kColOk(0.55f, 1.00f, 0.55f, 1.0f);
static const Color kBadgeCli(0.42f, 0.80f, 1.00f, 1.0f);     // [CLI] client badge
static const Color kBadgeSrv(1.00f, 0.66f, 0.32f, 1.0f);     // [SRV] server badge
static const Color kColSelection(0.30f, 0.56f, 0.30f, 0.78f);

static int cpLen(unsigned char c) {
    return (c & 0x80) == 0 ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
}

int Console::utf8Step(const std::string& s, int pos, int dir) {
    int n = int(s.size());
    if (pos < 0) pos = 0;
    if (pos > n) pos = n;
    if (dir > 0) {
        if (pos >= n) return n;
        int len = cpLen((unsigned char)s[size_t(pos)]);
        if (len < 1) len = 1;
        return std::min(n, pos + len);
    }
    if (pos <= 0) return 0;
    int p = pos - 1;
    while (p > 0 && ((unsigned char)s[size_t(p)] & 0xC0) == 0x80) --p;
    return p;
}

// ---------------------------------------------------------------------------------------
// Wrapping. Keeps word boundaries where possible and never splits a UTF-8 sequence.
// ---------------------------------------------------------------------------------------
std::vector<std::string> Console::wrapText(const std::string& s, int width) {
    std::vector<std::string> out;
    if (width < 8) width = 8;
    if (s.empty()) { out.push_back(""); return out; }
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find('\n', start);
        std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::vector<size_t> cuts;
        for (size_t i = 0; i < para.size(); ) {
            unsigned char c = (unsigned char)para[i];
            size_t len = size_t(cpLen(c));
            if (len < 1) len = 1;
            if (i + len > para.size()) len = para.size() - i;
            cuts.push_back(i);
            i += len;
        }
        cuts.push_back(para.size());
        size_t pos = 0;
        while (pos < cuts.size() - 1) {
            size_t endIdx = std::min(cuts.size() - 1, pos + size_t(width));
            size_t breakIdx = endIdx;
            if (endIdx < cuts.size() - 1) {
                for (size_t k = endIdx; k > pos; --k) {
                    if (para[cuts[k]] == ' ') { breakIdx = k; break; }
                }
            }
            out.push_back(para.substr(cuts[pos], cuts[breakIdx] - cuts[pos]));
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

// ---------------------------------------------------------------------------------------
// Log line parsing: "2026-12-30 12:00:00.123 [WARN] [server] [net] msg"
// Older format without a source field is also accepted: "... [WARN] [net] msg".
// ---------------------------------------------------------------------------------------
static bool takeBracket(const std::string& s, size_t pos, std::string& out, size_t& next) {
    if (pos >= s.size() || s[pos] != '[') return false;
    size_t close = s.find(']', pos);
    if (close == std::string::npos) return false;
    out = s.substr(pos + 1, close - pos - 1);
    next = close + 1;
    if (next < s.size() && s[next] == ' ') ++next;
    return true;
}

bool Console::parseLogLine(const std::string& line, std::string& level, std::string& source,
                           std::string& category, std::string& msg) {
    level.clear(); source.clear(); category.clear(); msg.clear();
    size_t p = line.find('[');
    if (p == std::string::npos) return false;
    std::string b1;
    size_t n = p;
    if (!takeBracket(line, n, b1, n)) return false;
    std::string lb = lower(b1);
    if (lb != "trace" && lb != "debug" && lb != "info" && lb != "warn" && lb != "error") {
        category = b1;
        msg = trim(line.substr(n));
        return true;
    }
    level = b1;
    std::string b2, b3;
    size_t m = n;
    if (takeBracket(line, m, b2, m)) {
        std::string l2 = lower(b2);
        if (l2 == "client" || l2 == "server") {
            source = l2;
            if (takeBracket(line, m, b3, m)) category = b3;
        } else {
            category = b2;
        }
    }
    msg = trim(line.substr(m));
    return true;
}

// ---------------------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------------------

// Logical-line ring: the old code shifted the whole vector (erase(begin, begin+300)) the
// moment it exceeded 900 entries, i.e. an O(n) move of 600+ ConsoleLine structs (each with
// several std::strings) every 0.33 lines. With a warning-per-substep bug that was a huge
// hidden cost in the frame loop. Now the ring is a real head/tail ring: push_back is
// amortised O(1) and only a few entries are dropped at a time.
void Console::pushRawLine(ConsoleLine&& ln) {
    rawLines_.push_back(std::move(ln));
    if (rawLines_.size() > kRawCap) {
        // Drop the oldest kRawDrop entries; called once per kRawDrop lines, so the shift is
        // amortised over many pushes instead of happening on every line.
        rawLines_.erase(rawLines_.begin(), rawLines_.begin() + std::ptrdiff_t(kRawDrop));
    }
}
void Console::pushStyled(const std::string& text, const Color& color, int kind, const std::string& source) {
    ConsoleLine ln;
    ln.text = text;
    ln.color = colorByLevel ? color : Color(0.82f, 0.86f, 0.84f, 1.0f);
    ln.kind = kind;
    ln.source = source;
    ln.badge = source == "server" ? "SRV" : (source == "client" ? "CLI" : "");
    ln.badgeColor = source == "server" ? kBadgeSrv : kBadgeCli;
    int w = std::max(8, wrapWidth - ln.prefixLen());
    bool first = true;
    for (const auto& part : wrapText(ln.text, w)) {
        ConsoleLine row = ln;
        row.text = part;
        row.prefix = first;
        first = false;
        output.push_back(row);
    }
    pushRawLine(std::move(ln));
    trimOutput();
}

void Console::trimOutput() {
    if (output.size() > 900) output.erase(output.begin(), output.begin() + 300);
}

void Console::rewrapAll() {
    output.clear();
    for (const auto& ln : rawLines_) {
        int w = std::max(8, wrapWidth - ln.prefixLen());
        bool first = true;
        for (const auto& part : wrapText(ln.text, w)) {
            ConsoleLine row = ln;
            row.text = part;
            row.prefix = first;
            first = false;
            output.push_back(row);
        }
    }
    trimOutput();
}

void Console::pushOutput(const std::string& s, int kind) {
    if (s.empty()) return;
    Color c = kColOut;
    if (kind == 1) c = kColCmd;
    else if (kind == 2) c = kColWarn;
    else if (kind == 3) c = kColError;
    else if (kind == 4) c = kColSys;
    else if (kind == 5) c = kColDbg;
    else if (kind == 6) c = kColOk;
    pushStyled(s, c, kind, "");
}

void Console::pushLog(const std::string& fullLogLine) {
    std::string level, source, category, msg;
    if (!parseLogLine(fullLogLine, level, source, category, msg)) {
        pushStyled(fullLogLine, kColOut, 0, "");
        return;
    }
    int kind = 4;
    Color c = kColSys;
    std::string ll = lower(level);
    if (ll == "error") { kind = 3; c = kColError; }
    else if (ll == "warn") { kind = 2; c = kColWarn; }
    else if (ll == "debug" || ll == "trace") { kind = 5; c = kColDbg; }
    if (hideDebug && (ll == "debug" || ll == "trace")) return;   // cl_consolefilter
    if (kind == 2 || kind == 3) { unreadAlerts += fullOpen ? 0 : 1; }
    if (!filterCategory.empty() && lower(category) != lower(filterCategory)) return;
    ConsoleLine ln;
    ln.text = msg;
    ln.color = c;
    ln.kind = kind;
    ln.source = source;
    ln.badge = source == "server" ? "SRV" : (source == "client" ? "CLI" : "");
    ln.badgeColor = source == "server" ? kBadgeSrv : kBadgeCli;
    ln.category = category;
    ln.level = level;
    int w = std::max(8, wrapWidth - ln.prefixLen());
    bool first = true;
    for (const auto& part : wrapText(msg, w)) {
        ConsoleLine row = ln;
        row.text = part;
        row.prefix = first;
        first = false;
        output.push_back(row);
    }
    pushRawLine(std::move(ln));
    trimOutput();
}

// ---------------------------------------------------------------------------------------
// Commands / cvars
// ---------------------------------------------------------------------------------------
void Console::registerCommand(const std::string& name, Cmd fn, const std::string& help) {
    cmds_[lower(name)] = std::move(fn);
    helps_[lower(name)] = help;
}

bool Console::unregisterCommand(const std::string& name) {
    std::string n = lower(name);
    helps_.erase(n);
    return cmds_.erase(n) > 0;
}

bool Console::unregisterCvar(const std::string& name) {
    return cvars_.erase(lower(name)) > 0;
}

void Console::registerCvar(const std::string& name, const std::string& def, const std::string& help,
                           float minV, float maxV, bool hasRange) {
    Cvar v;
    v.name = lower(name);
    v.value = def;
    v.defaultVal = def;
    v.help = help;
    v.hasRange = hasRange;
    v.minV = minV;
    v.maxV = maxV;
    v.numeric = hasRange;
    if (v.numeric) {
        try { std::stof(def); } catch (...) { v.numeric = false; }
    }
    cvars_[v.name] = v;
}

bool Console::hasCvar(const std::string& name) const { return cvars_.count(lower(name)) != 0; }

std::string Console::cvarValue(const std::string& name) const {
    auto it = cvars_.find(lower(name));
    return it == cvars_.end() ? std::string() : it->second.value;
}

std::string Console::cvarDefault(const std::string& name) const {
    auto it = cvars_.find(lower(name));
    return it == cvars_.end() ? std::string() : it->second.defaultVal;
}

std::string Console::cvarHelp(const std::string& name) const {
    auto it = cvars_.find(lower(name));
    return it == cvars_.end() ? std::string() : it->second.help;
}

bool Console::cvarRange(const std::string& name, float& minV, float& maxV) const {
    auto it = cvars_.find(lower(name));
    if (it == cvars_.end() || !it->second.hasRange) return false;
    minV = it->second.minV;
    maxV = it->second.maxV;
    return true;
}

std::vector<std::string> Console::cvarNames() const {
    std::vector<std::string> out;
    for (auto& [k, _] : cvars_) out.push_back(k);
    return out;
}

bool Console::setCvar(const std::string& name, const std::string& value, bool clampRange) {
    auto it = cvars_.find(lower(name));
    if (it == cvars_.end()) return false;
    Cvar& v = it->second;
    std::string val = value;
    if (v.numeric) {
        float f = 0.0f;
        try { f = std::stof(val); }
        catch (...) { return false; }
        if (clampRange && v.hasRange) f = clampf(f, v.minV, v.maxV);
        float iv = std::round(f);
        if (std::fabs(f - iv) < 1e-4f) val = std::to_string(int(iv));
        else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%g", f);
            val = buf;
        }
    }
    v.value = val;
    if (onCvarChange) onCvarChange(v.name, v.value);
    return true;
}

// Quote-aware split: `"a b" c` -> ["a b", "c"] (Source-style).
std::vector<std::string> Console::tokenize(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool inQuote = false, have = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') { inQuote = !inQuote; have = true; continue; }
        if (!inQuote && (c == ' ' || c == '\t')) {
            if (have) { out.push_back(cur); cur.clear(); have = false; }
            continue;
        }
        cur += c;
        have = true;
    }
    if (have) out.push_back(cur);
    return out;
}

std::string Console::execute(const std::string& line) {
    std::string t = trim(line);
    if (t.empty()) return "";
    // `;` separates commands on one line (outside quotes), like in the Source console.
    {
        bool inQ = false, hasSemi = false;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '"') inQ = !inQ;
            else if (t[i] == ';' && !inQ) { hasSemi = true; break; }
        }
        if (hasSemi) {
            std::vector<std::string> parts;
            std::string cur; inQ = false;
            for (size_t i = 0; i < t.size(); ++i) {
                char c = t[i];
                if (c == '"') inQ = !inQ;
                if (c == ';' && !inQ) { parts.push_back(trim(cur)); cur.clear(); continue; }
                cur += c;
            }
            if (!trim(cur).empty()) parts.push_back(trim(cur));
            std::string last;
            for (auto& p : parts) if (!p.empty()) last = execute(p);
            return last;
        }
    }
    history.push_back(t);
    if (history.size() > 200) history.erase(history.begin());
    historyPos = history.size();
    // Echo the command so the console transcript reads naturally.
    pushOutput("> " + t, 1);

    auto parts = tokenize(t);
    if (parts.empty()) return "";
    std::string name = lower(parts[0]);
    std::vector<std::string> args(parts.begin() + 1, parts.end());

    auto cvIt = cvars_.find(name);
    if (cvIt != cvars_.end()) {
        Cvar& cv = cvIt->second;
        if (args.empty()) {
            std::string s = cv.name + " = \"" + cv.value + "\" (default \"" + cv.defaultVal + "\")";
            if (cv.hasRange) {
                char r[64];
                std::snprintf(r, sizeof(r), " [%g..%g]", cv.minV, cv.maxV);
                s += r;
            }
            if (!cv.help.empty()) s += " — " + cv.help;
            pushStyled(s, kColOut, 0);
            if (echoToStdout) { std::printf("> %s\n%s\n", t.c_str(), s.c_str()); std::fflush(stdout); }
            return cv.value;
        }
        std::string val = args[0];
        if (val == "+" || val == "-") {
            float f = 0; try { f = std::stof(cv.value); } catch (...) {}
            val = std::to_string(int(f) + (val == "+" ? 1 : -1));
        }
        std::string old = cv.value;
        if (!setCvar(cv.name, val)) {
            std::string msg = cv.name + ": expected a number (got \"" + val + "\")";
            pushStyled(msg, kColError, 3);
            return msg;
        }
        std::string msg = cv.name + " = \"" + cv.value + "\" (was \"" + old + "\")";
        pushStyled(msg, kColOk, 6);
        if (echoToStdout) { std::printf("> %s\n%s\n", t.c_str(), msg.c_str()); std::fflush(stdout); }
        return cv.value;
    }

    auto it = cmds_.find(name);
    if (it == cmds_.end()) {
        std::string msg = "Unknown command: " + name + " (type 'help' or 'search <text>')";
        pushStyled(msg, kColWarn, 2);
        Log::write(Log::Level::Warn, "console", msg);
        if (echoToStdout) { std::printf("> %s\n%s\n", t.c_str(), msg.c_str()); std::fflush(stdout); }
        return "Unknown command: " + name;
    }
    std::string result;
    try { result = it->second(args); }
    catch (const std::exception& e) {
        result = std::string("Error: ") + e.what();
        pushStyled(result, kColError, 3);
        Log::write(Log::Level::Error, "console", result);
        if (echoToStdout) { std::printf("> %s\n%s\n", t.c_str(), result.c_str()); std::fflush(stdout); }
        return result;
    }
    if (!result.empty()) pushStyled(result, kColOut, 0);
    if (echoToStdout) {
        std::printf("> %s\n", t.c_str());
        if (!result.empty()) std::printf("%s\n", result.c_str());
        std::fflush(stdout);
    }
    return result;
}

std::vector<std::string> Console::commandNames() const {
    std::vector<std::string> out;
    for (auto& [k, _] : cmds_) out.push_back(k);
    return out;
}

std::string Console::help(const std::string& name) const {
    std::string n = lower(name);
    auto it = helps_.find(n);
    if (it != helps_.end() && !it->second.empty()) return it->second;
    auto cv = cvars_.find(n);
    if (cv != cvars_.end()) return cv->second.help;
    return "";
}

// ---------------------------------------------------------------------------------------
// Editing
// ---------------------------------------------------------------------------------------
void Console::clampCursor() {
    cursor = std::max(0, std::min(int(input.size()), cursor));
    // Snap to a UTF-8 boundary just in case.
    while (cursor > 0 && cursor < int(input.size()) && ((unsigned char)input[size_t(cursor)] & 0xC0) == 0x80) --cursor;
}

void Console::deleteSelection() {
    if (!hasSelection()) return;
    int a = std::max(0, std::min(selStart_, selEnd_));
    int b = std::min(int(input.size()), std::max(selStart_, selEnd_));
    if (b > a) {
        input.erase(size_t(a), size_t(b - a));
        cursor = a;
    }
    clearSelection();
    clampCursor();
}

void Console::historyUp() {
    if (history.empty()) return;
    if (historyPos > 0) historyPos--;
    input = history[historyPos];
    cursor = int(input.size());
    clearSelection();
}

void Console::historyDown() {
    if (history.empty()) return;
    if (historyPos + 1 <= history.size()) historyPos++;
    input = historyPos < history.size() ? history[historyPos] : std::string();
    cursor = int(input.size());
    clearSelection();
}

void Console::moveCursor(int delta, bool select) {
    clampCursor();
    if (!select && hasSelection()) {
        int a = std::min(selStart_, selEnd_), b = std::max(selStart_, selEnd_);
        cursor = delta < 0 ? a : b;
        clearSelection();
        return;
    }
    if (select && selAnchor_ < 0) selAnchor_ = cursor;
    for (int i = 0; i < std::abs(delta); ++i)
        cursor = utf8Step(input, cursor, delta > 0 ? 1 : -1);
    if (select) {
        selStart_ = std::min(selAnchor_, cursor);
        selEnd_ = std::max(selAnchor_, cursor);
    } else {
        clearSelection();
    }
}

void Console::moveWord(int dir, bool select) {
    clampCursor();
    if (!select && hasSelection()) {
        int a = std::min(selStart_, selEnd_), b = std::max(selStart_, selEnd_);
        cursor = dir < 0 ? a : b;
        clearSelection();
        return;
    }
    if (select && selAnchor_ < 0) selAnchor_ = cursor;
    if (dir < 0) {
        cursor = utf8Step(input, cursor, -1);
        while (cursor > 0 && input[size_t(cursor - 1)] == ' ') cursor = utf8Step(input, cursor, -1);
        while (cursor > 0 && input[size_t(cursor - 1)] != ' ') cursor = utf8Step(input, cursor, -1);
    } else {
        int n = int(input.size());
        while (cursor < n && input[size_t(cursor)] == ' ') cursor = utf8Step(input, cursor, 1);
        while (cursor < n && input[size_t(cursor)] != ' ') cursor = utf8Step(input, cursor, 1);
    }
    if (select) {
        selStart_ = std::min(selAnchor_, cursor);
        selEnd_ = std::max(selAnchor_, cursor);
    } else clearSelection();
}

void Console::moveHome(bool select) {
    if (!select && hasSelection()) { cursor = std::min(selStart_, selEnd_); clearSelection(); return; }
    if (select && selAnchor_ < 0) selAnchor_ = cursor;
    cursor = 0;
    if (select) { selStart_ = std::min(selAnchor_, cursor); selEnd_ = std::max(selAnchor_, cursor); }
    else clearSelection();
}

void Console::moveEnd(bool select) {
    if (!select && hasSelection()) { cursor = std::max(selStart_, selEnd_); clearSelection(); return; }
    if (select && selAnchor_ < 0) selAnchor_ = cursor;
    cursor = int(input.size());
    if (select) { selStart_ = std::min(selAnchor_, cursor); selEnd_ = std::max(selAnchor_, cursor); }
    else clearSelection();
}

void Console::insertText(const std::string& s) {
    if (s.empty()) return;
    clampCursor();
    if (hasSelection()) deleteSelection();
    input.insert(size_t(cursor), s);
    cursor += int(s.size());
}

void Console::backspace() {
    clampCursor();
    if (hasSelection()) { deleteSelection(); return; }
    if (cursor == 0) return;
    int prev = utf8Step(input, cursor, -1);
    input.erase(size_t(prev), size_t(cursor - prev));
    cursor = prev;
}

void Console::deleteForward() {
    clampCursor();
    if (hasSelection()) { deleteSelection(); return; }
    if (cursor >= int(input.size())) return;
    int next = utf8Step(input, cursor, 1);
    input.erase(size_t(cursor), size_t(next - cursor));
}

std::string Console::selectedInput() const {
    if (!hasSelection()) return std::string();
    int a = std::max(0, std::min(selStart_, selEnd_));
    int b = std::min(int(input.size()), std::max(selStart_, selEnd_));
    if (b <= a) return std::string();
    return input.substr(size_t(a), size_t(b - a));
}

bool Console::hasOutputSelection() const {
    return outSelActive && outAnchorLine >= 0 && outActiveLine >= 0 &&
           (outAnchorLine != outActiveLine || outAnchorCol != outActiveCol);
}

void Console::clearOutputSelection() {
    outSelActive = false;
    outAnchorLine = outActiveLine = -1;
    outAnchorCol = outActiveCol = 0;
    draggingOut = false;
}

void Console::orderedOutputSel(int& l0, int& c0, int& l1, int& c1) const {
    if (outAnchorLine < outActiveLine ||
        (outAnchorLine == outActiveLine && outAnchorCol <= outActiveCol)) {
        l0 = outAnchorLine; c0 = outAnchorCol; l1 = outActiveLine; c1 = outActiveCol;
    } else {
        l0 = outActiveLine; c0 = outActiveCol; l1 = outAnchorLine; c1 = outAnchorCol;
    }
    int n = int(output.size());
    if (n == 0) { l0 = l1 = 0; c0 = c1 = 0; return; }
    l0 = std::max(0, std::min(l0, n - 1));
    l1 = std::max(0, std::min(l1, n - 1));
    c0 = std::max(0, c0);
    c1 = std::max(0, c1);
}

std::string Console::selectedOutputText() const {
    if (!hasOutputSelection()) return std::string();
    int l0, c0, l1, c1;
    orderedOutputSel(l0, c0, l1, c1);
    std::string out;
    for (int i = l0; i <= l1 && i < int(output.size()); ++i) {
        const std::string d = output[size_t(i)].display();
        int a = (i == l0) ? std::max(0, std::min(c0, int(d.size()))) : 0;
        int b = (i == l1) ? std::max(0, std::min(c1, int(d.size()))) : int(d.size());
        if (i > l0) out += "\n";
        if (b > a) out += d.substr(size_t(a), size_t(b - a));
    }
    return out;
}

void Console::beginOutputSelect(int line, int col) {
    if (output.empty()) return;
    outAnchorLine = std::max(0, std::min(line, int(output.size()) - 1));
    outAnchorCol = std::max(0, col);
    outActiveLine = outAnchorLine;
    outActiveCol = outAnchorCol;
    outSelActive = true;
    draggingOut = true;
}

void Console::dragOutputSelect(int line, int col) {
    if (!outSelActive || output.empty()) return;
    outActiveLine = std::max(0, std::min(line, int(output.size()) - 1));
    outActiveCol = std::max(0, col);
}

void Console::selectWordAt(int line, int col) {
    if (line < 0 || line >= int(output.size())) return;
    const std::string t = output[size_t(line)].display();
    int n = int(t.size());
    col = std::max(0, std::min(col, n));
    auto isWord = [&](int p) {
        if (p < 0 || p >= n) return false;
        unsigned char c = (unsigned char)t[size_t(p)];
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
    };
    int a = col, b = col;
    while (a > 0 && isWord(a - 1)) --a;
    while (b < n && isWord(b)) ++b;
    while (a > 0 && ((unsigned char)t[size_t(a)] & 0xC0) == 0x80) --a;
    while (b < n && ((unsigned char)t[size_t(b)] & 0xC0) == 0x80) ++b;
    outAnchorLine = line; outAnchorCol = a;
    outActiveLine = line; outActiveCol = b;
    outSelActive = true;
    draggingOut = false;
}

bool Console::selectWordAtPoint(float x, float y) {
    if (!lay.valid || shown_.empty()) return false;
    int idx = outIdxAtY(y);
    if (idx < 0) return false;
    int col = colAtX(idx, x, lay.fontSize, lay.x);
    selectWordAt(idx, col);
    return hasOutputSelection();
}

bool Console::copySelection() {
    if (hasOutputSelection()) {
        clipboard = selectedOutputText();
    } else if (hasSelection()) {
        clipboard = selectedInput();
    } else if (!input.empty()) {
        clipboard = input;
    } else if (!output.empty()) {
        clipboard = output.back().display();
    } else {
        return false;
    }
    copyNotice = true;
    copyNoticeFrames = 0;
    return true;
}

std::string Console::cutSelection() {
    if (!hasSelection()) return std::string();
    std::string s = selectedInput();
    deleteSelection();
    clipboard = s;
    copyNotice = true;
    copyNoticeFrames = 0;
    return s;
}

// ---------------------------------------------------------------------------------------
// Tab completion: command names, cvars, arguments; repeated Tab cycles the matches.
// ---------------------------------------------------------------------------------------
void Console::tabComplete() {
    clampCursor();
    int wStart = cursor;
    while (wStart > 0 && input[size_t(wStart - 1)] != ' ') --wStart;
    int wEnd = cursor;
    while (wEnd < int(input.size()) && input[size_t(wEnd)] != ' ') ++wEnd;
    std::string word = input.substr(size_t(wStart), size_t(wEnd - wStart));
    std::string before = input.substr(0, size_t(wStart));
    std::string after = input.substr(size_t(wEnd));
    bool firstWord = trim(before).empty();

    bool cycling = (tabState_ == input && tabCursor_ == cursor && int(tabMatches_.size()) > 1 &&
                    tabHead_ == before && tabTail_ == after);
    if (cycling) {
        tabIndex_ = (tabIndex_ + 1) % int(tabMatches_.size());
    } else {
        tabIndex_ = 0;
        tabMatches_.clear();
        tabHead_ = before;
        tabTail_ = after;
        std::string lw = lower(word);
        if (firstWord) {
            for (auto& [name, _] : cmds_) if (name.rfind(lw, 0) == 0) tabMatches_.push_back(name);
            for (auto& [name, _] : cvars_) if (name.rfind(lw, 0) == 0) tabMatches_.push_back(name);
        } else {
            auto parts = tokenize(trim(before));
            if (!parts.empty()) {
                std::string cmd = lower(parts[0]);
                std::vector<std::string> prev(parts.begin() + 1, parts.end());
                if (argCompleter_) tabMatches_ = argCompleter_(cmd, prev, word);
                if (tabMatches_.empty()) {
                    for (auto& [name, _] : cmds_) if (name.rfind(lw, 0) == 0) tabMatches_.push_back(name);
                    for (auto& [name, _] : cvars_) if (name.rfind(lw, 0) == 0) tabMatches_.push_back(name);
                }
            }
        }
        std::sort(tabMatches_.begin(), tabMatches_.end());
        tabMatches_.erase(std::unique(tabMatches_.begin(), tabMatches_.end()), tabMatches_.end());
        if (tabMatches_.empty()) return;
    }

    if (tabMatches_.size() == 1) {
        std::string fill = tabMatches_[0];
        bool firstCmd = firstWord && (cmds_.count(lower(fill)) || cvars_.count(lower(fill)));
        std::string tail = tabTail_;
        if (firstCmd && tail.empty()) {
            // Complete the command and add the trailing space.
            input = tabHead_ + fill + " ";
            cursor = int(input.size());
            tabState_ = input;
            tabCursor_ = cursor;
            tabMatches_.clear();
            clearSelection();
            return;
        }
        input = tabHead_ + fill + tail;
        cursor = int(tabHead_.size() + fill.size());
        clearSelection();
        tabState_.clear();   // no cycling for a single match
        return;
    }

    if (!cycling) {
        // Multiple matches: print the candidate list (like Source) and fill the common prefix.
        std::string common = tabMatches_[0];
        for (auto& m : tabMatches_) {
            size_t i = 0;
            while (i < common.size() && i < m.size() && common[i] == m[i]) ++i;
            common.resize(i);
        }
        std::string list;
        for (size_t i = 0; i < tabMatches_.size(); ++i) {
            list += tabMatches_[i];
            if (i + 1 < tabMatches_.size()) list += "  ";
        }
        pushStyled(list, kColHint, 0);
        if (common.size() > word.size()) {
            input = tabHead_ + common + tabTail_;
            cursor = int(tabHead_.size() + common.size());
            clearSelection();
            tabState_ = input;
            tabCursor_ = cursor;
            tabMatches_.clear();   // next Tab starts a fresh completion from the common prefix
            return;
        }
    }
    // Cycle: fill the current candidate (replacing the word under the caret).
    const std::string& pick = tabMatches_[size_t(tabIndex_) % tabMatches_.size()];
    input = tabHead_ + pick + tabTail_;
    cursor = int(tabHead_.size() + pick.size());
    clearSelection();
    tabState_ = input;
    tabCursor_ = cursor;
}

// ---------------------------------------------------------------------------------------
// Mouse
// ---------------------------------------------------------------------------------------
int Console::colAtX(int outIdx, float x, float size, float x0) const {
    if (outIdx < 0 || outIdx >= int(output.size())) return 0;
    const std::string t = output[size_t(outIdx)].display();
    if (!text_) {
        // Headless (dedicated server / unit harness): approximate a monospace advance.
        float adv = size * 0.55f;
        int col = 0;
        float px = 0.0f;
        while (col < int(t.size())) {
            int nxt = utf8Step(t, col, 1);
            px += adv;
            if (x0 + px > x) break;
            col = nxt;
        }
        return col;
    }
    float rel = x - x0;
    int col = 0;
    float prevW = 0.0f;
    while (col < int(t.size())) {
        int nxt = utf8Step(t, col, 1);
        float w = text_->measure(t.substr(0, size_t(nxt)), size);
        if (rel < (prevW + w) * 0.5f) break;
        prevW = w;
        col = nxt;
    }
    return col;
}

int Console::inputColAtX(float x) const {
    float rel = x - inputOriginX_;
    if (!text_) {
        int col = 0;
        float adv = lay.inputSize * 0.55f;
        float px = 0.0f;
        while (col < int(input.size())) {
            int nxt = utf8Step(input, col, 1);
            px += adv;
            if (px > rel) break;
            col = nxt;
        }
        return col;
    }
    if (rel <= 0) return 0;
    int col = 0;
    float prevW = 0.0f;
    while (col < int(input.size())) {
        int nxt = utf8Step(input, col, 1);
        float w = text_->measure(input.substr(0, size_t(nxt)), lay.inputSize);
        if (rel < (prevW + w) * 0.5f) break;
        prevW = w;
        col = nxt;
    }
    return col;
}

int Console::outIdxAtY(float y) const {
    if (shown_.empty()) return -1;
    int row = int((y - lay.y) / lay.lineH);
    if (row < 0) row = 0;
    if (row >= int(shown_.size())) row = int(shown_.size()) - 1;
    return shown_[size_t(row)];
}

void Console::mousePress(float x, float y) {
    if (hitsInput(x, y)) {
        int col = inputColAtX(x);
        cursor = col;
        selAnchor_ = col;
        clearSelection();
        selAnchor_ = col;
        draggingInput = true;
        draggingOut = false;
        clearOutputSelection();
        return;
    }
    if (lay.valid && !shown_.empty()) {
        int idx = outIdxAtY(y);
        if (idx >= 0) {
            int col = colAtX(idx, x, lay.fontSize, lay.x);
            clearSelection();
            beginOutputSelect(idx, col);
        }
    }
}

void Console::mouseDrag(float x, float y) {
    if (draggingInput) {
        int col = inputColAtX(x);
        cursor = col;
        selStart_ = std::min(selAnchor_, cursor);
        selEnd_ = std::max(selAnchor_, cursor);
        return;
    }
    if (draggingOut && outSelActive) {
        int idx = outIdxAtY(y);
        if (idx < 0) return;
        int col = colAtX(idx, x, lay.fontSize, lay.x);
        dragOutputSelect(idx, col);
        // Dragging past the top/bottom edge scrolls the transcript.
        if (y < lay.y) scrollLines(1);
        else if (y > lay.y + (lay.visible - 1) * lay.lineH) scrollLines(-1);
    }
}

void Console::mouseRelease() {
    if (draggingInput && selStart_ == selEnd_) { clearSelection(); }
    draggingInput = false;
    draggingOut = false;
    if (outSelActive && (outAnchorLine == outActiveLine && outAnchorCol == outActiveCol)) clearOutputSelection();
}

bool Console::hitsInput(float x, float y) const {
    (void)x;
    if (!lay.valid) return false;
    return y >= lay.inputTop && y <= lay.inputTop + 40.0f;
}

void Console::mouseWheel(float delta) {
    scrollLines(int(delta * 3.0f));
}

void Console::scrollLines(int n) {
    int maxBack = std::max(0, int(output.size()) - std::max(1, lay.visible));
    scrollBack = std::max(0, std::min(maxBack, scrollBack + n));
}

// ---------------------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------------------
// Draws the input line with the "> " prompt pinned at x0 and the editable text scrolled
// horizontally so the caret stays visible. inputOriginX_ (screen x of byte 0) is updated
// for mouse hit-testing; the clipped region is repainted with `bg` first.
float Console::drawCaretLine(Renderer& r, Text& text, float x0, float y, float size, float W,
                             const Color& bg, const std::string& text_, int cursor_, int selA, int selB) {
    float arrowW = text.measure("> ", size);
    int n = int(text_.size());
    cursor_ = std::max(0, std::min(cursor_, n));
    float textX = x0 + arrowW;
    float avail = std::max(40.0f, W - textX - 10.0f);
    float caretOff = text.measure(text_.substr(0, size_t(cursor_)), size);
    float scroll = std::max(0.0f, caretOff - (avail - 6.0f));
    inputOriginX_ = textX - scroll;
    // Repaint the input region (hides scrolled-out glyphs), then the prompt on top.
    r.drawRect2D(textX - 1, y - 3, W - textX + 1, size + 8, bg);
    text.draw(r, x0, y, "> ", size, Color(0.62f, 0.95f, 0.45f), false);
    if (selB > selA) {
        float xa = inputOriginX_ + text.measure(text_.substr(0, size_t(std::min(selA, n))), size);
        float xb = inputOriginX_ + text.measure(text_.substr(0, size_t(std::min(selB, n))), size);
        float ca = std::max(xa, textX - 1), cb = std::max(xb, textX - 1);
        if (cb > ca) r.drawRect2D(ca, y - 1, cb - ca, size + 6.0f, kColSelection);
    }
    text.draw(r, inputOriginX_, y, text_, size, Color(0.82f, 1.0f, 0.62f), false);
    float cx = inputOriginX_ + caretOff;
    cx = std::max(cx, textX - 1);
    r.drawRect2D(cx, y - 1, 2.0f, size + 2.0f, Color(0.85f, 1.0f, 0.65f, 0.95f));
    return scroll;
}

void Console::render(Renderer& r, Text& text) {
    if (!fullOpen) return;
    if (wrapWidth != lastWrap_) { lastWrap_ = wrapWidth; rewrapAll(); }
    float W = float(r.width()), H = float(r.height());
    const float fontSize = 13.0f;
    const float lineH = 17.0f;
    const float topBar = 26.0f;
    const float inputBar = 36.0f;
    const float x0 = 12.0f;
    const float y0 = topBar + 4.0f;

    r.drawRect2D(0, 0, W, H, Color(0, 0, 0, 0.82f));
    r.drawRect2D(0, 0, W, topBar, Color(0.05f, 0.09f, 0.05f, 0.94f));
    const std::string hint =
        "КОНСОЛЬ  TAB дополнение  ↑↓ история  ←→ каретка  Ctrl+A/C/V/X  PgUp/PgDn/колесо  мышь — выделение  ~ закрыть";
    text.draw(r, 10, 5, hint, 11, Color(0.6f, 0.85f, 0.6f), false);
    if (!filterCategory.empty())
        text.drawRight(r, W - 10, 5, "ФИЛЬТР: " + filterCategory, 11, Color(1.0f, 0.82f, 0.45f), false);

    int maxLines = std::max(4, int((H - topBar - inputBar - 6.0f) / lineH));
    int total = int(output.size());
    int last = total - 1 - scrollBack;
    scrollBack = std::max(0, std::min(scrollBack, std::max(0, total - maxLines)));
    last = total - 1 - scrollBack;
    int first = std::max(0, last - maxLines + 1);
    int count = (last < 0) ? 0 : std::max(0, std::min(total - first, maxLines));
    shown_.clear();
    for (int i = 0; i < count; ++i) shown_.push_back(first + i);

    lay.x = x0; lay.y = y0; lay.lineH = lineH; lay.fontSize = fontSize;
    lay.contentW = W - 24.0f;
    lay.first = first; lay.visible = std::max(1, maxLines);
    lay.inputTop = H - inputBar;
    lay.inputSize = 16.0f;
    lay.valid = true;
    inputOriginX_ = x0;

    int s0 = -1, sc0 = 0, s1 = -1, sc1 = 0;
    if (hasOutputSelection()) orderedOutputSel(s0, sc0, s1, sc1);

    for (int row = 0; row < count; ++row) {
        int idx = shown_[size_t(row)];
        const ConsoleLine& ln = output[size_t(idx)];
        float y = y0 + row * lineH;
        const std::string disp = ln.display();
        int plen = ln.prefixLen();
        if (idx >= s0 && idx <= s1 && s0 >= 0) {
            int a = (idx == s0) ? std::max(0, std::min(sc0, int(disp.size()))) : 0;
            int b = (idx == s1) ? std::max(0, std::min(sc1, int(disp.size()))) : int(disp.size());
            if (b > a) {
                float xa = x0 + text.measure(disp.substr(0, size_t(a)), fontSize);
                float xb = x0 + text.measure(disp.substr(0, size_t(b)), fontSize);
                r.drawRect2D(xa, y - 1, std::max(2.0f, xb - xa), fontSize + 5.0f, kColSelection);
            }
        }
        // Badge + category prefix (dimmed, own colour), then the message.
        float px = x0;
        if (plen > 0) {
            std::string pre = disp.substr(0, size_t(plen));
            Color pc = ln.badge.empty() ? ln.color : ln.badgeColor;
            if (!ln.badge.empty() && !ln.category.empty()) {
                std::string b = "[" + ln.badge + "] ";
                text.draw(r, px, y, b, fontSize, ln.badgeColor, false);
                px += text.measure(b, fontSize);
                std::string cat = "[" + ln.category + "] ";
                Color cc = ln.color; cc.a = 0.75f;
                text.draw(r, px, y, cat, fontSize, cc, false);
                px += text.measure(cat, fontSize);
            } else {
                text.draw(r, px, y, pre, fontSize, pc, false);
                px += text.measure(pre, fontSize);
            }
        }
        text.draw(r, px, y, ln.text, fontSize, ln.color, false);
    }

    // Bottom input bar.
    float barY = H - inputBar;
    r.drawRect2D(0, barY, W, inputBar, Color(0.05f, 0.08f, 0.05f, 0.96f));
    r.drawRect2D(0, barY, W, 1, Color(0.2f, 0.35f, 0.2f, 1.0f));
    const float isz = 16.0f;
    lay.inputSize = isz;
    drawCaretLine(r, text, x0, barY + 8.0f, isz, W, Color(0.05f, 0.08f, 0.05f, 0.96f), input,
                  cursor, hasSelection() ? std::min(selStart_, selEnd_) : 0,
                  hasSelection() ? std::max(selStart_, selEnd_) : 0);

    float rx = W - 10.0f;
    if (copyNotice) {
        text.drawRight(r, rx, barY + 11, "СКОПИРОВАНО", 12, Color(0.9f, 0.9f, 0.5f), false);
        rx -= 120.0f;
    }
    if (scrollBack > 0)
        text.drawRight(r, rx, barY + 11, "↑ " + std::to_string(scrollBack) + " стр", 12, Color(1.0f, 0.8f, 0.4f), false);
    if (copyNotice) { copyNoticeFrames++; if (copyNoticeFrames > 90) copyNotice = false; }
}

void Console::renderStrip(Renderer& r, Text& text) {
    if (!stripOpen) return;
    float W = float(r.width());
    r.drawRect2D(0, 0, W, 30, Color(0.03f, 0.06f, 0.04f, 0.9f));
    const float isz = 15.0f;
    const float x0 = 10.0f;
    lay.inputSize = isz;
    lay.inputTop = 0.0f;
    lay.valid = true;
    drawCaretLine(r, text, x0, 6, isz, W, Color(0.03f, 0.06f, 0.04f, 0.9f), input,
                  cursor, hasSelection() ? std::min(selStart_, selEnd_) : 0,
                  hasSelection() ? std::max(selStart_, selEnd_) : 0);
}

} // namespace enc
