#pragma once
#include "common.hpp"

namespace enc {

class Renderer;
class Text;

// One row in the console transcript. Styled so different situations read at a glance:
// command echoes, results, warnings, errors, system notices, and whether a line came from
// the local client ([CLI]) or from the server ([SRV]).
struct ConsoleLine {
    std::string text;                   // message text of this (wrapped) row
    std::string badge;                  // "CLI" / "SRV" / "" — source badge printed first
    std::string category;               // log category, printed as [cat] after the badge
    std::string source;                 // "client" / "server" / ""
    std::string level;                  // log level name or ""
    Color color{0.74f, 0.88f, 0.66f, 1.0f};
    Color badgeColor{0.55f, 0.95f, 0.62f, 1.0f};
    int kind = 0;                       // 0 output, 1 command echo, 2 warn, 3 error, 4 system, 5 debug, 6 success
    bool prefix = true;                 // print badge/category on this row (first wrapped row only)
    bool isCmd() const { return kind == 1; }
    // What the screen shows for this row: "[SRV] [net] message".
    std::string display() const {
        std::string s;
        if (prefix) {
            if (!badge.empty()) s += "[" + badge + "] ";
            if (!category.empty()) s += "[" + category + "] ";
        }
        return s + text;
    }
    int prefixLen() const { return int(display().size()) - int(text.size()); }
};

// In-game developer console modelled after Source: commands + cvars, colored transcript
// with client/server source badges, caret editing (Left/Right/Home/End/Delete, Ctrl+A
// select-all, Ctrl+C/V/X, Shift+arrows selection), mouse text selection over the output,
// scrollback (wheel / PageUp / PageDown) and argument completion.
class Console {
public:
    using Cmd = std::function<std::string(const std::vector<std::string>&)>;
    // Completion candidates for a command's arguments. `prev` are the arguments before
    // the cursor, `prefix` is the (possibly empty) partial argument.
    using ArgCompleter = std::function<std::vector<std::string>(const std::string& cmd,
                                                                 const std::vector<std::string>& prev,
                                                                 const std::string& prefix)>;

    void registerCommand(const std::string& name, Cmd fn, const std::string& help = "");
    // Unregister a command / cvar (used by alias/unalias and to retire duplicate names).
    bool unregisterCommand(const std::string& name);
    bool unregisterCvar(const std::string& name);
    bool hasCommand(const std::string& name) const { return cmds_.count(lower(name)) != 0; }
    void setArgCompleter(ArgCompleter fn) { argCompleter_ = std::move(fn); }
    // A cvar: named value inspectable/settable straight from the console (Source-style).
    void registerCvar(const std::string& name, const std::string& def, const std::string& help = "",
                      float minV = 0.0f, float maxV = 0.0f, bool hasRange = false);
    bool hasCvar(const std::string& name) const;
    std::string cvarValue(const std::string& name) const;
    std::string cvarDefault(const std::string& name) const;
    bool setCvar(const std::string& name, const std::string& value, bool clampRange = true);
    std::vector<std::string> cvarNames() const;
    std::string cvarHelp(const std::string& name) const;
    // Register range of a numeric cvar (false when the cvar is unknown or not a ranged number).
    // The settings screen turns a range into a slider and mouse clicks into fractions of it.
    bool cvarRange(const std::string& name, float& minV, float& maxV) const;
    std::function<void(const std::string& name, const std::string& value)> onCvarChange;

    std::string execute(const std::string& line);
    // When true (dedicated server), every executed command + its result is echoed to
    // stdout so the server console shows what the operator typed and what came back.
    bool echoToStdout = false;
    // cl_consolecolor: colour output lines by severity (off = monochrome transcript).
    bool colorByLevel = true;
    // cl_consolefilter: hide DEBUG/TRACE log lines from the transcript (steady-state log
    // mirrors stay readable without the per-frame diagnostics).
    bool hideDebug = false;
    std::vector<std::string> commandNames() const;
    std::string help(const std::string& name) const;
    static std::vector<std::string> tokenize(const std::string& line);   // quote-aware split

    // history / output
    std::vector<std::string> history;
    std::vector<ConsoleLine> output;
    size_t historyPos = 0;
    std::string input;
    int cursor = 0;                    // caret byte offset into input (always on a UTF-8 boundary)
    int selStart_ = 0, selEnd_ = 0;    // input selection (byte offsets, selStart_ <= selEnd_)
    bool stripOpen = false;
    bool fullOpen = false;
    // Set when Ctrl+C copies: the clipboard backend (window) reads and clears it.
    std::string clipboard;
    bool wantsPaste = false;           // Ctrl+V was pressed, game asks the window for text
    bool copyNotice = false;           // last action copied something to the clipboard
    int copyNoticeFrames = 0;
    int unreadAlerts = 0;              // warnings/errors logged while the console was closed
    int scrollBack = 0;                // lines scrolled up from the bottom (0 = live tail)
    std::string filterCategory;        // non-empty: only push log lines with this category

    // Output (mouse) selection: line/col are indices into `output` and byte offsets into
    // the row's display text (UTF-8 boundaries). Stored as anchor + active, unordered.
    bool outSelActive = false;
    int outAnchorLine = -1, outAnchorCol = 0;
    int outActiveLine = -1, outActiveCol = 0;
    bool draggingOut = false, draggingInput = false;

    void pushOutput(const std::string& s, int kind = 0);
    void pushStyled(const std::string& text, const Color& color, int kind, const std::string& source = "");
    void pushLog(const std::string& fullLogLine);        // parses "[LEVEL] [source] [cat] msg"
    void pushRaw(const std::string& s) { pushStyled(s, Color(0.78f, 0.90f, 0.70f, 1.0f), 0); }
    void clearOutput() { output.clear(); rawLines_.clear(); scrollBack = 0; clearOutputSelection(); }
    static bool parseLogLine(const std::string& line, std::string& level, std::string& source,
                             std::string& category, std::string& msg);

    // Wrapping width in characters; recomputed in render() from the real window size.
    int wrapWidth = 96;
    static std::vector<std::string> wrapText(const std::string& s, int width);
    static int utf8Step(const std::string& s, int pos, int dir);   // +1/-1 code point

    // Editing / navigation helpers (exposed so they can be unit tested).
    void historyUp();
    void historyDown();
    void tabComplete();
    void insertText(const std::string& s);
    void backspace();
    void deleteForward();
    void moveCursor(int deltaCodepoints, bool select);
    void moveWord(int dir, bool select);
    void moveHome(bool select);
    void moveEnd(bool select);
    void selectAll() { selStart_ = 0; selEnd_ = int(input.size()); cursor = int(input.size()); }
    bool hasSelection() const { return selEnd_ > selStart_; }
    std::string selectedInput() const;
    bool copySelection();              // copies input/output selection, or the input/last line
    std::string cutSelection();
    void deleteSelection();
    void clearSelection() { selStart_ = selEnd_ = 0; selAnchor_ = -1; }
    void clearInput() { input.clear(); cursor = 0; selStart_ = selEnd_ = 0; selAnchor_ = -1; }
    void setInput(const std::string& s) { input = s; cursor = int(s.size()); clearSelection(); }

    // Output selection helpers
    bool hasOutputSelection() const;
    void clearOutputSelection();
    std::string selectedOutputText() const;
    void beginOutputSelect(int line, int col);
    void dragOutputSelect(int line, int col);
    void selectWordAt(int line, int col);
    bool selectWordAtPoint(float x, float y);   // double-click / right-click helper

    // Mouse hit-testing uses the layout captured by the last render() call.
    void mousePress(float x, float y);
    void mouseDrag(float x, float y);
    void mouseRelease();
    void mouseWheel(float delta);
    bool hitsInput(float x, float y) const;
    void scrollLines(int n);           // positive = up into the scrollback

    // Rendering (full-screen overlay and the slim top strip).
    void attachText(Text* t) { text_ = t; }
    void render(Renderer& r, Text& text);
    void renderStrip(Renderer& r, Text& text);

    struct Layout {
        float x = 12, y = 0, lineH = 17, fontSize = 13, contentW = 0;
        int first = 0, visible = 0;
        float inputY = 0, inputSize = 16, inputX = 12, inputTop = 0;
        bool valid = false;
    } lay;

private:
    struct Cvar {
        std::string name, value, defaultVal, help;
        bool hasRange = false;
        float minV = 0, maxV = 0;
        bool numeric = false;
    };
    std::map<std::string, Cmd> cmds_;
    std::map<std::string, std::string> helps_;
    std::map<std::string, Cvar> cvars_;
    ArgCompleter argCompleter_;
    Text* text_ = nullptr;

    // Tab completion cycling (repeated Tab steps through the matches).
    std::string tabState_;
    int tabCursor_ = 0;
    std::string tabHead_, tabTail_;
    std::vector<std::string> tabMatches_;
    int tabIndex_ = 0;
    std::vector<ConsoleLine> rawLines_;  // logical (unwrapped) lines, re-wrapped on resize
    static constexpr size_t kRawCap = 900;    // logical-line ring cap
    static constexpr size_t kRawDrop = 300;   // entries dropped in one go when the cap is hit
    void pushRawLine(ConsoleLine&& ln);
    float inputOriginX_ = 12.0f;         // screen x of input byte 0 in the last render
    std::vector<int> shown_;             // output index shown on each visible row
    int selAnchor_ = -1;                 // caret anchor while a selection is active
    int lastWrap_ = -1;

    void rewrapAll();
    void trimOutput();
    float drawCaretLine(Renderer& r, Text& txt, float x0, float y, float size, float W,
                        const Color& bg, const std::string& line, int caret, int selA, int selB);
    int colAtX(int outIdx, float x, float size, float x0) const;
    int inputColAtX(float x) const;
    int outIdxAtY(float y) const;
    void clampCursor();
    void orderedOutputSel(int& l0, int& c0, int& l1, int& c1) const;
};

} // namespace enc
