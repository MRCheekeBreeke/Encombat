#include "menus.hpp"
#include "renderer.hpp"
#include "texture.hpp"
#include "text.hpp"
#include "game.hpp"
#include "globals.hpp"
#include "renderer.hpp"
#include "window.hpp"
#include "log.hpp"
#include <filesystem>

namespace enc {
namespace fs = std::filesystem;

bool Menus::init(const std::string& dataDir, TextureManager& tex, Text& text) {
    dataDir_ = dataDir;
    auto loadArt = [&](const std::string& name) -> unsigned {
        std::string p = dataDir + "/art/" + name;
        if (fs::exists(p)) return tex.loadPNG(p);
        return 0;
    };
    bgSplash_ = loadArt("splash_bg.png");
    bgSpecOps_ = loadArt("specops_bg.png");
    bgCampaign_ = loadArt("campaign_bg.png");
    bgMulti_ = loadArt("multiplayer_bg.png");
    iconSpecOps_ = loadArt("icon_specops.png");
    iconCampaign_ = loadArt("icon_campaign.png");
    iconMulti_ = loadArt("icon_multiplayer.png");
    logo_ = loadArt("logo.png");
    (void)text;
    return true;
}

static const std::map<std::string, std::string> descriptions = {
    {"specops", "Спецоперации — кооперативные задания и одиночные испытания."},
    {"campaign", "Кампания — сюжетная линия. Скоро."},
    {"multiplayer", "Мультиплеер — LAN-матчи и выделенные серверы."},
};

void Menus::show(MenuScreen s) {
    screen_ = s; selected_ = 0;
    hasLayout_ = false;
    itemRects_.clear();
    // Entering Special Operations lands on the mode plate (photo 26): Survival, Tasks,
    // Zombies. The list of the screen stays visible, dimmed, behind the plate.
    specOpsModes_ = (s == MenuScreen::SpecOps);
    modeHover_ = 0;
    refreshDescription();
}

void Menus::refresh(Game& game) { rebuildItems(game); refreshDescription(); }

bool Menus::hasLoadingArt(const std::string& map) const {
    return fs::exists(dataDir_ + "/art/loading_" + map + ".png");
}

// Resolves (and caches) the pre-baked establishing shot of a map. 0 = none: the loading
// screen then falls back to the live map view behind the overlay.
void Menus::showLoading(const std::string& map, TextureManager& tex) {
    loadingMap_ = map;
    screen_ = MenuScreen::Loading;
    loadingArt_ = 0;
    if (!hasLoadingArt(map)) return;
    auto it = loadingArtCache_.find(map);
    if (it != loadingArtCache_.end()) { loadingArt_ = it->second; return; }
    unsigned id = tex.loadPNG(dataDir_ + "/art/loading_" + map + ".png");
    loadingArtCache_[map] = id;
    loadingArt_ = id;
}

void Menus::refreshDescription() {
    static const char* splashKeys[3] = {"specops", "campaign", "multiplayer"};
    if (screen_ == MenuScreen::Splash) {
        currentDesc_ = descriptions.at(splashKeys[std::clamp(selected_, 0, 2)]);
        return;
    }
    if (screen_ == MenuScreen::Loading) { currentDesc_.clear(); return; }
    if (screen_ == MenuScreen::None || selected_ >= int(items_.size())) { currentDesc_.clear(); return; }
    static const std::map<std::string, std::string> help = {
        {"solo", "Одиночная игра на тестовой карте — локальный сервер запускается автоматически."},
        {"mp_start", "Создать LAN-матч на тестовой карте."},
        {"campaign_start", "Новая игра: тестовый уровень кампании."},
        {"settings", "Настройки графики и управления."},
        {"splash", "Вернуться к выбору типа игры."},
        {"quit", "Выйти из игры."},
        {"resume", "Вернуться в бой с того же места."},
    };
    auto it = help.find(items_[selected_].action);
    currentDesc_ = it == help.end() ? "Пункт меню не доступен в текущей сборке MVP." : it->second;
}

void Menus::rebuildItems(Game& game) {
    items_.clear();
    mapList_ = game.world().availableMaps(dataDir_);
    switch (screen_) {
        case MenuScreen::SpecOps:
            items_ = {
                {"Найти LAN", "", false, true},
                {"Прямое подключение (IP)", "", false, true},
                {"", "", true, true},
                {"Одиночная игра", "solo", false, false},
                {"Статистика", "", false, true},
                {"", "", true, true},
                {"Настройки", "settings", false, true},
                {"В главное меню", "splash", false, false},
                {"Выход", "quit", false, false},
            };
            break;
        case MenuScreen::Pause:
            items_ = {
                {"Продолжить", "resume", false, false},
                {"", "", true, true},
                {"Настройки", "", false, true},
                {"В главное меню", "splash", false, false},
                {"Выход из игры", "quit", false, false},
            };
            break;
        case MenuScreen::Campaign:
            items_ = {
                {"Продолжить игру", "", false, !game.hasPlayed()},
                {"Новая игра", "campaign_start", false, false},
                {"", "", true, true},
                {"Выбор уровня", "", false, true},
                {"Статистика", "", false, true},
                {"", "", true, true},
                {"Настройки", "settings", false, true},
                {"В главное меню", "splash", false, false},
                {"Выход", "quit", false, false},
            };
            break;
        case MenuScreen::Multiplayer:
            items_ = {
                {"Создать матч", "mp_start", false, false},
                {"Список серверов", "", false, true},
                {"", "", true, true},
                {"Классы", "", false, true},
                {"Казармы", "", false, true},
                {"Статистика", "", false, true},
                {"", "", true, true},
                {"Настройки", "settings", false, true},
                {"В главное меню", "splash", false, false},
                {"Выход", "quit", false, false},
            };
            break;
        default: break;
    }
    if (selected_ >= int(items_.size())) selected_ = 0;
}


void Menus::layoutItems(float W, float H) {
    layoutW_ = W; layoutH_ = H;
    hasLayout_ = true;
    float s = H / 720.0f;
    itemRects_.clear();
    float panelW = W * 0.36f;
    float y = 96 * s;
    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& it = items_[i];
        if (it.divider) {
            y += 26 * s;
            itemRects_.push_back(Rect{});
            continue;
        }
        itemRects_.push_back(Rect{ panelW - 224 * s, y - 2 * s, 200 * s, 28 * s });
        y += 32 * s;
    }
    for (int i = 0; i < 3; ++i) {
        float tw = W * 0.27f, th = H * 0.26f;
        float tx = W * (0.04f + i * 0.31f), ty = H * 0.43f;
        tileRects_[i] = Rect{ tx, ty, tw, th };
    }
    debugButtonRect_ = Rect{ W - 200 * s, 28 * s, 170 * s, 66 * s };
}

Menus::Hit Menus::hitTest(float mx, float my, float screenW, float screenH) const {
    Hit h;
    if (!hasLayout_ || std::abs(screenW - layoutW_) > 1.0f || std::abs(screenH - layoutH_) > 1.0f) return h;
    auto inside = [&](const Rect& r) {
        return r.w > 0 && r.h > 0 && mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h;
    };
    if (debugOpen_) return h;
    if (screen_ == MenuScreen::Splash) {
        for (int i = 0; i < 3; ++i) if (inside(tileRects_[i])) { h.index = i; h.tile = true; return h; }
        return h;
    }
    if (screen_ == MenuScreen::None || screen_ == MenuScreen::Loading) return h;
    for (size_t i = 0; i < itemRects_.size() && i < items_.size(); ++i) {
        if (items_[i].divider) continue;
        if (inside(itemRects_[i])) { h.index = int(i); return h; }
    }
    return h;
}

void Menus::updateMouse(Input& input, Game& game, float W, float H) {
    float mx = input.mouseX(), my = input.mouseY();
    // Pending click edge is consumed here when it lands on a menu item.
    bool clicked = input.peekMousePressed(MouseBtn::Left);
    if (screen_ == MenuScreen::Splash) {
        if (clicked && mx >= debugButtonRect_.x && mx <= debugButtonRect_.x + debugButtonRect_.w &&
            my >= debugButtonRect_.y && my <= debugButtonRect_.y + debugButtonRect_.h) {
            input.mousePressed(MouseBtn::Left);   // consume
            debugOpen_ = true;
            return;
        }
        Hit hit = hitTest(mx, my, W, H);
        if (hit.tile && hit.index >= 0 && hit.index < 3) {
            selected_ = hit.index;
            mouseHover_ = true;
            if (clicked) {
                input.mousePressed(MouseBtn::Left);   // consume so the next screen does not also click
                static const MenuScreen order[3] = {MenuScreen::SpecOps, MenuScreen::Campaign, MenuScreen::Multiplayer};
                game.showMenu(order[selected_]);
                return;
            }
        }
        refreshDescription();
        return;
    }
    if (screen_ == MenuScreen::None || screen_ == MenuScreen::Loading) return;
    Hit hit = hitTest(mx, my, W, H);
    if (hit.index >= 0 && hit.index < int(items_.size())) {
        if (!items_[hit.index].divider) selected_ = hit.index;
        if (clicked && !items_[hit.index].disabled && !items_[hit.index].divider && !items_[hit.index].action.empty()) {
            input.mousePressed(MouseBtn::Left);   // consume: the click belongs to the menu
            activate(items_[hit.index].action, game);
            return;
        }
    }
    refreshDescription();
}

void Menus::update(Input& input, Game& game) {
    if (screen_ == MenuScreen::None || screen_ == MenuScreen::Loading) return;
    float W = g_renderer ? float(g_renderer->width()) : (g_window ? float(g_window->width()) : 1280.0f);
    float H = g_renderer ? float(g_renderer->height()) : (g_window ? float(g_window->height()) : 720.0f);
    // Rebuild the item list first (the actions depend on game state), then the layout so the
    // hit rectangles always match freshly built items even before the first render.
    refresh(game);
    layoutItems(W, H);
    if (debugOpen_) {
        if (input.pressed(Key::Escape) || input.pressed(Key::F1)) { debugOpen_ = false; return; }
        int count = int(mapList_.size());
        for (int i = 0; i < std::min(count, 9); ++i) {
            if (input.pressed((Key)((int)Key::Num1 + i)) && i < count) {
                game.setReturnScreen(MenuScreen::Splash);
                game.requestMap(mapList_[i], 0.6f);
                debugOpen_ = false; return;
            }
        }
        return;
    }
    if (screen_ == MenuScreen::Loading) {
        // no interaction while the map loads
        return;
    }
    if (screen_ == MenuScreen::Splash) {
        if (input.peekPressed(Key::Escape)) { game.requestQuit(); return; }
        if (input.pressed(Key::F1)) { debugOpen_ = true; return; }
        static const MenuScreen order[3] = {MenuScreen::SpecOps, MenuScreen::Campaign, MenuScreen::Multiplayer};
        if (input.pressed(Key::Left)) selected_ = (selected_ + 2) % 3;
        if (input.pressed(Key::Right)) selected_ = (selected_ + 1) % 3;
        if (input.pressed(Key::Enter)) {
            game.showMenu(order[selected_]);
            return;
        }
        updateMouse(input, game, W, H);
        refreshDescription();
        return;
    }

    if (input.pressed(Key::F1)) { debugOpen_ = true; return; }
    if (screen_ == MenuScreen::SpecOps && specOpsModes_) { updateModePlate(input, game, W, H); return; }
    if (input.pressed(Key::Escape)) {
        if (screen_ == MenuScreen::Pause) { game.showMenu(MenuScreen::None); return; }
        if (game.world().loaded()) { game.leaveToMenu(); return; }
        show(MenuScreen::Splash); return;
    }
    if (!items_.empty() && input.pressed(Key::Up)) {
        do { selected_ = (selected_ - 1 + int(items_.size())) % int(items_.size()); }
        while (!items_.empty() && items_[selected_].divider);
    }
    if (!items_.empty() && input.pressed(Key::Down)) {
        do { selected_ = (selected_ + 1) % int(items_.size()); }
        while (!items_.empty() && items_[selected_].divider);
    }
    if (input.pressed(Key::Enter)) {
        if (!items_.empty() && !items_[selected_].disabled && !items_[selected_].action.empty())
            activate(items_[selected_].action, game);
        return;
    }
    updateMouse(input, game, W, H);
    refreshDescription();
}

void Menus::activate(const std::string& action, Game& game) {
    if (action == "survival") {
        // Mode plate -> Survival: the town map in survival mode, through the loading screen.
        game.setReturnScreen(MenuScreen::SpecOps);
        closeModePlate();
        game.startSurvival();
    } else if (action == "solo" || action == "mp_start" || action == "campaign_start") {
        // Remember the mode menu this level was launched from: leaving the level returns here.
        game.setReturnScreen(screen_);
        game.requestMap(mapList_.empty() ? "proving_ground" : mapList_[0], 0.6f);
    } else if (action == "splash") {
        // "В главное меню" from a mode submenu returns to THAT mode's menu if a level is
        // still loaded behind it; from the pause menu it leaves the level completely
        // (world unloaded, ambience stopped) and goes back to the mode it was started from.
        if (screen_ == MenuScreen::Pause) {
            game.leaveToMenu();
        } else {
            show(MenuScreen::Splash);
        }
    } else if (action == "back") {
        show(screen_ == MenuScreen::Pause ? MenuScreen::Pause : MenuScreen::Splash);
    } else if (action == "levels") {
        debugOpen_ = true;
    } else if (action == "quit") {
        game.requestQuit();
    } else if (action == "settings") {
        game.console().execute("help");
    } else if (action == "resume") {
        game.showMenu(MenuScreen::None);
    }
}

// ------------------------------------------------------------------ SpecOps mode plate
// Photo 26: a centred dark plate titled "ВЫБЕРИТЕ РЕЖИМ ИГРЫ" over three wide banner rows
// (art strip + caption bottom-left). Survival is the only enabled row; Tasks and Zombies are
// drawn dimmed with a ЗАБЛОКИРОВАНО tag and cannot be activated.
void Menus::updateModePlate(Input& input, Game& game, float W, float H) {
    (void)W; (void)H;
    if (input.pressed(Key::Escape)) {
        // Back to the splash: the mode plate is the top of the SpecOps menu.
        if (game.world().loaded()) { game.leaveToMenu(); return; }
        show(MenuScreen::Splash);
        return;
    }
    if (input.pressed(Key::Up)) modeHover_ = (modeHover_ + 2) % 3;
    if (input.pressed(Key::Down)) modeHover_ = (modeHover_ + 1) % 3;
    // Mouse hover + click on an enabled banner.
    float mx = input.mouseX(), my = input.mouseY();
    bool clicked = input.peekMousePressed(MouseBtn::Left);
    for (int i = 0; i < 3; ++i) {
        const ModeBanner& b = modeRects_[i];
        if (b.w <= 0 || b.h <= 0) continue;
        if (mx >= b.x && mx <= b.x + b.w && my >= b.y && my <= b.y + b.h) {
            modeHover_ = i;
            if (clicked && b.enabled) {
                input.mousePressed(MouseBtn::Left);   // consume: the click belongs to the menu
                activate("survival", game);
                return;
            }
        }
    }
    if (input.pressed(Key::Enter)) {
        if (modeHover_ == 0) { activate("survival", game); return; }
    }
}

void Menus::renderModePlate(Renderer& r, Text& text, float now) {
    (void)now;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.93f, 0.95f, 0.95f), lime(0.55f, 0.87f, 0.28f), dim(0.55f, 0.58f, 0.58f);
    // Plate geometry: centred, 58 % of the width, three 15 %-height banner rows.
    float pw = W * 0.58f, px = (W - pw) * 0.5f;
    float headH = 34 * s;
    float bh = H * 0.14f, gap = 6 * s, foot = 22 * s;
    float py = H * 0.5f - (headH + 3 * bh + 2 * gap + foot) * 0.5f;
    // Dimmed backdrop + plate shadow frame.
    r.drawRect2D(0, 0, W, H, Color(0.01f, 0.015f, 0.018f, 0.55f));
    float plateH = headH + 3 * bh + 2 * gap + foot;
    r.drawRect2D(px - 10 * s, py - 10 * s, pw + 20 * s, plateH + 20 * s, Color(0.02f, 0.028f, 0.03f, 0.92f));
    r.drawRectOutline2D(px - 10 * s, py - 10 * s, pw + 20 * s, plateH + 20 * s, Color(0.45f, 0.55f, 0.45f, 0.5f), 1 * s);
    // Header strip.
    r.drawRect2D(px, py, pw, headH, Color(0.13f, 0.15f, 0.15f, 1.0f));
    r.drawRect2D(px, py + headH - 1.5f * s, pw, 1.5f * s, lime);
    text.drawCentered(r, W * 0.5f, py + 5 * s, "ВЫБЕРИТЕ РЕЖИМ ИГРЫ", 19 * s, white);
    // Banner rows. Art: reuse the existing mode backdrops as their strips (no new art needed
    // for the plate; the survival row uses the desert map key art once it exists, otherwise
    // the SpecOps backdrop). Titles from the reference: ВЫЖИВАНИЕ / ЗАДАНИЯ / ХАОС -> здесь
    // «Выживание» / «Оперативные Задачи» / «Зомби» (as the design asks).
    const char* titles[3] = {"ВЫЖИВАНИЕ", "ОПЕРАТИВНЫЕ ЗАДАЧИ", "ЗОМБИ"};
    const bool enabled[3] = {true, false, false};
    unsigned strip[3] = {bgSpecOps_, bgMulti_, bgCampaign_};
    for (int i = 0; i < 3; ++i) {
        float by = py + headH + gap + i * (bh + gap);
        ModeBanner& b = modeRects_[i];
        b = ModeBanner{ px, by, pw, bh, enabled[i] };
        bool hot = (i == modeHover_) && enabled[i];
        // Strip: crop a wide slice out of the 16:9 backdrop (top band) so it reads as a
        // cinematic banner rather than a squeezed image.
        r.drawRect2D(px, by, pw, bh, Color(0.05f, 0.06f, 0.065f, 1.0f));
        if (strip[i]) {
            float v0 = 0.10f + 0.22f * i, v1 = v0 + 0.34f;
            float u0 = 0.05f + 0.12f * i, u1 = 0.95f - 0.12f * i;
            r.drawImageUV2D(px, by, pw, bh, strip[i], u0, v0, u1, v1,
                            enabled[i] ? Color(0.95f, 0.95f, 0.95f, 1.0f) : Color(0.62f, 0.64f, 0.66f, 1.0f));
        }
        // Darken the strip a bit; brighter on hover.
        r.drawRect2D(px, by, pw, bh, enabled[i] ? Color(0.0f, 0.0f, 0.0f, hot ? 0.28f : 0.42f)
                                                 : Color(0.0f, 0.0f, 0.0f, 0.40f));
        // Soft dark band behind the caption so it reads over any strip.
        r.drawGradientH2D(px, by + bh - 46 * s, pw * 0.45f, 46 * s,
                          Color(0.0f, 0.0f, 0.0f, 0.0f), Color(0.0f, 0.0f, 0.0f, 0.55f));
        text.draw(r, px + 14 * s, by + bh - 30 * s, titles[i], 21 * s,
                  enabled[i] ? (hot ? Color(1.0f, 1.0f, 1.0f) : white) : Color(0.52f, 0.54f, 0.56f));
        if (!enabled[i]) {
            // Locked: red ЗАБЛОКИРОВАНО tag on the right and a cross-hatch outline.
            text.drawRight(r, px + pw - 14 * s, by + bh - 26 * s, "ЗАБЛОКИРОВАНО", 13 * s, Color(0.85f, 0.30f, 0.25f));
            r.drawRectOutline2D(px, by, pw, bh, Color(0.40f, 0.22f, 0.20f, 0.55f), 1 * s);
        } else {
            r.drawRectOutline2D(px, by, pw, bh, hot ? lime : Color(0.55f, 0.60f, 0.55f, 0.55f), hot ? 2 * s : 1 * s);
            if (hot) {
                r.drawRect2D(px - 7 * s, by + 6 * s, 3 * s, bh - 12 * s, lime);
                text.drawRight(r, px + pw - 14 * s, by + bh - 26 * s, "ENTER / ЛКМ", 12 * s, lime);
            }
        }
    }
    text.drawCentered(r, W * 0.5f, py + headH + 3 * bh + 2 * gap + 6 * s,
                      "«Выживание» — старт карты «Арабский город». Остальные режимы появятся позже.", 11 * s, dim);
}

// Loading overlay: the live map view is behind; a black gradient covers the left half and
// fades to transparent at mid-screen, with the map name above a progress bar on the left.
void Menus::renderLoading(Renderer& r, Text& text, float now) {
    (void)now;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    // Pre-baked establishing shot of THIS map (data/art/loading_<map>.png): a staged,
    // HUD-less overview rendered offline as a static texture, one per map. It covers the
    // screen (cropped to fill, never stretched) with a slight darkening so the UI reads.
    if (loadingArt_) {
        float ar = W / std::max(1.0f, H);
        float texAr = 16.0f / 9.0f;
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (ar > texAr) {                      // window wider than the art: crop top/bottom
            float keep = texAr / ar;
            v0 = (1.0f - keep) * 0.5f; v1 = 1.0f - v0;
        } else if (ar < texAr) {               // window taller: crop left/right
            float keep = ar / texAr;
            u0 = (1.0f - keep) * 0.5f; u1 = 1.0f - u0;
        }
        r.drawImageUV2D(0, 0, W, H, loadingArt_, u0, v0, u1, v1, Color(0.92f, 0.92f, 0.92f, 1.0f));
        // Soft vignette bars: a full-width darkening keeps the shot moody, then the left
        // ramp carries the text block.
        r.drawRect2D(0, 0, W, H, Color(0.015f, 0.02f, 0.022f, 0.30f));
    }
    // Black at the left edge, feathering to fully transparent at mid-screen. Two smooth
    // passes: a solid-to-soft ramp plus a short alpha ramp so the falloff is not linear.
    r.drawGradientH2D(0, 0, W * 0.5f, H, Color(0.008f, 0.01f, 0.012f, 0.97f), Color(0.008f, 0.01f, 0.012f, 0.0f));
    r.drawGradientH2D(0, 0, W * 0.28f, H, Color(0.008f, 0.01f, 0.012f, 0.55f), Color(0.008f, 0.01f, 0.012f, 0.0f));
    // corner tag
    text.draw(r, 28 * s, 24 * s, "ENCOMBAT", 24 * s, Color(0.93f, 0.95f, 0.95f, 0.92f));
    text.draw(r, 30 * s, 58 * s, "TACTICAL OPERATIONS // 2082", 13 * s, Color(0.55f, 0.87f, 0.28f, 0.9f));
    // map name above the bar
    std::string nm = loadingMap_;
    for (auto& ch : nm) if (ch == '_') ch = ' ';
    for (auto& ch : nm) ch = (char)std::toupper((unsigned char)ch);
    text.draw(r, 44 * s, H - 150 * s, nm, 30 * s, Color(0.93f, 0.95f, 0.95f, 1.0f));
    text.draw(r, 46 * s, H - 112 * s, "ЗАГРУЗКА УРОВНЯ", 14 * s, Color(0.55f, 0.87f, 0.28f, 0.95f));
    // progress bar
    float bx = 46 * s, by = H - 88 * s, bw = W * 0.30f, bh = 6 * s;
    r.drawRect2D(bx, by, bw, bh, Color(0.10f, 0.11f, 0.12f, 0.85f));
    r.drawRectOutline2D(bx, by, bw, bh, Color(0.45f, 0.5f, 0.48f, 0.55f), 1 * s);
    float p = loadingProgress_;
    if (p > 0.0f) r.drawRect2D(bx, by, bw * p, bh, Color(0.55f, 0.87f, 0.28f, 0.95f));
    r.drawRect2D(bx + bw * p - 1.0f * s, by - 4 * s, 2 * s, bh + 8 * s, Color(0.75f, 0.95f, 0.55f, 0.9f));
    text.draw(r, bx, by + 14 * s, std::to_string(int(p * 100.0f + 0.5f)) + " %", 14 * s,
              Color(0.70f, 0.74f, 0.74f, 0.92f));
}

void Menus::render(Renderer& r, TextureManager& tex, Text& text, float now) {
    if (screen_ == MenuScreen::None) return;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.93f,0.95f,0.95f), lime(0.55f,0.87f,0.28f), dim(0.55f,0.58f,0.58f);
    layoutItems(W, H);

    if (screen_ == MenuScreen::Pause) {
        // Translucent pause overlay drawn on top of the frozen game frame.
        r.drawRect2D(0, 0, W, H, Color(0.01f, 0.02f, 0.02f, 0.55f));
        float panelW = W * 0.36f;
        r.drawRect2D(0, 0, panelW, H, Color(0.03f,0.04f,0.04f,0.80f));
        r.drawRect2D(panelW, 0, 1.5f*s, H, Color(0.7f,0.8f,0.7f,0.3f));
        text.drawRight(r, panelW - 24*s, 32*s, "ПАУЗА", 26*s, white);
        r.drawRect2D(panelW - 220*s, 74*s, 196*s, 1*s, Color(0.6f,0.7f,0.6f,0.5f));
        float y = 96*s;
        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& it = items_[i];
            if (it.divider) {
                r.drawRect2D(panelW - 220*s, y + 8*s, 196*s, 1*s, Color(0.5f,0.6f,0.5f,0.35f));
                y += 26*s;
                continue;
            }
            bool sel = int(i) == selected_;
            if (sel) {
                r.drawRect2D(panelW - 224*s, y - 2*s, 200*s, 28*s, Color(0.35f,0.55f,0.18f,0.28f));
                r.drawRect2D(panelW - 224*s, y - 2*s, 3*s, 28*s, lime);
            }
            text.drawRight(r, panelW - 28*s, y + 2*s, it.label, 17*s,
                           it.disabled ? dim : (sel ? white : Color(0.78f,0.80f,0.80f)));
            y += 32*s;
        }
        text.draw(r, panelW + 28*s, H - 100*s, currentDesc_, 15*s, white);
        text.draw(r, panelW + 28*s, H - 36*s, "ESC — ПРОДОЛЖИТЬ   •   ЛКМ / ENTER — ВЫБРАТЬ", 11*s, dim);
        return;
    }

    unsigned bg = bgSplash_;
    if (screen_ == MenuScreen::SpecOps) bg = bgSpecOps_;
    else if (screen_ == MenuScreen::Campaign) bg = bgCampaign_;
    else if (screen_ == MenuScreen::Multiplayer) bg = bgMulti_;
    r.drawGradient2D(0, 0, W, H, Color(0.10f,0.11f,0.11f), Color(0.02f,0.03f,0.03f));
    if (bg) r.drawImage2D(0, 0, W, H, bg, Color(0.78f,0.78f,0.78f,1.0f));
    r.drawRect2D(0, 0, W, H, Color(0.0f,0.0f,0.0f,0.35f));

    if (debugOpen_) {
        r.drawRect2D(W*0.2f, H*0.15f, W*0.6f, H*0.7f, Color(0.03f,0.05f,0.05f,0.95f));
        r.drawRectOutline2D(W*0.2f, H*0.15f, W*0.6f, H*0.7f, lime, 2*s);
        text.drawCentered(r, W*0.5f, H*0.18f, "ТЕСТОВЫЕ УРОВНИ (F1 / ESC)", 20*s, lime);
        for (size_t i = 0; i < mapList_.size() && i < 9; ++i) {
            text.draw(r, W*0.24f, H*0.25f + i * 38*s, std::to_string(i+1) + "  " + mapList_[i], 18*s, white);
        }
        return;
    }

    if (screen_ == MenuScreen::Splash) {
        // Top bar (mockup photo 4)
        r.drawRect2D(0, H * 0.395f, W, 1.5f*s, Color(0.85f,0.9f,0.85f,0.45f));
        r.drawRect2D(0, H * 0.715f, W, 1.5f*s, Color(0.85f,0.9f,0.85f,0.45f));
        // Logo top-left
        if (logo_) r.drawImage2D(30*s, 28*s, 330*s, 180*s, logo_);
        else {
            text.draw(r, 40*s, 48*s, "ENCOMBAT", 58*s, white);
            text.draw(r, 42*s, 118*s, "TACTICAL OPERATIONS // 2082", 14*s, lime);
            r.drawRect2D(40*s, 145*s, 240*s, 3*s, lime);
        }
        // Debug level select button top-right
        r.drawRect2D(W - 200*s, 28*s, 170*s, 66*s, Color(0.05f,0.07f,0.07f,0.8f));
        r.drawRectOutline2D(W - 200*s, 28*s, 170*s, 66*s, dim, 1*s);
        text.drawCentered(r, W - 115*s, 38*s, "ТЕСТ УРОВНЕЙ", 12*s, white);
        text.drawCentered(r, W - 115*s, 60*s, "F1", 14*s, lime);

        // Three mode tiles (icons + labels)
        const unsigned icons[3] = {iconSpecOps_, iconCampaign_, iconMulti_};
        const char* titles[3] = {"СПЕЦОПЕРАЦИИ", "КАМПАНИЯ", "МУЛЬТИПЛЕЕР"};
        const MenuScreen mode[3] = {MenuScreen::SpecOps, MenuScreen::Campaign, MenuScreen::Multiplayer};
        for (int i = 0; i < 3; ++i) {
            float tw = W * 0.27f, th = H * 0.26f;
            float tx = W * (0.04f + i * 0.31f), ty = H * 0.43f;
            bool active = (i == selected_);
            bool locked = (i == 1);
            r.drawRect2D(tx, ty, tw, th, active ? Color(0.12f,0.17f,0.10f,0.90f) : Color(0.04f,0.05f,0.05f,0.78f));
            r.drawRectOutline2D(tx, ty, tw, th, active ? lime : Color(0.6f,0.65f,0.6f,0.55f), active ? 2*s : 1*s);
            if (icons[i]) r.drawImage2D(tx + tw*0.5f - 46*s, ty + 18*s, 92*s, 92*s, icons[i],
                                        locked ? Color(0.35f,0.35f,0.35f,1) : Color(1,1,1,1));
            text.drawCentered(r, tx + tw*0.5f, ty + th - 58*s, titles[i], 19*s, active ? white : Color(0.75f,0.78f,0.78f));
            if (locked) text.drawCentered(r, tx + tw*0.5f, ty + th - 30*s, "ЗАБЛОКИРОВАНА", 14*s, Color(0.85f,0.30f,0.25f));
        }
        // Description bar
        r.drawRect2D(W*0.22f, H*0.77f, W*0.56f, 66*s, Color(0.02f,0.03f,0.03f,0.82f));
        r.drawRectOutline2D(W*0.22f, H*0.77f, W*0.56f, 66*s, dim, 1*s);
        text.drawCentered(r, W*0.5f, H*0.79f, currentDesc_, 15*s, white);
        text.drawCentered(r, W*0.5f, H*0.94f, "ENTER / ЛКМ — ВЫБОР   •   F1 — ТЕСТОВЫЕ УРОВНИ", 11*s, dim);
        (void)mode; (void)now;
        return;
    }

    // Sub-menu (photo 3 style: left column list, right description)
    float panelW = W * 0.36f;
    r.drawRect2D(0, 0, panelW, H, Color(0.03f,0.04f,0.04f,0.88f));
    r.drawRect2D(panelW, 0, 1.5f*s, H, Color(0.7f,0.8f,0.7f,0.3f));
    const char* header = screen_ == MenuScreen::SpecOps ? "СПЕЦОПЕРАЦИИ" :
                         (screen_ == MenuScreen::Campaign ? "КАМПАНИЯ" : "МУЛЬТИПЛЕЕР");
    text.drawRight(r, panelW - 24*s, 32*s, header, 26*s, white);
    r.drawRect2D(panelW - 220*s, 74*s, 196*s, 1*s, Color(0.6f,0.7f,0.6f,0.5f));

    float y = 96*s;
    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& it = items_[i];
        if (it.divider) {
            r.drawRect2D(panelW - 220*s, y + 8*s, 196*s, 1*s, Color(0.5f,0.6f,0.5f,0.35f));
            y += 26*s;
            continue;
        }
        bool sel = int(i) == selected_;
        if (sel) {
            r.drawRect2D(panelW - 224*s, y - 2*s, 200*s, 28*s, Color(0.35f,0.55f,0.18f,0.22f));
            r.drawRect2D(panelW - 224*s, y - 2*s, 3*s, 28*s, lime);
        }
        text.drawRight(r, panelW - 28*s, y + 2*s, it.label, 17*s,
                       it.disabled ? dim : (sel ? white : Color(0.78f,0.80f,0.80f)));
        y += 32*s;
    }
    text.draw(r, panelW + 28*s, H - 100*s, currentDesc_, 15*s, white);
    text.draw(r, panelW + 28*s, H - 36*s, "ENTER / ЛКМ — ВЫБРАТЬ   •   ESC — НАЗАД   •   F1 — УРОВНИ", 11*s, dim);
    text.drawRight(r, W - 24*s, H - 36*s, "1.9.461 // 2082", 11*s, Color(0.7f,0.72f,0.72f,0.5f));
    // Special Operations opens on the mode plate (photo 26): three banner rows over the
    // dimmed menu list. Survival starts the town; the other two modes are locked.
    if (screen_ == MenuScreen::SpecOps && specOpsModes_) renderModePlate(r, text, now);
}

} // namespace enc
