#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class MenuScreen { Splash, SpecOps, Campaign, Multiplayer, Loading, Pause, Settings, Survival, None };

// Game mode of the loaded level. The SpecOps menu leads into the survival map; the other
// two special-operations modes (tasks, zombies) are announced but disabled for now.
enum class GameMode { Survival, Ops, Zombies };
inline const char* gameModeName(GameMode m) {
    switch (m) {
        case GameMode::Survival: return "ВЫЖИВАНИЕ";
        case GameMode::Ops:      return "ОПЕРАТИВНЫЕ ЗАДАЧИ";
        case GameMode::Zombies:  return "ЗОМБИ";
    }
    return "";
}

struct MenuItem {
    std::string label;
    std::string action;
    bool divider = false;
    bool disabled = false;
    bool visible = true;
};

class Menus {
public:
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };
    bool init(const std::string& dataDir, class TextureManager& tex, class Text& text);
    void update(Input& input, class Game& game);
    // Mouse hit testing in screen pixels. Returns true when the pointer is over a selectable
    // item (so the caller can keep hover working while the cursor is free).
    struct Hit { int index = -1; bool tile = false; };
    Hit hitTest(float mx, float my, float screenW, float screenH) const;
    bool isPause() const { return screen_ == MenuScreen::Pause; }
    void render(class Renderer& r, class TextureManager& tex, class Text& text, float now);
    // Translucent pause menu drawn on top of the frozen game frame.
    void renderPause(class Renderer& r, class TextureManager& tex, class Text& text, float now) { render(r, tex, text, now); }
    void show(MenuScreen s);
    MenuScreen screen() const { return screen_; }
    // Loading screen: a pre-baked establishing shot of the map (`data/art/loading_<map>.png`)
    // fills the screen, with a gradient ramp on the left, the map name and a progress bar.
    // Maps without art fall back to the live map view behind the overlay.
    void showLoading(const std::string& map, class TextureManager& tex);
    void setLoadingProgress(float p) { loadingProgress_ = p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p); }
    // Draws the loading overlay: the map's own art (when present) or just the ramp over the
    // live map view, plus the map name and the progress bar.
    void renderLoading(class Renderer& r, class Text& text, float now);
    // True when a pre-baked background exists for this map (used by tests).
    bool hasLoadingArt(const std::string& map) const;
    // True when the currently shown loading screen draws its own opaque background (so the
    // live map behind it is hidden). Tests use it to check the art actually reaches the UI.
    bool loadingArtActive() const { return loadingArt_ != 0; }
    // SpecOps mode plate (photo 26): open state and the highlighted banner (0..2). Read by
    // input code and tests; the plate itself is driven inside update()/render().
    bool modePlateOpen() const { return specOpsModes_; }
    int modeHoverIndex() const { return modeHover_; }
    // Banner hit-rect of the mode plate (layout of the last render), for mouse hit tests.
    bool modeBannerEnabled(int i) const { return i >= 0 && i < 3 && modeRects_[i].enabled; }
    Rect modeBannerRect(int i) const { return (i >= 0 && i < 3) ? Rect{modeRects_[i].x, modeRects_[i].y, modeRects_[i].w, modeRects_[i].h} : Rect{}; }
    Rect splashTileRect(int i) const { return (i >= 0 && i < 3) ? tileRects_[i] : Rect{}; }
    // True when banner i has its own background art loaded (data/art/mode_*.png).
    bool modeArtLoaded(int i) const { return i >= 0 && i < 3 && modeArt_[i] != 0; }
    // Greyscale copies used while a banner / splash tile is NOT under the cursor: the mode
    // banners and the splash tiles are colour art that only shows its colour when hovered.
    bool modeArtGrayLoaded(int i) const { return i >= 0 && i < 3 && modeGray_[i] != 0; }
    // Splash tiles (data/art/tile_*.png): full-bleed B&W + accent backdrops that replaced
    // the three old icon_*.png (removed). At rest the screens draw their greyscale copies;
    // the pointer over a tile (or a mode banner) restores the native colour art.
    bool tileArtLoaded(int i) const { return i >= 0 && i < 3 && tileArt_[i] != 0; }
    bool tileGrayLoaded(int i) const { return i >= 0 && i < 3 && tileGray_[i] != 0; }
    // ---- Survival map list (photo 27) ---------------------------------------------------
    // Opened from the SpecOps mode plate («ВЫЖИВАНИЕ» + Enter). Left column: the survival
    // map names; right panel: art, description, difficulty, best wave and a leaderboard
    // stub. Playable rows carry a map key; the rest are locked placeholders (no map yet).
    struct SurvivalEntry {
        const char* map;         // map key ("arab_town"); empty string = locked placeholder
        const char* title;       // list caption / panel header
        const char* desc;        // one-line panel description
        const char* difficulty;  // «Легко» / «Средне» / «Тяжело»
    };
    static int survivalCount();                          // 16 rows like the reference
    static const SurvivalEntry& survivalEntry(int i);    // clamped
    bool survivalListOpen() const { return screen_ == MenuScreen::Survival; }
    int survivalSelected() const { return survivalSel_; }
    bool survivalRowEnabled(int i) const;                // row i starts a real map
    Rect survivalRowRect(int i) const { return (i >= 0 && i < int(survivalRects_.size())) ? survivalRects_[size_t(i)] : Rect{}; }
    int survivalPickedIndex() const { return survivalPicked_; }   // last row Enter/click launched
    bool survivalRowHoverMouse(int i) const { return i >= 0 && i == survivalHoverMouse_; }
    static int survivalProfileLevel() { return 39; }     // «Ваш уровень: 39»
    // Best wave per map (0 = no run recorded yet); Game reports finished runs.
    int survivalBestWave(const std::string& map) const;
    void noteSurvivalWave(const std::string& map, int wave);
    int splashHoverTile() const { return hoverTile_; }          // -1 = pointer over nothing
    int modeHoverMouseIndex() const { return modeHoverMouse_; } // -1 = pointer over nothing
    bool tileShowsColour(int i) const { return i == hoverTile_; }
    bool modeBannerShowsColour(int i) const { return i == modeHoverMouse_; }
    bool isSplash() const { return screen_ == MenuScreen::Splash; }
    void refresh(class Game& game);
    const std::string& description() const { return currentDesc_; }
    // ---- Settings screen (Дисплей / Графика / Звук / Управление / Прочее) --------------
    // Reachable from every mode menu, the splash (F2 / кнопка) and the pause menu. Each row
    // is bound to a console cvar: applying it goes through Game::setSetting(), which writes
    // the cvar (so applyCvars() pushes it into the engine immediately) and remembers it in
    // config.ini ([cvars]) for the next launch.
    bool settingsOpen() const { return screen_ == MenuScreen::Settings; }
    int settingsSection() const { return settingsSection_; }
    int settingsRowCount() const;              // rows of the current section
    int settingsSelectedRow() const { return settingsSel_; }
    int settingsScroll() const { return settingsScroll_; }
    int settingsVisibleRows() const { return settingsVisibleRows_; }
    static int settingSectionCount();          // 5
    static const char* settingSectionName(int sec);
    static int settingRowCountStatic(int sec);
    static std::string settingRowLabel(int sec, int row);
    static std::string settingRowCvar(int sec, int row);
    // Opens the settings screen from wherever the menu currently is (remembers the screen
    // it returns to on Escape).
    void openSettings(class Game& game);
private:
    MenuScreen screen_ = MenuScreen::Splash;
    int selected_ = 0;
    std::vector<MenuItem> items_;
    std::string currentDesc_;
    bool debugOpen_ = false;
    std::vector<std::string> mapList_;
    std::string dataDir_;
    unsigned bgSplash_ = 0, bgSpecOps_ = 0, bgCampaign_ = 0, bgMulti_ = 0;
    // Per-banner backgrounds of the SpecOps mode plate (data/art/mode_*.png). 0 = fall
    // back to a crop of the corresponding menu backdrop.
    unsigned modeArt_[3] = {0, 0, 0};
    unsigned modeGray_[3] = {0, 0, 0};          // greyscale copies, shown until hovered
    // Splash mode tiles (data/art/tile_*.png): B&W + accent backdrops drawn whole inside the
    // tile, plus their greyscale copies shown until the pointer is over them.
    unsigned tileArt_[3] = {0, 0, 0};
    unsigned tileGray_[3] = {0, 0, 0};
    int hoverTile_ = -1;                           // splash tile under the pointer (-1 = none)
    int modeHoverMouse_ = -1;                      // mode banner under the pointer (-1 = none)
    unsigned logo_ = 0;
    std::string loadingMap_;
    unsigned loadingArt_ = 0;                      // data/art/loading_<map>.png (0 = none)
    std::map<std::string, unsigned> loadingArtCache_;   // map name -> art texture (loaded lazily)
    float loadingProgress_ = 0.0f;
    // SpecOps mode plate: the three mode banners (survival active, the rest locked).
    struct ModeBanner { float x = 0, y = 0, w = 0, h = 0; bool enabled = false; };
    ModeBanner modeRects_[3];
    bool specOpsModes_ = false;                    // the mode plate is open over the SpecOps list
    int modeHover_ = 0;
    // Settings screen state: which screen Escape returns to, the active section (tab), the
    // highlighted row, the scroll offset and the hit rectangles of the last layout pass.
    MenuScreen settingsReturn_ = MenuScreen::Splash;
    int settingsSection_ = 0;
    int settingsSel_ = 0;
    int settingsScroll_ = 0;
    int settingsVisibleRows_ = 12;
    std::vector<Rect> settingRowRects_;            // one per row of the current section
    std::vector<Rect> settingChipRects_;           // value chip of each row (sliders are dragged)
    Rect settingsTabRects_[5];
    Rect settingsBackRect_;
    Rect settingsResetRect_;
    Rect settingsButtonRect_;                      // splash: the "НАСТРОЙКИ" button
    int settingsDragRow_ = -1;                     // slider being dragged with the mouse
    float settingsNotice_ = 0.0f;                  // seconds left for the "сброшено" note
    class Game* lastGame_ = nullptr;               // set in refresh(): render() reads cvars from it
    void layoutSettings(float W, float H);
    void updateSettings(Input& input, class Game& game, float W, float H);
    void renderSettings(class Renderer& r, class Text& text, float now);
    void adjustSetting(class Game& game, int row, int dir);
    void activateSetting(class Game& game, int row, float chipFrac);
    void resetSettings(class Game& game);
    void fillSettingRects();
    void openModePlate() { specOpsModes_ = true; modeHover_ = 0; }
    void closeModePlate() { specOpsModes_ = false; }
    void renderModePlate(class Renderer& r, class Text& text, float now);
    void updateModePlate(Input& input, class Game& game, float W, float H);
    // Survival map list state (photo 27): selected row, per-row hit rects of the last
    // render, the row the pointer is over and the last launched row.
    int survivalSel_ = 0;
    int survivalHoverMouse_ = -1;
    int survivalPicked_ = -1;
    std::vector<Rect> survivalRects_;
    std::map<std::string, int> survivalWaves_;      // map key -> best wave
    std::map<std::string, unsigned> survivalArt_;   // map key -> loading art (cached)
    void updateSurvivalList(Input& input, class Game& game, float W, float H);
    void renderSurvivalList(class Renderer& r, class TextureManager& tex, class Text& text, float now);
    // Item rectangles for the current screen, recomputed every frame in render() so mouse
    // hit testing always matches what is actually drawn (any resolution).
    std::vector<Rect> itemRects_;
    Rect tileRects_[3];
    Rect debugButtonRect_;
    float layoutW_ = 1280, layoutH_ = 720;
    bool hasLayout_ = false;
    void layoutItems(float W, float H);
    void updateMouse(Input& input, class Game& game, float W, float H);
    bool mouseHover_ = false;
    void rebuildItems(class Game& game);
    void refreshDescription();
    void activate(const std::string& action, class Game& game);
};

} // namespace enc
