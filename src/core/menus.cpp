#include "menus.hpp"
#include "renderer.hpp"
#include "texture.hpp"
#include "text.hpp"
#include "game.hpp"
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
    refreshDescription();
}

void Menus::refresh(Game& game) { rebuildItems(game); refreshDescription(); }

void Menus::refreshDescription() {
    static const char* splashKeys[3] = {"specops", "campaign", "multiplayer"};
    if (screen_ == MenuScreen::Splash) {
        currentDesc_ = descriptions.at(splashKeys[std::clamp(selected_, 0, 2)]);
        return;
    }
    if (screen_ == MenuScreen::None || selected_ >= int(items_.size())) { currentDesc_.clear(); return; }
    static const std::map<std::string, std::string> help = {
        {"solo", "Одиночная игра на тестовой карте — локальный сервер запускается автоматически."},
        {"mp_start", "Создать LAN-матч на тестовой карте."},
        {"campaign_start", "Новая игра: тестовый уровень кампании."},
        {"settings", "Настройки графики и управления."},
        {"splash", "Вернуться к выбору типа игры."},
        {"quit", "Выйти из игры."},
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


void Menus::update(Input& input, Game& game) {
    if (screen_ == MenuScreen::None) return;
    if (debugOpen_) {
        if (input.pressed(Key::Escape) || input.pressed(Key::F1)) { debugOpen_ = false; return; }
        int count = int(mapList_.size());
        for (int i = 0; i < std::min(count, 9); ++i) {
            if (input.pressed((Key)((int)Key::Num1 + i)) && i < count) {
                game.startMap(mapList_[i]); debugOpen_ = false; return;
            }
        }
        return;
    }
    if (screen_ == MenuScreen::Splash) {
        if (input.peekPressed(Key::Escape)) { game.requestQuit(); return; }
        if (input.pressed(Key::F1)) { debugOpen_ = true; return; }
        static const MenuScreen order[3] = {MenuScreen::SpecOps, MenuScreen::Campaign, MenuScreen::Multiplayer};
        if (input.pressed(Key::Left)) selected_ = (selected_ + 2) % 3;
        if (input.pressed(Key::Right)) selected_ = (selected_ + 1) % 3;
        if (input.pressed(Key::Enter) || input.mousePressed(MouseBtn::Left)) {
            game.showMenu(order[selected_]);
        }
        return;
    }

    if (input.pressed(Key::F1)) { debugOpen_ = true; return; }
    if (input.pressed(Key::Escape)) { show(MenuScreen::Splash); return; }
    if (!items_.empty() && input.pressed(Key::Up)) {
        do { selected_ = (selected_ - 1 + int(items_.size())) % int(items_.size()); }
        while (!items_.empty() && items_[selected_].divider);
    }
    if (!items_.empty() && input.pressed(Key::Down)) {
        do { selected_ = (selected_ + 1) % int(items_.size()); }
        while (!items_.empty() && items_[selected_].divider);
    }
    if (input.pressed(Key::Enter) || input.mousePressed(MouseBtn::Left)) {
        if (!items_.empty() && !items_[selected_].disabled && !items_[selected_].action.empty())
            activate(items_[selected_].action, game);
    }
    refreshDescription();
}

void Menus::activate(const std::string& action, Game& game) {
    if (action == "solo" || action == "mp_start" || action == "campaign_start") {
        game.startMap(mapList_.empty() ? "proving_ground" : mapList_[0]);
    } else if (action == "splash") {
        show(MenuScreen::Splash);
    } else if (action == "quit") {
        game.requestQuit();
    } else if (action == "settings") {
        game.console().execute("help");
    }
}

void Menus::render(Renderer& r, TextureManager& tex, Text& text, float now) {
    if (screen_ == MenuScreen::None) return;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.93f,0.95f,0.95f), lime(0.55f,0.87f,0.28f), dim(0.55f,0.58f,0.58f);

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
}

} // namespace enc
