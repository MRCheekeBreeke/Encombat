#pragma once
#include "common.hpp"
#include "input.hpp"
#include "weapons.hpp"

namespace enc {

class Renderer;
class Text;
class Player;

// Survival mode (session 17). Waves of scripted opponents stand at the level's enemy entry
// points and wander around them. They are NOT bots: they never shoot and never chase the
// player, they only take damage and count toward the wave. Bots belong to multiplayer.
//
// Flow: the first wave starts as soon as the map is playable. Clearing a wave pays out and
// opens a 30 s break (F5 skips it). Money comes from kills and from cleared waves; the
// weapon shop (the laptop crate, F) is open from the end of wave 1 on.
enum class SurvivalDifficulty { Light, Medium };

struct SurvivalEnemy {
    Vec3 home{0};          // spawn point (feet)
    Vec3 pos{0};           // feet position
    Vec3 target{0};        // current wander target
    float yaw = 0.0f;
    float hp = 100.0f;
    float targetT = 0.0f;  // seconds until a new wander target
    float deadT = 0.0f;    // time since death (body stays for a moment)
    bool alive = true;
};

class SurvivalMode {
public:
    // Starts a run on `map` with the given entry points (eye height, as level spawns) and
    // the shop position. Wave 1 begins immediately.
    void begin(const std::string& map, SurvivalDifficulty diff, const std::vector<Vec3>& entryPoints,
               Vec3 shopPos, float now);
    void end();
    bool active() const { return active_; }
    const std::string& map() const { return map_; }
    SurvivalDifficulty difficulty() const { return diff_; }

    // Advances waves, wandering and the loading fade. `skipBreak` is the F5 press.
    void update(float dt, float now, bool skipBreak);

    // A hitscan shot from `origin` along `dir`; `maxDist` is the distance to the nearest
    // world hit. Returns true if an opponent was hit (damage/kill rewards applied inside).
    bool shotHit(const Vec3& origin, const Vec3& dir, float maxDist, float damage);

    // Money
    int money() const { return money_; }
    bool spend(int amount);
    // Waves
    int wave() const { return wave_; }
    bool onBreak() const { return phase_ == Phase::Break; }
    float breakLeft() const { return breakLeft_; }
    bool shopUnlocked() const { return clearedWaves_ >= 1; }
    int kills() const { return kills_; }
    int aliveCount() const;
    const std::vector<SurvivalEnemy>& enemies() const { return enemies_; }
    // Remaining black-screen fade after the loading screen (1 = full black, 0 = clear).
    float fade() const;

    // Shop: the laptop crate near the player
    Vec3 shopPos() const { return shopPos_; }
    bool nearShop(const Vec3& p) const;
    bool shopOpen() const { return shopOpen_; }
    int shopLevel() const { return shopLevel_; }   // 0 categories, 1 weapons of a category
    int shopCat() const { return shopCat_; }
    int shopSel() const { return shopSel_; }
    void openShop();
    void closeShop();
    // Up/Down/Enter/Esc handling; returns a weapon name when one is picked (then `buy` is true).
    // `listSize` is the row count of the current level (categories or weapons).
    struct ShopAction { bool buy = false; bool close = false; std::string weapon; int category = -1; };
    ShopAction shopKey(Key k, int listSize, const std::vector<std::string>& weaponsOfCat);
    void setShopCategory(int c) { shopCat_ = c; }

    // Diagnostics for the HUD and tests
    int enemiesSpawnedThisWave() const { return spawnedThisWave_; }
    void noteWaveRecord(int reached);
    int bestWave() const { return bestWave_; }

private:
    enum class Phase { Fight, Break };
    void spawnWave();
    void wander(SurvivalEnemy& e, float dt);
    void clearDead();

    bool active_ = false;
    std::string map_;
    SurvivalDifficulty diff_ = SurvivalDifficulty::Light;
    std::vector<Vec3> entry_;
    std::vector<SurvivalEnemy> enemies_;
    Phase phase_ = Phase::Fight;
    int wave_ = 0;
    int clearedWaves_ = 0;
    int money_ = 0;
    int kills_ = 0;
    int spawnedThisWave_ = 0;
    int bestWave_ = 0;
    float breakLeft_ = 0.0f;
    float fadeT_ = 0.0f;
    float rng_ = 0.37f;
    Vec3 shopPos_{0};
    bool shopOpen_ = false;
    int shopLevel_ = 0;
    int shopCat_ = 0;
    int shopSel_ = 0;
    float rand01();
};

// Which survival map uses which difficulty, and where its laptop crate stands.
SurvivalDifficulty survivalDifficultyFor(const std::string& map);
Vec3 survivalShopFor(const std::string& map);
// Shop categories: weapon class, caption and price of every weapon of that class.
struct ShopCategory { WeaponClass cls; const char* caption; int price; };
const std::vector<ShopCategory>& shopCategories();
// Loadout the run starts with (difficulty-dependent pistol) and its reserve.
std::string survivalPistolFor(SurvivalDifficulty d);

// Draw helpers (2D). The shop is a centred panel over the frame.
void renderSurvivalHud(Renderer& r, Text& text, const SurvivalMode& s, float now);
void renderSurvivalFade(Renderer& r, const SurvivalMode& s);
void renderSurvivalShop(Renderer& r, Text& text, const SurvivalMode& s, const WeaponLibrary& lib, int money);

} // namespace enc
