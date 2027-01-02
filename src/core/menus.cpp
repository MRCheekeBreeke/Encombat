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
    modeArt_[0] = loadArt("mode_survival.png");
    modeArt_[1] = loadArt("mode_tasks.png");
    modeArt_[2] = loadArt("mode_zombies.png");
    // Splash mode tiles: full-bleed B&W + accent backdrops in place of the old three icons.
    tileArt_[0] = loadArt("tile_specops.png");
    tileArt_[1] = loadArt("tile_campaign.png");
    tileArt_[2] = loadArt("tile_multiplayer.png");
    // The mode banners are FULL COLOUR art and the splash tiles carry accent colours; at
    // rest the screens draw greyscale copies, the pointer over a tile/banner restores them.
    for (int i = 0; i < 3; ++i) {
        modeGray_[i] = modeArt_[i] ? tex.grayscaleCopy(modeArt_[i]) : 0;
        tileGray_[i] = tileArt_[i] ? tex.grayscaleCopy(tileArt_[i]) : 0;
    }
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
    // The mode plate is NOT opened on entry: Special Operations shows its list (Find LAN,
    // Direct connect, Single player, Statistics, Settings, Back, Quit) and the plate with the
    // three game modes (Survival / Tasks / Zombies) opens when "Одиночная игра" is chosen.
    specOpsModes_ = false;
    modeHover_ = 0;
    hoverTile_ = -1;
    modeHoverMouse_ = -1;
    refreshDescription();
}

void Menus::refresh(Game& game) { lastGame_ = &game; rebuildItems(game); refreshDescription(); }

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
        {"settings", "Настройки: дисплей, графика, звук, управление, прочее."},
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
                {"Настройки", "settings", false, false},
                {"В главное меню", "splash", false, false},
                {"Выход", "quit", false, false},
            };
            break;
        case MenuScreen::Pause:
            items_ = {
                {"Продолжить", "resume", false, false},
                {"", "", true, true},
                {"Настройки", "settings", false, false},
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
                {"Настройки", "settings", false, false},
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
                {"Настройки", "settings", false, false},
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
    settingsButtonRect_ = Rect{ W - 388 * s, 28 * s, 170 * s, 66 * s };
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

// ------------------------------------------------------------------ Settings screen
// Five sections, every row a console cvar.  The table is the single source of truth for
// both the UI and the tests: the renderer reads the value live from the console, the
// keyboard/mouse handlers write it through Game::setSetting() (cvar + config.ini).
namespace {
struct SetRow {
    const char* label;    // what the player reads
    const char* cvar;     // console cvar this row drives
    int kind;             // 0 = switch, 1 = float slider, 2 = integer slider
};
// kind: 0 = switch (Enter/Space/click), 1 = float slider, 2 = integer slider.
const SetRow kSetRows[5][15] = {
    // ---- Дисплей ----
    {{"Полноэкранный режим", "r_fullscreen", 0},
     {"Вертикальная синхронизация", "r_vsync", 0},
     {"Показывать FPS", "r_showfps", 0},
     {"Качество графики", "r_quality", 2},
     {"Гамма", "r_gamma", 1},
     {"Виньетка", "r_vignette", 1},
     {"Яркость ПНВ", "r_nvg_gain", 1},
     {"Показывать время сессии", "cl_showtime", 0},
     {"Показывать позицию", "cl_showpos", 0},
     {nullptr, nullptr, 0}},
    // ---- Графика ----
    {{"Дальность прорисовки", "r_drawdistance", 1},
     {"Угол обзора", "cl_fov", 1},
     {"Туман", "mat_fog", 0},
     {"Рельеф (bump map)", "mat_bumpmap", 0},
     {"Понижение текстур (picmip)", "mat_picmip", 2},
     {"Тени от солнца", "r_shadows", 0},
     {"Модели", "r_models", 0},
     {"Ночное видение", "r_nightvision", 0},
     {"Каркасный режим", "r_wireframe", 0},
     {"Зум камеры", "r_zoom", 1},
     {nullptr, nullptr, 0}},
    // ---- Звук ----
    {{"Общая громкость", "snd_volume", 1},
     {"Громкость эффектов", "snd_sfxvolume", 1},
     {"Громкость музыки", "snd_musicvolume", 1},
     {"Выключить звук", "snd_mute", 0},
     {"Эмбиент", "snd_ambient", 0},
     {"Тон / питч", "snd_pitch", 1},
     {"Голосов микшера", "snd_channels", 2},
     {"3D-звук", "snd_3d", 0},
     {"Бинауральный HRTF", "snd_hrtf", 0},
     {"Эффект Доплера", "snd_doppler", 0},
     {"Окклюзия стенами", "snd_occlusion", 0},
     {"Задержка скорости звука", "snd_speed_of_sound", 0},
     {"DSP-обработка", "snd_dsp", 0},
     {"Окружение (реверб)", "snd_env", 0},
     {nullptr, nullptr, 0}},
    // ---- Управление ----
    {{"Чувствительность мыши", "sensitivity", 1},
     {"Автоперезарядка", "cl_autoreload", 0},
     {"Спринт по нажатию", "cl_sprinttoggle", 0},
     {"Автопрыжок", "phys_autojump", 0},
     {"Вид от третьего лица", "cl_thirdperson", 0},
     {nullptr, nullptr, 0}},
    // ---- Прочее ----
    {{"Показ HUD", "cl_hud", 0},
     {"Масштаб HUD", "cl_hudscale", 1},
     {"Прицел", "cl_crosshair", 0},
     {"Цвета консоли", "cl_consolecolor", 0},
     {"Фильтр консоли (debug)", "cl_consolefilter", 0},
     {"Отладочные сообщения ввода", "in_developer", 0},
     {"Трассеры", "fx_tracer", 0},
     {"Максимум частиц", "fx_maxparticles", 2},
     {"Масштаб взрывов", "fx_explosionscale", 1},
     {"Время жизни следов (с)", "fx_decal_life", 2},
     {"Журнал (developer)", "developer", 0},
     {nullptr, nullptr, 0}},
};
const char* kSetSectionNames[5] = {"ДИСПЛЕЙ", "ГРАФИКА", "ЗВУК", "УПРАВЛЕНИЕ", "ПРОЧЕЕ"};
const char* kSetSectionTags[5] = {"МОНИТОР, СИСТЕМА, HUD", "МИР, СВЕТ, МОДЕЛИ", "МИКШЕР, HRTF, DSP",
                                  "МЫШЬ, ДВИЖЕНИЕ", "ИНТЕРФЕЙС, ОТЛАДКА"};
int sectionRowCount(int sec) {
    int n = 0;
    if (sec < 0 || sec >= 5) return 0;
    while (n < 14 && kSetRows[sec][n].label) ++n;
    return n;
}
bool cvarIsOn(const std::string& v) {
    std::string l = lower(trim(v));
    return l == "1" || l == "true" || l == "yes" || l == "on";
}
} // namespace

int Menus::settingSectionCount() { return 5; }
const char* Menus::settingSectionName(int sec) {
    return (sec >= 0 && sec < 5) ? kSetSectionNames[sec] : "";
}
int Menus::settingRowCountStatic(int sec) { return sectionRowCount(sec); }
std::string Menus::settingRowLabel(int sec, int row) {
    if (sec < 0 || sec >= 5 || row < 0) return "";
    const SetRow& r = kSetRows[sec][row];
    return r.label ? r.label : "";
}
std::string Menus::settingRowCvar(int sec, int row) {
    if (sec < 0 || sec >= 5 || row < 0) return "";
    const SetRow& r = kSetRows[sec][row];
    return r.cvar ? r.cvar : "";
}
int Menus::settingsRowCount() const { return sectionRowCount(settingsSection_); }

// ------------------------------------------------------------------ Survival map list
// Photo 27: a left column of sixteen survival map names (four groups of four) with the
// highlighted row on a soft green band, «ВЫЖИВАНИЕ» as the column header, «Ваш уровень: 39»
// with a rank medal at the bottom and a footer of key hints on the right. A detail panel
// (name bar, map art, description, «Сложность / Лучшая волна», a leaderboard stub with
// РАНГ / ИГРОК / ВОЛНЫ and «БЕЗ РАНГА») sits to the right of the column. Rows bound to a
// shipped map launch it; the rest are announced placeholders (locked).
//
// The row names follow the reference mock-up (RESISTANCE … BAKAARA). The maps we have are
// slotted where they fit the list: arab_town is RESISTANCE, the forest valley is VILLAGE,
// the urban block is INTERCHANGE, the snow base is FALLEN, the ranges are OUTPOST and
// LOCKDOWN, and the two session-17 maps are DOWNTURN and BAKAARA.
namespace {
struct SurvivalRowDef {
    const char* map;         // "" = locked placeholder (no map shipped yet)
    const char* title;       // list caption == panel header
    const char* desc;        // panel description used when the map has no longer text
    const char* difficulty;  // «Легко» / «Средне» / «Тяжело»
};
const SurvivalRowDef kSurvivalRows[16] = {
    {"arab_town",         "RESISTANCE",  "Переулки старого города, мечеть, базар и канал.", "Легко"},
    {"forest_mountain",   "VILLAGE",     "Лесная долина у подножия гор, тропы и укрытия.",   "Средне"},
    {"city_block",        "INTERCHANGE", "Городской квартал с входимыми зданиями.",         "Средне"},
    {"",                  "UNDERGROUND", "Подземелья и туннели. Скоро.",                    "Средне"},
    {"",                  "DOME",        "Купол под прицелом. Скоро.",                      "Средне"},
    {"",                  "MISSION",     "Заброшенная миссия. Скоро.",                      "Средне"},
    {"",                  "SEATOWN",     "Портовый район. Скоро.",                          "Тяжело"},
    {"",                  "CARBON",      "Заводской цех. Скоро.",                           "Тяжело"},
    {"",                  "BOOTLEG",     "Товарный двор. Скоро.",                           "Средне"},
    {"",                  "HARDHAT",     "Стройплощадка. Скоро.",                           "Средне"},
    {"winter_base",       "FALLEN",      "Зимняя база в ледяных горах.",                    "Тяжело"},
    {"proving_ground",    "OUTPOST",     "Тренировочный лагерь и тир.",                     "Легко"},
    {"night_proving_ground", "LOCKDOWN", "Ночной тир с ПНВ и полным арсеналом.",            "Средне"},
    {"",                  "ARKADEN",     "Северный форпост. Скоро.",                        "Тяжело"},
    {"downturn",          "DOWNTURN",    "Разрушенные кварталы на закате.",                 "Тяжело"},
    {"bakaara",           "BAKAARA",     "Пустынный форт и рыночная площадь.",              "Средне"},
};
constexpr int kSurvivalPerGroup = 4;
} // namespace

int Menus::survivalCount() { return 16; }
const Menus::SurvivalEntry& Menus::survivalEntry(int i) {
    static SurvivalEntry out;
    int k = i < 0 ? 0 : (i > 15 ? 15 : i);
    const SurvivalRowDef& r = kSurvivalRows[k];
    out.map = r.map; out.title = r.title; out.desc = r.desc; out.difficulty = r.difficulty;
    return out;
}
bool Menus::survivalRowEnabled(int i) const {
    if (i < 0 || i > 15) return false;
    const char* m = kSurvivalRows[i].map;
    return m && m[0] != '\0';
}
int Menus::survivalBestWave(const std::string& map) const {
    auto it = survivalWaves_.find(map);
    return it == survivalWaves_.end() ? 0 : it->second;
}
void Menus::noteSurvivalWave(const std::string& map, int wave) {
    if (map.empty() || wave <= 0) return;
    int& best = survivalWaves_[map];
    if (wave > best) best = wave;
}

// Row / panel geometry shared by update() and render(): a left column 36 % of the screen,
// four groups of four 28-px rows with a group break, and the detail panel on the right.
namespace {
void layoutSurvivalRects(int W, int H, std::vector<Menus::Rect>& rects) {
    float s = float(H) / 720.0f;
    rects.assign(16, Menus::Rect{});
    float panelW = float(W) * 0.36f;
    float y = 100 * s;
    for (int i = 0; i < 16; ++i) {
        if (i > 0 && (i % kSurvivalPerGroup) == 0) y += 12 * s;
        rects[size_t(i)] = Menus::Rect{ panelW - 236 * s, y - 2 * s, 216 * s, 28 * s };
        y += 30 * s;
    }
}
} // namespace

void Menus::updateSurvivalList(Input& input, Game& game, float W, float H) {
    layoutSurvivalRects(int(W), int(H), survivalRects_);
    survivalSel_ = std::max(0, std::min(15, survivalSel_));
    if (input.pressed(Key::Escape)) { show(MenuScreen::SpecOps); return; }
    if (input.pressed(Key::Up)) survivalSel_ = (survivalSel_ + 15) % 16;
    if (input.pressed(Key::Down)) survivalSel_ = (survivalSel_ + 1) % 16;
    auto launch = [&]() {
        if (!survivalRowEnabled(survivalSel_)) return;
        survivalPicked_ = survivalSel_;
        game.setReturnScreen(MenuScreen::SpecOps);
        screen_ = MenuScreen::None;          // the list closes; loading takes over
        survivalHoverMouse_ = -1;
        game.startSurvival(kSurvivalRows[survivalSel_].map);
    };
    // Mouse: hover selects, a click on an enabled row launches it. Locked rows can be
    // inspected (their panel says «Скоро») but never launched.
    float mx = input.mouseX(), my = input.mouseY();
    bool clicked = input.peekMousePressed(MouseBtn::Left);
    survivalHoverMouse_ = -1;
    for (int i = 0; i < 16; ++i) {
        const Rect& rr = survivalRects_[size_t(i)];
        if (rr.w <= 0.0f) continue;
        if (mx >= rr.x && mx <= rr.x + rr.w && my >= rr.y && my <= rr.y + rr.h) {
            survivalSel_ = i;
            survivalHoverMouse_ = i;
            if (clicked && survivalRowEnabled(i)) {
                input.mousePressed(MouseBtn::Left);   // consume: the click belongs to the list
                launch();
                return;
            }
        }
    }
    if (input.pressed(Key::Enter)) { launch(); return; }
}

void Menus::renderSurvivalList(Renderer& r, TextureManager& tex, Text& text, float now) {
    (void)now;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.93f, 0.95f, 0.95f), lime(0.55f, 0.87f, 0.28f), dim(0.55f, 0.58f, 0.58f);
    float panelW = W * 0.36f;
    // Soft dark backdrop over the SpecOps art, then the solid left column.
    r.drawRect2D(0, 0, W, H, Color(0.02f, 0.025f, 0.028f, 0.62f));
    r.drawRect2D(0, 0, panelW, H, Color(0.035f, 0.042f, 0.045f, 0.90f));
    r.drawRect2D(panelW, 0, 1.5f * s, H, Color(0.7f, 0.8f, 0.7f, 0.30f));
    // Column header (right aligned like the other sub-menus).
    text.drawRight(r, panelW - 24 * s, 32 * s, "ВЫЖИВАНИЕ", 26 * s, white);
    r.drawRect2D(panelW - 236 * s, 74 * s, 212 * s, 1 * s, Color(0.6f, 0.7f, 0.6f, 0.5f));
    layoutSurvivalRects(int(W), int(H), survivalRects_);
    for (int i = 0; i < 16; ++i) {
        const Rect& rr = survivalRects_[size_t(i)];
        const SurvivalRowDef& row = kSurvivalRows[i];
        bool sel = (i == survivalSel_);
        bool enabled = row.map && row.map[0] != '\0';
        bool hover = (i == survivalHoverMouse_);
        if (sel) {
            // Soft green band fading to the right, with the lime marker at its left edge.
            r.drawGradientH2D(rr.x, rr.y, rr.w, rr.h,
                              Color(0.30f, 0.44f, 0.22f, 0.70f), Color(0.16f, 0.24f, 0.12f, 0.10f));
            r.drawRect2D(rr.x, rr.y, 3 * s, rr.h, lime);
        }
        text.drawRight(r, rr.x + rr.w - 8 * s, rr.y + 5 * s, row.title, 17 * s,
                       enabled ? (sel ? Color(1.0f, 1.0f, 1.0f) : (hover ? white : Color(0.82f, 0.85f, 0.85f)))
                               : (sel ? Color(0.62f, 0.64f, 0.64f) : dim));
    }
    // «Ваш уровень: 39» with a small gold rank medal at the bottom of the column.
    float ly = H - 88 * s;
    text.draw(r, 18 * s, ly, "Ваш уровень:", 15 * s, white);
    text.draw(r, 18 * s + text.measure("Ваш уровень: ", 15 * s), ly, "39", 15 * s, white);
    float mx = panelW - 62 * s, my = ly - 2 * s;
    r.drawRect2D(mx, my, 24 * s, 24 * s, Color(0.72f, 0.58f, 0.20f, 1.0f));
    r.drawRectOutline2D(mx, my, 24 * s, 24 * s, Color(0.95f, 0.82f, 0.40f, 0.9f), 1 * s);
    r.drawRect2D(mx + 10 * s, my + 4 * s, 4 * s, 16 * s, Color(0.35f, 0.26f, 0.08f, 0.95f));
    r.drawRect2D(mx + 4 * s, my + 10 * s, 16 * s, 4 * s, Color(0.35f, 0.26f, 0.08f, 0.95f));
    // Footer: key hints right-aligned along the bottom, labels white, keys lime.
    {
        struct Hint { const char* label; const char* key; };
        const Hint hints[] = {{"Списки лидеров", "ПКМ/F1"}, {"Сводка по игре", "G"},
                              {"Друзья", "F"}, {"Назад", "ESC"}};
        float fs = 14 * s;
        // Measure the whole strip right-to-left from the right edge.
        float total = 0.0f;
        for (const Hint& h : hints)
            total += text.measure(h.label, fs) + 6 * s + text.measure(h.key, fs) + 26 * s;
        total -= 26 * s;
        float x = W - 22 * s - total;
        float fy = H - 34 * s;
        for (const Hint& h : hints) {
            text.draw(r, x, fy, h.label, fs, white);
            x += text.measure(h.label, fs) + 6 * s;
            text.draw(r, x, fy, h.key, fs, lime);
            x += text.measure(h.key, fs) + 26 * s;
        }
    }
    // ---- detail panel ----------------------------------------------------------------
    const SurvivalRowDef& row = kSurvivalRows[survivalSel_];
    bool enabled = row.map && row.map[0] != '\0';
    float px = W * 0.615f, pw = W * 0.30f;
    float py = H * 0.115f;
    float headH = 26 * s;
    float artH = pw * 0.44f;
    // Header bar with the map title centred.
    r.drawRect2D(px, py, pw, headH, Color(0.07f, 0.08f, 0.085f, 0.92f));
    r.drawRect2D(px, py + headH, pw, 1 * s, Color(0.55f, 0.87f, 0.28f, 0.55f));
    text.drawCentered(r, px + pw * 0.5f, py + 5 * s, row.title, 16 * s, white);
    // Map art (its own loading shot when the map is shipped, a flat card otherwise).
    float ay = py + headH + 1 * s;
    unsigned art = 0;
    if (enabled) {
        auto it = survivalArt_.find(row.map);
        if (it != survivalArt_.end()) art = it->second;
        else if (hasLoadingArt(row.map)) {
            art = tex.loadPNG(dataDir_ + "/art/loading_" + row.map + ".png");
            survivalArt_[row.map] = art;
        }
    }
    r.drawRect2D(px, ay, pw, artH, Color(0.10f, 0.11f, 0.12f, 0.95f));
    if (art) {
        // Cover-crop the 16:9 shot into the 2.25:1 panel window.
        float texAr = 16.0f / 9.0f, winAr = pw / std::max(1.0f, artH);
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (winAr > texAr) { float keep = texAr / winAr; v0 = (1.0f - keep) * 0.5f; v1 = 1.0f - v0; }
        r.drawImageUV2D(px, ay, pw, artH, art, u0, v0, u1, v1, Color(0.96f, 0.96f, 0.96f, 1.0f));
    } else {
        r.drawRect2D(px, ay, pw, artH, Color(0.08f, 0.095f, 0.10f, 0.95f));
        r.drawRectOutline2D(px + 1 * s, ay + 1 * s, pw - 2 * s, artH - 2 * s,
                            Color(0.40f, 0.44f, 0.42f, 0.55f), 1 * s);
        text.drawCentered(r, px + pw * 0.5f, ay + artH * 0.5f - 8 * s,
                          enabled ? "НЕТ КАДРА" : "КАРТА В РАЗРАБОТКЕ", 12 * s, dim);
    }
    // Description text block (word-wrapped to the panel width).
    float ty = ay + artH + 14 * s;
    float tx = px + 10 * s, maxW = pw - 20 * s;
    {
        std::string line, rest = row.desc ? row.desc : "";
        auto flush = [&](bool last) {
            if (!line.empty()) {
                text.draw(r, tx, ty, line, 14 * s, Color(0.90f, 0.92f, 0.92f));
                ty += 22 * s;
                line.clear();
            }
            (void)last;
        };
        std::string word;
        for (size_t i = 0; i <= rest.size(); ++i) {
            char ch = i < rest.size() ? rest[i] : ' ';
            if (ch == ' ') {
                std::string cand = line.empty() ? word : line + " " + word;
                if (!word.empty() && text.measure(cand, 14 * s) > maxW) flush(false);
                if (!word.empty()) line = line.empty() ? word : line + " " + word;
                word.clear();
            } else word += ch;
        }
        if (!word.empty()) { line = line.empty() ? word : line + " " + word; }
        if (!line.empty()) { text.draw(r, tx, ty, line, 14 * s, Color(0.90f, 0.92f, 0.92f)); ty += 22 * s; }
    }
    ty += 12 * s;
    text.draw(r, tx, ty, std::string("Сложность: ") + row.difficulty, 14 * s, Color(0.90f, 0.92f, 0.92f));
    ty += 22 * s;
    {
        int best = enabled ? survivalBestWave(row.map) : 0;
        text.draw(r, tx, ty, "Лучшая волна: " + (best > 0 ? std::to_string(best) : std::string("—")),
                  14 * s, Color(0.90f, 0.92f, 0.92f));
    }
    ty += 26 * s;
    // Leaderboard stub: РАНГ / ИГРОК / ВОЛНЫ header, one «БЕЗ РАНГА» row, striped empties.
    float lbH = 22 * s;
    r.drawRect2D(px, ty, pw, lbH, Color(0.24f, 0.27f, 0.27f, 0.95f));
    text.draw(r, px + 6 * s, ty + 4 * s, "РАНГ", 12 * s, Color(0.80f, 0.82f, 0.82f));
    text.draw(r, px + pw * 0.30f, ty + 4 * s, "ИГРОК", 12 * s, Color(0.80f, 0.82f, 0.82f));
    text.drawRight(r, px + pw - 8 * s, ty + 4 * s, "ВОЛНЫ", 12 * s, Color(0.80f, 0.82f, 0.82f));
    ty += lbH;
    float rowsH = 22 * s;
    for (int i = 0; i < 4; ++i) {
        r.drawRect2D(px, ty, pw, rowsH, Color(0.13f, 0.145f, 0.15f, i == 0 ? 0.95f : 0.75f));
        if (i == 0)
            text.draw(r, px + 6 * s, ty + 4 * s, "БЕЗ РАНГА", 12 * s, Color(0.72f, 0.75f, 0.75f));
        ty += rowsH + 1 * s;
    }
    r.drawRect2D(px, ty + 8 * s, pw, 14 * s, Color(0.18f, 0.205f, 0.20f, 0.92f));
    if (!enabled) {
        text.drawCentered(r, px + pw * 0.5f, ty + 42 * s, "СКОРО", 12 * s, Color(0.85f, 0.30f, 0.25f));
    }
}

void Menus::openSettings(Game& game) {
    // Remember where the settings were opened from so Escape returns there (the pause menu
    // stays a pause menu, the splash the splash, a mode list its list).
    settingsReturn_ = (screen_ == MenuScreen::Settings) ? settingsReturn_ : screen_;
    screen_ = MenuScreen::Settings;
    settingsSection_ = 0;
    settingsSel_ = 0;
    settingsScroll_ = 0;
    settingsDragRow_ = -1;
    settingsNotice_ = 0.0f;
    hasLayout_ = false;
    (void)game;
}

// One step of a setting: dir = +1/-1 from a key, or `chipFrac` (0..1) from a mouse click on
// the value chip.  Switches flip; sliders step by 5 % of their range (or jump to the click).
void Menus::adjustSetting(Game& game, int row, int dir) {
    const SetRow* r = nullptr;
    if (settingsSection_ >= 0 && settingsSection_ < 5 && row >= 0 && row < 14) r = &kSetRows[settingsSection_][row];
    if (!r || !r->cvar) return;
    std::string name = r->cvar;
    if (!game.console().hasCvar(name)) return;
    if (r->kind == 0) { game.toggleSetting(name); return; }
    // Slider: nudge by one step (5 % of the range).  The cvar table clamps to its own range.
    game.nudgeSetting(name, float(dir) * 0.05f);
}

void Menus::activateSetting(Game& game, int row, float chipFrac) {
    const SetRow* r = nullptr;
    if (settingsSection_ >= 0 && settingsSection_ < 5 && row >= 0 && row < 14) r = &kSetRows[settingsSection_][row];
    if (!r || !r->cvar) return;
    std::string name = r->cvar;
    if (!game.console().hasCvar(name)) return;
    if (r->kind == 0) { game.toggleSetting(name); return; }
    game.setSettingFraction(name, chipFrac);
}

void Menus::resetSettings(Game& game) {
    // Back to the build defaults: every cvar of every section returns to its default value.
    for (int sec = 0; sec < 5; ++sec)
        for (int row = 0; row < sectionRowCount(sec); ++row)
            game.resetSetting(kSetRows[sec][row].cvar);
    settingsNotice_ = 2.5f;
}

void Menus::fillSettingRects() {
    settingRowRects_.assign(size_t(settingsRowCount()), Rect{});
    settingChipRects_.assign(size_t(settingsRowCount()), Rect{});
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
        if (clicked && mx >= settingsButtonRect_.x && mx <= settingsButtonRect_.x + settingsButtonRect_.w &&
            my >= settingsButtonRect_.y && my <= settingsButtonRect_.y + settingsButtonRect_.h) {
            input.mousePressed(MouseBtn::Left);   // consume
            openSettings(game);
            return;
        }
        Hit hit = hitTest(mx, my, W, H);
        hoverTile_ = (hit.tile && hit.index >= 0 && hit.index < 3) ? hit.index : -1;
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
        if (input.pressed(Key::F2)) { openSettings(game); return; }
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
    if (screen_ == MenuScreen::Settings) { updateSettings(input, game, W, H); return; }
    if (screen_ == MenuScreen::Survival) { updateSurvivalList(input, game, W, H); return; }
    if (screen_ == MenuScreen::SpecOps && specOpsModes_) { updateModePlate(input, game, W, H); return; }
    hoverTile_ = -1;
    modeHoverMouse_ = -1;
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
        // Mode plate -> Survival: the map list (photo 27). A row launches its map through
        // the loading screen (updateSurvivalList).
        closeModePlate();
        survivalSel_ = 0;
        survivalPicked_ = -1;
        show(MenuScreen::Survival);
    } else if (action == "solo") {
        // "Одиночная игра" opens the mode plate (photo 26): Survival, Tasks, Zombies. The
        // map is only launched once a mode is picked on the plate.
        openModePlate();
    } else if (action == "mp_start" || action == "campaign_start") {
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
        openSettings(game);
    } else if (action == "resume") {
        game.showMenu(MenuScreen::None);
    }
}

// ------------------------------------------------------------------ Settings screen
namespace {
std::string trimNumber(const std::string& v) {
    // "75.000" -> "75", "0.450" -> "0.45": the stored precision is trimmed for the chip.
    std::string t = trim(v);
    if (t.find('.') == std::string::npos) return t;
    while (!t.empty() && t.back() == '0') t.pop_back();
    if (!t.empty() && t.back() == '.') t.pop_back();
    return t;
}
} // namespace

void Menus::layoutSettings(float W, float H) {
    // Every rect of the settings screen (tabs, rows, chips, footer buttons) from the current
    // resolution.  Called from update() AND render() so mouse hit tests never lag a frame.
    float s = H / 720.0f;
    float px = W * 0.10f, py = H * 0.085f, pw = W * 0.80f, ph = H * 0.83f;
    float headH = 44 * s;
    float tabY = py + headH + 8 * s, tabH = 32 * s;
    float tabW = (pw - 24 * s - 6 * 6 * s) / 5.0f;
    for (int t = 0; t < 5; ++t)
        settingsTabRects_[t] = Rect{ px + 12 * s + t * (tabW + 6 * s), tabY, tabW, tabH };
    float listX = px + 12 * s, listY = tabY + tabH + 24 * s;   // room for the section tag line
    float listW = pw - 24 * s;
    float rowH = 30 * s, rowGap = 3 * s;
    float footerH = 30 * s;
    float listBottom = py + ph - footerH - 6 * s;
    int visRows = std::max(1, int((listBottom - listY) / (rowH + rowGap)));
    settingsVisibleRows_ = visRows;
    const int rows = settingsRowCount();
    int maxScroll = std::max(0, rows - visRows);
    settingsScroll_ = std::max(0, std::min(maxScroll, settingsScroll_));
    int first = settingsScroll_;
    int last = std::min(rows, first + visRows);
    settingRowRects_.assign(size_t(rows), Rect{});
    settingChipRects_.assign(size_t(rows), Rect{});
    for (int r = first; r < last; ++r) {
        float ry = listY + (r - first) * (rowH + rowGap);
        settingRowRects_[size_t(r)] = Rect{ listX, ry, listW, rowH };
        float chipW = 300 * s, chipH = rowH - 8 * s;
        settingChipRects_[size_t(r)] = Rect{ listX + listW - chipW - 10 * s, ry + 4 * s, chipW, chipH };
    }
    settingsBackRect_ = Rect{ px + 12 * s, py + ph - footerH, 150 * s, footerH - 6 * s };
    settingsResetRect_ = Rect{ px + pw - 12 * s - 190 * s, py + ph - footerH, 190 * s, footerH - 6 * s };
}

void Menus::updateSettings(Input& input, Game& game, float W, float H) {
    layoutSettings(W, H);
    if (settingsNotice_ > 0.0f) settingsNotice_ -= 1.0f / 60.0f;
    const int rows = settingsRowCount();
    if (settingsSel_ >= rows) settingsSel_ = std::max(0, rows - 1);
    if (settingsSel_ < 0) settingsSel_ = 0;
    float mx = input.mouseX(), my = input.mouseY();
    bool clicked = input.peekMousePressed(MouseBtn::Left);
    auto inside = [&](const Rect& r) {
        return r.w > 0 && r.h > 0 && mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h;
    };
    // Tabs first: a click on a tab must not also tick a row behind it.
    for (int t = 0; t < 5; ++t) {
        if (!inside(settingsTabRects_[t])) continue;
        if (clicked) {
            input.mousePressed(MouseBtn::Left);       // consume
            if (settingsSection_ != t) {
                settingsSection_ = t;
                settingsSel_ = 0;
                settingsScroll_ = 0;
                settingsDragRow_ = -1;
            }
        }
        return;
    }
    if (clicked && inside(settingsBackRect_)) { input.mousePressed(MouseBtn::Left); show(settingsReturn_); return; }
    if (clicked && inside(settingsResetRect_)) { input.mousePressed(MouseBtn::Left); resetSettings(game); return; }
    // Rows: hover selects, a click edits the row under the cursor, slider chips drag.
    if (settingRowRects_.size() == size_t(rows)) {
        for (int r = 0; r < rows; ++r) {
            if (settingRowRects_[size_t(r)].w <= 0) continue;      // scrolled out of view
            if (!inside(settingRowRects_[size_t(r)])) continue;
            settingsSel_ = r;
            const SetRow& def = kSetRows[settingsSection_][r];
            if (clicked) {
                input.mousePressed(MouseBtn::Left);
                if (def.kind == 0) adjustSetting(game, r, 0);
                else {
                    settingsDragRow_ = r;
                    const Rect& chip = settingChipRects_[size_t(r)];
                    float frac = chip.w > 1.0f ? (mx - chip.x) / chip.w : 0.5f;
                    activateSetting(game, r, clampf(frac, 0.0f, 1.0f));
                }
                return;
            }
            if (settingsDragRow_ == r && input.mouseDown(MouseBtn::Left)) {
                const Rect& chip = settingChipRects_[size_t(r)];
                float frac = chip.w > 1.0f ? (mx - chip.x) / chip.w : 0.5f;
                activateSetting(game, r, clampf(frac, 0.0f, 1.0f));
                return;
            }
        }
    }
    if (!input.mouseDown(MouseBtn::Left)) settingsDragRow_ = -1;
    // Keyboard.
    if (input.pressed(Key::Escape) || input.pressed(Key::F2)) {
        settingsDragRow_ = -1;
        show(settingsReturn_);
        return;
    }
    if (input.pressed(Key::Tab) || input.pressed(Key::PageDown)) {
        settingsSection_ = (settingsSection_ + 1) % 5;
        settingsSel_ = 0; settingsScroll_ = 0; settingsDragRow_ = -1;
        return;
    }
    if (input.pressed(Key::Up) && rows > 0) settingsSel_ = (settingsSel_ - 1 + rows) % rows;
    if (input.pressed(Key::Down) && rows > 0) settingsSel_ = (settingsSel_ + 1) % rows;
    if (input.pressed(Key::Left)) adjustSetting(game, settingsSel_, -1);
    if (input.pressed(Key::Right)) adjustSetting(game, settingsSel_, +1);
    if (input.pressed(Key::Enter) || input.pressed(Key::Space)) {
        int r = std::max(0, std::min(13, settingsSel_));
        if (r < rows) adjustSetting(game, r, 0);
    }
    if (input.pressed(Key::R)) { resetSettings(game); return; }
    float wheel = input.takeWheel();
    if (wheel != 0.0f) settingsScroll_ -= int(wheel > 0.0f ? 1 : -1);
    const int vis = std::max(1, settingsVisibleRows_);
    int maxScroll = std::max(0, rows - vis);
    if (settingsSel_ < settingsScroll_) settingsScroll_ = settingsSel_;
    if (settingsSel_ >= settingsScroll_ + vis) settingsScroll_ = settingsSel_ - vis + 1;
    settingsScroll_ = std::max(0, std::min(maxScroll, settingsScroll_));
}

void Menus::renderSettings(Renderer& r, Text& text, float now) {
    (void)now;
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.93f, 0.95f, 0.95f), lime(0.55f, 0.87f, 0.28f), dim(0.55f, 0.58f, 0.58f);
    layoutSettings(W, H);
    // Dim the opener's backdrop; the panel is the only bright thing on screen.
    r.drawRect2D(0, 0, W, H, Color(0.01f, 0.015f, 0.018f, 0.72f));
    float px = W * 0.10f, py = H * 0.085f, pw = W * 0.80f, ph = H * 0.83f;
    r.drawRect2D(px, py, pw, ph, Color(0.035f, 0.045f, 0.048f, 0.96f));
    r.drawRectOutline2D(px, py, pw, ph, Color(0.45f, 0.55f, 0.45f, 0.55f), 1.5f * s);
    float headH = 44 * s;
    r.drawRect2D(px, py, pw, headH, Color(0.10f, 0.125f, 0.125f, 1.0f));
    r.drawRect2D(px, py + headH - 2 * s, pw, 2 * s, lime);
    text.draw(r, px + 18 * s, py + 10 * s, "НАСТРОЙКИ", 22 * s, white);
    text.drawRight(r, px + pw - 18 * s, py + 16 * s, "ENCOMBAT // 2082", 12 * s, Color(0.55f, 0.87f, 0.28f, 0.85f));
    r.drawRect2D(px + 12 * s, py + headH + 2 * s, pw - 24 * s, 1 * s, Color(0.35f, 0.45f, 0.38f, 0.45f));
    // Tabs.
    for (int t = 0; t < 5; ++t) {
        const Rect& tr = settingsTabRects_[t];
        bool cur = (t == settingsSection_);
        r.drawRect2D(tr.x, tr.y, tr.w, tr.h, cur ? Color(0.13f, 0.20f, 0.11f, 1.0f) : Color(0.06f, 0.075f, 0.078f, 0.95f));
        r.drawRectOutline2D(tr.x, tr.y, tr.w, tr.h, cur ? lime : Color(0.35f, 0.40f, 0.38f, 0.6f), cur ? 1.5f * s : 1 * s);
        text.drawCentered(r, tr.x + tr.w * 0.5f, tr.y + 8 * s, kSetSectionNames[t], 13 * s,
                          cur ? white : Color(0.70f, 0.73f, 0.73f));
    }
    // Section tag (what this tab is about) under the tabs, right-aligned.
    float tagY = settingsTabRects_[0].y + settingsTabRects_[0].h + 4 * s;
    text.drawRight(r, px + pw - 16 * s, tagY, kSetSectionTags[std::max(0, std::min(4, settingsSection_))], 11 * s, dim);
    // Rows.
    const int rows = settingsRowCount();
    for (int row = 0; row < rows; ++row) {
        const Rect& rr = settingRowRects_[size_t(row)];
        if (rr.w <= 0) continue;
        const SetRow& def = kSetRows[settingsSection_][row];
        bool sel = (row == settingsSel_);
        r.drawRect2D(rr.x, rr.y, rr.w, rr.h,
                     sel ? Color(0.16f, 0.24f, 0.12f, 0.95f)
                         : ((row & 1) ? Color(0.05f, 0.062f, 0.065f, 0.9f) : Color(0.065f, 0.078f, 0.08f, 0.9f)));
        if (sel) r.drawRect2D(rr.x, rr.y, 3 * s, rr.h, lime);
        text.draw(r, rr.x + 14 * s, rr.y + 7 * s, def.label, 15 * s, sel ? white : Color(0.80f, 0.83f, 0.83f));
        const Rect& chip = settingChipRects_[size_t(row)];
        std::string name = def.cvar ? def.cvar : "";
        std::string val = (name.empty() || !lastGame_) ? "" : lastGame_->console().cvarValue(name);
        if (def.kind == 0) {
            bool on = cvarIsOn(val);
            r.drawRect2D(chip.x, chip.y, chip.w, chip.h, on ? Color(0.22f, 0.34f, 0.14f, 0.95f) : Color(0.10f, 0.11f, 0.12f, 0.95f));
            r.drawRectOutline2D(chip.x, chip.y, chip.w, chip.h, on ? lime : Color(0.40f, 0.44f, 0.42f, 0.7f), 1 * s);
            text.drawRight(r, chip.x + chip.w - 12 * s, chip.y + 5 * s, on ? "ВКЛ" : "ВЫКЛ", 13 * s,
                           on ? white : Color(0.62f, 0.65f, 0.65f));
            // Switch knob on the left of the chip.
            float kw = chip.h * 1.2f;
            r.drawRect2D(chip.x + 6 * s, chip.y + 3 * s, kw, chip.h - 6 * s,
                         on ? Color(0.55f, 0.87f, 0.28f, 0.85f) : Color(0.25f, 0.27f, 0.28f, 0.9f));
        } else {
            float mn = 0.0f, mx = 0.0f, cur = 0.0f;
            bool ranged = lastGame_ && lastGame_->console().cvarRange(name, mn, mx);
            try { cur = std::stof(val); } catch (...) { cur = mn; }
            float frac = ranged && mx > mn ? clampf((cur - mn) / (mx - mn), 0.0f, 1.0f) : 0.0f;
            r.drawRect2D(chip.x, chip.y, chip.w, chip.h, Color(0.075f, 0.09f, 0.095f, 0.95f));
            r.drawRectOutline2D(chip.x, chip.y, chip.w, chip.h, Color(0.40f, 0.44f, 0.42f, 0.7f), 1 * s);
            r.drawRect2D(chip.x + 2 * s, chip.y + 2 * s, std::max(0.0f, (chip.w - 4 * s) * frac), chip.h - 4 * s,
                         Color(0.42f, 0.68f, 0.22f, 0.85f));
            text.drawRight(r, chip.x + chip.w - 10 * s, chip.y + 5 * s, trimNumber(val), 13 * s, white);
        }
    }
    // Scroll hint when a section is longer than the list area.
    if (rows > settingsVisibleRows_) {
        float y0 = settingsTabRects_[0].y + settingsTabRects_[0].h + 20 * s;
        float y1 = py + ph - 36 * s;
        text.draw(r, px + pw - 22 * s, y0, "▲", 11 * s, settingsScroll_ > 0 ? lime : Color(0.3f, 0.32f, 0.32f));
        text.draw(r, px + pw - 22 * s, y1 - 12 * s, "▼", 11 * s,
                  settingsScroll_ < rows - settingsVisibleRows_ ? lime : Color(0.3f, 0.32f, 0.32f));
    }
    // Footer: back, reset, help line.
    const Rect& br = settingsBackRect_;
    r.drawRect2D(br.x, br.y, br.w, br.h, Color(0.08f, 0.10f, 0.10f, 0.95f));
    r.drawRectOutline2D(br.x, br.y, br.w, br.h, Color(0.45f, 0.5f, 0.48f, 0.6f), 1 * s);
    text.drawCentered(r, br.x + br.w * 0.5f, br.y + 5 * s, "НАЗАД (ESC)", 12 * s, white);
    const Rect& rs = settingsResetRect_;
    r.drawRect2D(rs.x, rs.y, rs.w, rs.h, Color(0.10f, 0.085f, 0.08f, 0.95f));
    r.drawRectOutline2D(rs.x, rs.y, rs.w, rs.h, Color(0.55f, 0.40f, 0.35f, 0.6f), 1 * s);
    text.drawCentered(r, rs.x + rs.w * 0.5f, rs.y + 5 * s, "СБРОСИТЬ РАЗДЕЛ (R)", 12 * s, white);
    text.draw(r, px + 12 * s + 170 * s, py + ph - 26 * s,
              "↑↓ — строка   ←→ — значение   TAB — раздел   ENTER — переключить", 11 * s, dim);
    if (settingsNotice_ > 0.0f)
        text.drawCentered(r, px + pw * 0.5f, py + ph - 60 * s, "ЗНАЧЕНИЯ ПО УМОЛЧАНИЮ ВОССТАНОВЛЕНЫ", 12 * s, lime);
}

// ------------------------------------------------------------------ SpecOps mode plate
// Photo 26: a centred dark plate titled "ВЫБЕРИТЕ РЕЖИМ ИГРЫ" over three wide banner rows
// (art strip + caption bottom-left). Survival is the only enabled row; Tasks and Zombies are
// drawn dimmed with a ЗАБЛОКИРОВАНО tag and cannot be activated.
void Menus::updateModePlate(Input& input, Game& game, float W, float H) {
    (void)W; (void)H;
    if (input.pressed(Key::Escape)) {
        // Escape closes the plate and returns to the Special Operations list it was opened
        // from (the plate is a sub-dialog of "Одиночная игра", not a screen of its own).
        closeModePlate();
        return;
    }
    if (input.pressed(Key::Up)) modeHover_ = (modeHover_ + 2) % 3;
    if (input.pressed(Key::Down)) modeHover_ = (modeHover_ + 1) % 3;
    // Mouse hover + click on an enabled banner. modeHoverMouse_ is the banner physically
    // under the pointer (drives the "colour comes back on hover" art switch); the keyboard
    // highlight (modeHover_) still follows the pointer over any row.
    float mx = input.mouseX(), my = input.mouseY();
    bool clicked = input.peekMousePressed(MouseBtn::Left);
    modeHoverMouse_ = -1;
    for (int i = 0; i < 3; ++i) {
        const ModeBanner& b = modeRects_[i];
        if (b.w <= 0 || b.h <= 0) continue;
        if (mx >= b.x && mx <= b.x + b.w && my >= b.y && my <= b.y + b.h) {
            modeHover_ = i;
            modeHoverMouse_ = i;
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
        // Own banner art when present (data/art/mode_*.png, already the row's aspect
        // ratio, so it is drawn whole); otherwise a wide slice cropped out of the
        // corresponding menu backdrop so it still reads as a cinematic banner.
        // The banner art is FULL COLOUR: at rest the plate draws its greyscale copy and the
        // native colour only comes back while the pointer is over the banner.
        r.drawRect2D(px, by, pw, bh, Color(0.05f, 0.06f, 0.065f, 1.0f));
        const bool hovered = (i == modeHoverMouse_);
        if (modeArt_[i]) {
            const unsigned tex = (hovered && modeArt_[i]) ? modeArt_[i]
                                : (modeGray_[i] ? modeGray_[i] : modeArt_[i]);
            r.drawImageUV2D(px, by, pw, bh, tex, 0.0f, 0.0f, 1.0f, 1.0f,
                            enabled[i] ? Color(1.0f, 1.0f, 1.0f, 1.0f) : Color(0.74f, 0.76f, 0.78f, 1.0f));
        } else if (strip[i]) {
            float v0 = 0.10f + 0.22f * i, v1 = v0 + 0.34f;
            float u0 = 0.05f + 0.12f * i, u1 = 0.95f - 0.12f * i;
            r.drawImageUV2D(px, by, pw, bh, strip[i], u0, v0, u1, v1,
                            enabled[i] ? Color(0.95f, 0.95f, 0.95f, 1.0f) : Color(0.62f, 0.64f, 0.66f, 1.0f));
        }
        // Darken the strip a bit; brighter on hover. Locked rows get only a light touch so
        // their art (already dimmed by the tint above) stays readable.
        r.drawRect2D(px, by, pw, bh, enabled[i] ? Color(0.0f, 0.0f, 0.0f, hot ? 0.26f : 0.40f)
                                                 : Color(0.0f, 0.0f, 0.0f, 0.26f));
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
    if (screen_ == MenuScreen::Survival) { renderSurvivalList(r, tex, text, now); return; }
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
    if (screen_ == MenuScreen::Settings) {
        // The settings screen keeps its opener's backdrop (dimmed) so it never looks like a
        // different part of the game: the modal panel sits on top of it.
        MenuScreen back = settingsReturn_;
        if (back == MenuScreen::SpecOps) bg = bgSpecOps_;
        else if (back == MenuScreen::Campaign) bg = bgCampaign_;
        else if (back == MenuScreen::Multiplayer) bg = bgMulti_;
    }
    r.drawGradient2D(0, 0, W, H, Color(0.10f,0.11f,0.11f), Color(0.02f,0.03f,0.03f));
    if (bg) r.drawImage2D(0, 0, W, H, bg, Color(0.78f,0.78f,0.78f,1.0f));
    r.drawRect2D(0, 0, W, H, Color(0.0f,0.0f,0.0f,0.35f));
    // Settings is a modal panel over the opener's backdrop: it draws itself and nothing of
    // the list/new-screen layout below applies to it.
    if (screen_ == MenuScreen::Settings) { renderSettings(r, text, now); return; }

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
        // Settings + debug level select buttons top-right
        r.drawRect2D(W - 388*s, 28*s, 170*s, 66*s, Color(0.05f,0.07f,0.07f,0.8f));
        r.drawRectOutline2D(W - 388*s, 28*s, 170*s, 66*s, Color(0.55f,0.87f,0.28f,0.55f), 1*s);
        text.drawCentered(r, W - 303*s, 38*s, "НАСТРОЙКИ", 12*s, white);
        text.drawCentered(r, W - 303*s, 60*s, "F2", 14*s, lime);
        r.drawRect2D(W - 200*s, 28*s, 170*s, 66*s, Color(0.05f,0.07f,0.07f,0.8f));
        r.drawRectOutline2D(W - 200*s, 28*s, 170*s, 66*s, dim, 1*s);
        text.drawCentered(r, W - 115*s, 38*s, "ТЕСТ УРОВНЕЙ", 12*s, white);
        text.drawCentered(r, W - 115*s, 60*s, "F1", 14*s, lime);

        // Three mode tiles: full-bleed backdrops (B&W + accent art, data/art/tile_*.png) in
        // place of the old icons. At rest each tile shows its greyscale copy; the tile under
        // the pointer comes back in its native colour.
        const char* titles[3] = {"СПЕЦОПЕРАЦИИ", "КАМПАНИЯ", "МУЛЬТИПЛЕЕР"};
        const MenuScreen mode[3] = {MenuScreen::SpecOps, MenuScreen::Campaign, MenuScreen::Multiplayer};
        for (int i = 0; i < 3; ++i) {
            float tw = W * 0.27f, th = H * 0.26f;
            float tx = W * (0.04f + i * 0.31f), ty = H * 0.43f;
            bool active = (i == selected_);
            bool locked = (i == 1);
            bool hovered = (i == hoverTile_);
            r.drawRect2D(tx, ty, tw, th, active ? Color(0.12f,0.17f,0.10f,0.90f) : Color(0.04f,0.05f,0.05f,0.78f));
            if (tileArt_[i]) {
                const unsigned tex = (hovered || !tileGray_[i]) ? tileArt_[i] : tileGray_[i];
                r.drawImageUV2D(tx, ty, tw, th, tex, 0.0f, 0.0f, 1.0f, 1.0f,
                                locked ? Color(0.62f,0.64f,0.66f,1.0f) : Color(1,1,1,1));
                // Darken the frame a touch (less on hover) and add a footer band so the
                // title always reads over the picture.
                r.drawRect2D(tx, ty, tw, th, Color(0.0f,0.0f,0.0f, hovered ? 0.10f : 0.22f));
                r.drawGradient2D(tx, ty + th - 56*s, tw, 56*s, Color(0.0f,0.0f,0.0f,0.0f), Color(0.0f,0.0f,0.0f,0.72f));
            }
            r.drawRectOutline2D(tx, ty, tw, th, active ? lime : (hovered ? Color(0.85f,0.9f,0.85f,0.85f) : Color(0.6f,0.65f,0.6f,0.55f)),
                                active || hovered ? 2*s : 1*s);
            text.drawCentered(r, tx + tw*0.5f, ty + th - 40*s, titles[i], 19*s,
                              active || hovered ? white : Color(0.75f,0.78f,0.78f));
            if (locked) text.drawCentered(r, tx + tw*0.5f, ty + th - 20*s, "ЗАБЛОКИРОВАНА", 12*s, Color(0.85f,0.30f,0.25f));
        }
        // Description bar
        r.drawRect2D(W*0.22f, H*0.77f, W*0.56f, 66*s, Color(0.02f,0.03f,0.03f,0.82f));
        r.drawRectOutline2D(W*0.22f, H*0.77f, W*0.56f, 66*s, dim, 1*s);
        text.drawCentered(r, W*0.5f, H*0.79f, currentDesc_, 15*s, white);
        text.drawCentered(r, W*0.5f, H*0.94f, "ENTER / ЛКМ — ВЫБОР   •   F1 — ТЕСТОВЫЕ УРОВНИ   •   F2 — НАСТРОЙКИ", 11*s, dim);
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
