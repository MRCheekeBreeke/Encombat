#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class MenuScreen { Splash, SpecOps, Campaign, Multiplayer, Loading, Pause, None };

struct MenuItem {
    std::string label;
    std::string action;
    bool divider = false;
    bool disabled = false;
    bool visible = true;
};

class Menus {
public:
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
    // Loading screen: the level's own world is rendered behind, a black gradient grows from
    // the left edge to mid-screen and fades to transparent, and the map name sits above a
    // progress bar on the left.
    void showLoading(const std::string& map) { loadingMap_ = map; screen_ = MenuScreen::Loading; }
    void setLoadingProgress(float p) { loadingProgress_ = p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p); }
    // Draws only the loading overlay (gradient + map name + bar) over the live map view.
    void renderLoading(class Renderer& r, class Text& text, float now);
    bool isSplash() const { return screen_ == MenuScreen::Splash; }
    void refresh(class Game& game);
    const std::string& description() const { return currentDesc_; }
private:
    MenuScreen screen_ = MenuScreen::Splash;
    int selected_ = 0;
    std::vector<MenuItem> items_;
    std::string currentDesc_;
    bool debugOpen_ = false;
    std::vector<std::string> mapList_;
    std::string dataDir_;
    unsigned bgSplash_ = 0, bgSpecOps_ = 0, bgCampaign_ = 0, bgMulti_ = 0;
    unsigned iconSpecOps_ = 0, iconCampaign_ = 0, iconMulti_ = 0;
    unsigned logo_ = 0;
    std::string loadingMap_;
    float loadingProgress_ = 0.0f;
    // Item rectangles for the current screen, recomputed every frame in render() so mouse
    // hit testing always matches what is actually drawn (any resolution).
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };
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
