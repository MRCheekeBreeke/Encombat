#pragma once
#include "common.hpp"
#include "input.hpp"

namespace enc {

enum class MenuScreen { Splash, SpecOps, Campaign, Multiplayer, None };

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
    void render(class Renderer& r, class TextureManager& tex, class Text& text, float now);
    void show(MenuScreen s);
    MenuScreen screen() const { return screen_; }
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
    void rebuildItems(class Game& game);
    void refreshDescription();
    void activate(const std::string& action, class Game& game);
};

} // namespace enc
