#include "survival.hpp"
#include "renderer.hpp"
#include "text.hpp"
#include "log.hpp"
#include <algorithm>
#include <cmath>
#include "nav.hpp"

namespace enc {

namespace {
constexpr float kBreakTime = 30.0f;          // seconds between waves
constexpr float kFadeTime = 1.5f;            // black-screen fade after loading
constexpr float kBodyTime = 2.5f;            // how long a dead opponent stays on the ground
constexpr float kShopRange = 2.4f;           // XZ distance for the F prompt
constexpr int kMaxWave = 30;
} // namespace

float SurvivalMode::rand01() {
    // small deterministic LCG: wave composition must be reproducible for tests
    rng_ = std::fmod(rng_ * 12.9898f + 0.2467f, 1.0f);
    if (rng_ < 0.0f) rng_ += 1.0f;
    return rng_;
}

SurvivalDifficulty survivalDifficultyFor(const std::string& map) {
    // The light district is the entry level; the desert town is the harder one.
    return map == "city_block" ? SurvivalDifficulty::Light : SurvivalDifficulty::Medium;
}

Vec3 survivalShopFor(const std::string& map) {
    // Laptop crate positions, found on free floor of each map (clear of solid boxes).
    if (map == "city_block") return Vec3(-11.0f, 0.0f, 0.0f);
    if (map == "arab_town") return Vec3(8.0f, 0.0f, -11.0f);
    return Vec3(0.0f);
}

std::string survivalPistolFor(SurvivalDifficulty d) {
    // Light: the weak 7.65 mm. Medium: the heavy .50 pistol.
    return d == SurvivalDifficulty::Light ? "Mantis-7" : "Apex .50";
}

const std::vector<ShopCategory>& shopCategories() {
    static const std::vector<ShopCategory> cats = {
        {WeaponClass::Pistol,        "Пистолеты",             150},
        {WeaponClass::MachinePistol, "Пистолеты-пулемёты",    420},
        {WeaponClass::PDW,           "ПДВ (PDW)",             560},
        {WeaponClass::AssaultRifle,  "Штурмовые винтовки",    640},
        {WeaponClass::Shotgun,       "Дробовики",             520},
        {WeaponClass::Sniper,        "Снайперские винтовки",  980},
        {WeaponClass::LMG,           "Ручные пулемёты",       880},
    };
    return cats;
}

void SurvivalMode::begin(const std::string& map, SurvivalDifficulty diff, const std::vector<Vec3>& entryPoints,
                         Vec3 shopPos, float now) {
    (void)now;
    active_ = true;
    map_ = map;
    diff_ = diff;
    entry_ = entryPoints;
    shopPos_ = shopPos;
    enemies_.clear();
    waveSpawned_ = false;
    phase_ = Phase::Fight;
    wave_ = 0;
    clearedWaves_ = 0;
    money_ = 0;
    kills_ = 0;
    spawnedThisWave_ = 0;
    breakLeft_ = 0.0f;
    fadeT_ = kFadeTime;
    shopOpen_ = false;
    shopLevel_ = 0;
    shopCat_ = 0;
    shopSel_ = 0;
    rng_ = 0.37f;
    if (entry_.empty()) LOGW_C("survival", "map '" + map + "' has no enemy entry points; waves stay empty");
    wave_ = 1;
    spawnWave();
}

void SurvivalMode::end() {
    active_ = false;
    enemies_.clear();
    entry_.clear();
    shopOpen_ = false;
}

const char* enemyTypeName(EnemyType t) {
    switch (t) {
        case EnemyType::Shotgunner: return "Боец с дробовиком";
        case EnemyType::SmgGunner: return "Боец с ПП";
        case EnemyType::RifleLight: return "Боец со штурмовой винтовкой";
        case EnemyType::RifleMid: return "Боец со средней винтовкой";
        case EnemyType::Armored: return "Бронированный боец";
        case EnemyType::Miner: return "Минёр";
        case EnemyType::Suicide: return "Смертник";
        case EnemyType::Dog: return "Собака";
        case EnemyType::DogC4: return "Собака с C4";
        case EnemyType::JuggLight: return "Лёгкий джаггернаут";
        case EnemyType::JuggArmored: return "Бронированный джаггернаут";
        case EnemyType::Helicopter: return "Боевой вертолёт";
    }
    return "?";
}

namespace {
void add(std::vector<SpawnGroup>& g, EnemyType t, int c) { if (c > 0) g.push_back({t, c}); }
}

// Waves from the level design brief. Light and medium follow the same skeleton with their
// own wave numbers; `med` adds two infantry to every infantry group on the medium level.
std::vector<SpawnGroup> wavePlan(SurvivalDifficulty d, int w) {
    std::vector<SpawnGroup> g;
    const bool med = d == SurvivalDifficulty::Medium;
    const int bonus = med ? 2 : 0;
    if (!med) {
        if (w <= 3) { add(g, EnemyType::Shotgunner, 3 + w / 2 + bonus); if (w == 3) add(g, EnemyType::Dog, 2); }
        else if (w <= 9) {
            if (w == 6) add(g, EnemyType::Helicopter, 2);
            else add(g, EnemyType::SmgGunner, 3 + w / 2 + bonus);
            if (w >= 7) add(g, EnemyType::Suicide, 2 + (w - 6) / 2);
            if (w == 9) add(g, EnemyType::Dog, 3);
        }
        else if (w == 10) add(g, EnemyType::JuggLight, 1);
        else if (w <= 14) {
            add(g, EnemyType::RifleLight, 3 + (w - 10) / 2 + bonus);
            if (w >= 13) add(g, EnemyType::Suicide, 2);
            if (w == 14) add(g, EnemyType::Dog, 2);
        }
        else if (w == 15) { add(g, EnemyType::Helicopter, 2); add(g, EnemyType::JuggLight, 2); }
        else if (w <= 19) {
            add(g, EnemyType::RifleMid, 3 + (w - 15) / 2 + bonus);
            if (w >= 18) add(g, EnemyType::Suicide, 2);
            if (w == 19) add(g, EnemyType::Dog, 3);
        }
        else if (w == 20) add(g, EnemyType::JuggLight, 3);
        else if (w < 25 || (w > 25 && (w - 26) % 4 != 3)) {
            // 21+: armoured infantry (fixed size), then miners, suicide and C4 dogs join
            add(g, EnemyType::Armored, 4);
            if (w >= 22) { add(g, EnemyType::Miner, 2); add(g, EnemyType::Helicopter, 1); }
            if (w >= 23) add(g, EnemyType::Suicide, 2);
            if (w >= 24) add(g, EnemyType::DogC4, 2);
        }
        else { add(g, EnemyType::JuggLight, 2); add(g, EnemyType::JuggArmored, 1); }   // 25, then every 4th
        return g;
    }
    // medium
    if (w <= 3) { add(g, EnemyType::Shotgunner, 4 + w / 2 + bonus); if (w == 3) add(g, EnemyType::Dog, 2); }
    else if (w <= 8) {
        if (w == 6) add(g, EnemyType::Helicopter, 2);
        else add(g, EnemyType::SmgGunner, 4 + w / 2 + bonus);
        if (w >= 7) add(g, EnemyType::Suicide, 2);
        if (w == 8) add(g, EnemyType::Dog, 2);
    }
    else if (w == 9) add(g, EnemyType::JuggLight, 1);
    else if (w <= 11) {
        add(g, EnemyType::RifleLight, 3 + (w - 10) + bonus);
        if (w == 11) { add(g, EnemyType::Suicide, 2); add(g, EnemyType::Dog, 2); }
    }
    else if (w == 12) add(g, EnemyType::JuggLight, 2);
    else if (w <= 14) {
        add(g, EnemyType::RifleLight, 3 + bonus);
        add(g, EnemyType::Miner, 2);
        add(g, EnemyType::Suicide, 2);
        add(g, EnemyType::Dog, 2);
    }
    else if (w == 15) add(g, EnemyType::Helicopter, 2);
    else if (w <= 17) add(g, EnemyType::RifleMid, 3 + (w - 16) + bonus);
    else if (w == 18) { add(g, EnemyType::JuggLight, 1); add(g, EnemyType::JuggArmored, 1); }
    else if (w <= 20) {
        add(g, EnemyType::RifleMid, 3 + bonus);
        add(g, EnemyType::Suicide, 2);
        add(g, EnemyType::DogC4, 2);
    }
    else if (w == 21) add(g, EnemyType::JuggLight, 3);
    else if (w <= 23) {
        add(g, EnemyType::Armored, 4);
        add(g, EnemyType::DogC4, 2);
        add(g, EnemyType::Miner, 2);
        add(g, EnemyType::Suicide, 2);
    }
    else if (w == 24) add(g, EnemyType::Helicopter, 3);
    else {
        // 25+: four infantry waves (each with a helicopter), then a helicopter with three juggernauts
        if ((w - 25) % 5 == 4) { add(g, EnemyType::Helicopter, 1); add(g, EnemyType::JuggArmored, 2); add(g, EnemyType::JuggLight, 1); }
        else {
            add(g, EnemyType::Armored, 4);
            add(g, EnemyType::DogC4, 2);
            add(g, EnemyType::Miner, 2);
            add(g, EnemyType::Suicide, 2);
            add(g, EnemyType::Helicopter, 1);
        }
    }
    return g;
}

namespace {
struct TypeStats {
    float hp, speed, sight, range, interval, scale;
    float nearDist, dmgNear, dmgFar;   // shots: full damage inside nearDist, dmgFar beyond
    bool melee, exploder;
};
TypeStats statsOf(EnemyType t) {
    switch (t) {
        case EnemyType::Shotgunner:  return {60, 2.0f, 26, 12, 1.4f, 1.0f, 8, 14, 5, false, false};
        case EnemyType::SmgGunner:   return {60, 2.6f, 28, 18, 0.14f, 1.0f, 10, 6, 5, false, false};
        case EnemyType::RifleLight:  return {80, 2.2f, 34, 32, 0.38f, 1.0f, 20, 8, 7, false, false};
        case EnemyType::RifleMid:    return {100, 2.2f, 36, 36, 0.24f, 1.0f, 20, 10, 8, false, false};
        case EnemyType::Armored:     return {170, 2.0f, 36, 36, 0.20f, 1.0f, 20, 10, 9, false, false};
        case EnemyType::Miner:       return {80, 2.0f, 30, 30, 0.40f, 1.0f, 20, 8, 7, false, false};
        case EnemyType::Suicide:     return {50, 4.2f, 40, 1.6f, 0.0f, 1.0f, 0, 0, 0, false, true};
        case EnemyType::Dog:         return {40, 5.5f, 30, 1.5f, 0.9f, 0.55f, 0, 18, 18, true, false};
        case EnemyType::DogC4:       return {40, 5.5f, 30, 1.6f, 0.0f, 0.55f, 0, 0, 0, false, true};
        case EnemyType::JuggLight:   return {450, 1.3f, 30, 30, 0.15f, 1.9f, 20, 12, 12, false, false};
        case EnemyType::JuggArmored: return {700, 1.2f, 30, 30, 0.15f, 2.0f, 20, 14, 14, false, false};
        case EnemyType::Helicopter:  return {300, 0.0f, 0, 0, 1.0f, 1.0f, 0, 0, 0, false, false};
    }
    return {60, 2.0f, 30, 20, 1.0f, 1.0f, 10, 8, 5, false, false};
}
} // namespace

void SurvivalMode::spawnWave() {
    enemies_.clear();
    spawnedThisWave_ = 0;
    waveSpawned_ = true;
    if (entry_.empty()) return;
    for (const SpawnGroup& grp : wavePlan(diff_, wave_)) {
        if (grp.type == EnemyType::Helicopter) {
            // No flight model yet: the helicopters of this wave are counted and skipped.
            helisSkipped_ += grp.count;
            continue;
        }
        const TypeStats st = statsOf(grp.type);
        for (int i = 0; i < grp.count; ++i) {
            Vec3 e = entry_[size_t(std::min(int(rand01() * float(entry_.size())), int(entry_.size()) - 1))];
            SurvivalEnemy en;
            en.type = grp.type;
            en.faction = Faction::Hostile;
            en.home = Vec3(e.x, e.y - 1.7f, e.z);      // entry points are eye height
            en.pos = en.home + Vec3((rand01() - 0.5f) * 2.0f, 0.0f, (rand01() - 0.5f) * 2.0f);
            en.target = en.pos;
            en.yaw = std::atan2(-en.home.x, -en.home.z);  // face the middle of the map
            en.targetT = 1.0f + rand01() * 3.0f;
            en.hp = en.maxHp = st.hp;
            en.speed = st.speed;
            en.sight = st.sight;
            en.range = st.range;
            en.interval = st.interval;
            en.scale = st.scale;
            enemies_.push_back(en);
        }
        spawnedThisWave_ += grp.count;
    }
    noteWaveRecord(wave_);
    LOGI_C("survival", "wave " + std::to_string(wave_) + ": " + std::to_string(enemies_.size()) + " units");
}

void SurvivalMode::wander(SurvivalEnemy& e, float dt) {
    // Patrol: a slow stroll around the entry point (units that have not noticed the player).
    e.targetT -= dt;
    if (e.targetT <= 0.0f) {
        float a = rand01() * 6.2831853f, r = rand01() * 5.0f;
        e.target = e.home + Vec3(std::sin(a) * r, 0.0f, std::cos(a) * r);
        e.targetT = 3.0f + rand01() * 3.0f;
    }
    Vec3 d = e.target - e.pos;
    d.y = 0.0f;
    float len = std::sqrt(d.x * d.x + d.z * d.z);
    if (len < 0.05f) return;
    float step = std::min(len, 0.8f * dt);
    e.pos += Vec3(d.x / len * step, 0.0f, d.z / len * step);
    e.yaw = std::atan2(-d.x, -d.z);
}

void SurvivalMode::think(SurvivalEnemy& e, float dt, const SurvivalTarget& t) {
    const TypeStats st = statsOf(e.type);
    if (e.faction != Faction::Hostile) return;   // friendly AI: not yet (no allies spawn)
    const Vec3 eyeP = t.pos + Vec3(0, 1.6f, 0);
    const Vec3 eyeE = e.pos + Vec3(0, 1.5f, 0);
    Vec3 dd = t.pos - e.pos; dd.y = 0.0f;
    const float dist = std::sqrt(dd.x * dd.x + dd.z * dd.z);
    const bool seen = dist < e.sight && t.clearLine && t.clearLine(eyeE, eyeP);
    if (seen) e.alertT = 8.0f;
    if (e.alertT <= 0.0f) { wander(e, dt); return; }
    e.alertT -= dt;
    e.cooldown -= dt;
    e.yaw = std::atan2(-dd.x, -dd.z);
    // Close enough to act: exploders detonate, biters bite, shooters fire.
    if (st.exploder && dist <= st.range) {
        // smash into the player: damage falls off to zero at 4 m
        float dmg = (e.type == EnemyType::DogC4 ? 60.0f : 70.0f) * std::max(0.0f, 1.0f - dist / 4.0f);
        pendingDamage_ += dmg;
        e.alive = false; e.deadT = 0.0f; e.hp = 0.0f;
        return;
    }
    if (st.melee && dist <= st.range) {
        if (e.cooldown <= 0.0f) { pendingDamage_ += st.dmgNear; e.cooldown = e.interval; }
        return;
    }
    if (!st.melee && st.interval > 0.0f && dist <= e.range && seen) {
        if (e.cooldown <= 0.0f) {
            // aim: hit chance falls with range; a burst of misses at long range is normal
            float acc = std::max(0.15f, std::min(0.85f, 1.0f - dist / (e.range * 1.2f)));
            if (rand01() < acc) pendingDamage_ += dist <= st.nearDist ? st.dmgNear : st.dmgFar;
            e.cooldown = e.interval * (0.8f + 0.4f * rand01());
        }
        return;
    }
    // move: follow the navigation path, re-planned every 0.6 s
    if (e.speed <= 0.0f) return;
    e.repathT -= dt;
    if (e.repathT <= 0.0f || e.pathIdx >= e.path.size()) {
        e.repathT = 0.6f;
        if (nav_.built() && nav_.findPath(e.pos, t.pos, e.path)) e.pathIdx = 0;
        else { e.path.clear(); e.pathIdx = 0; }
    }
    Vec3 goal = (e.pathIdx < e.path.size()) ? e.path[e.pathIdx] : t.pos;
    Vec3 step = goal - e.pos; step.y = 0.0f;
    float len = std::sqrt(step.x * step.x + step.z * step.z);
    if (len < 0.3f && e.pathIdx < e.path.size()) { e.pathIdx++; return; }
    if (len < 1e-3f) return;
    float mv = std::min(len, e.speed * dt);
    e.pos += Vec3(step.x / len * mv, 0.0f, step.z / len * mv);
    e.yaw = std::atan2(-step.x, -step.z);
}

void SurvivalMode::update(float dt, float now, bool skipBreak) {
    SurvivalTarget none;
    update(dt, now, skipBreak, none);
}

void SurvivalMode::update(float dt, float now, bool skipBreak, const SurvivalTarget& target) {
    (void)now;
    if (!active_) return;
    fadeT_ = std::max(0.0f, fadeT_ - dt);
    for (auto& e : enemies_) {
        if (!e.alive) { e.deadT += dt; continue; }
        if (target.present) think(e, dt, target);
        else wander(e, dt);
    }
    if (phase_ == Phase::Fight) {
        // a wave of helicopters alone has no ground units: it clears at once
        if (waveSpawned_ && aliveCount() == 0) {
            // Wave cleared: payout, then the break before the next one.
            int bonus = 150 + 50 * wave_;
            money_ += bonus;
            clearedWaves_++;
            phase_ = Phase::Break;
            breakLeft_ = kBreakTime;
            LOGI_C("survival", "wave " + std::to_string(wave_) + " cleared, +" + std::to_string(bonus));
        }
    } else {
        breakLeft_ -= dt;
        if (skipBreak || breakLeft_ <= 0.0f) {
            wave_ = std::min(wave_ + 1, kMaxWave);
            phase_ = Phase::Fight;
            spawnWave();
        }
    }
    clearDead();
}

void SurvivalMode::clearDead() {
    enemies_.erase(std::remove_if(enemies_.begin(), enemies_.end(),
                                  [](const SurvivalEnemy& e) { return !e.alive && e.deadT > kBodyTime; }),
                   enemies_.end());
}

int SurvivalMode::aliveCount() const {
    int n = 0;
    for (const auto& e : enemies_) if (e.alive) n++;
    return n;
}

bool SurvivalMode::shotHit(const Vec3& origin, const Vec3& dir, float maxDist, float damage) {
    if (!active_) return false;
    int best = -1;
    float bestT = maxDist;
    for (size_t i = 0; i < enemies_.size(); ++i) {
        const SurvivalEnemy& e = enemies_[i];
        if (!e.alive) continue;
        // capsule approximated by a sphere at chest height
        Vec3 c = e.pos + Vec3(0, 1.0f, 0);
        const float r = 0.45f;
        Vec3 oc = origin - c;
        float b = glm::dot(oc, dir);
        float cc = glm::dot(oc, oc) - r * r;
        float disc = b * b - cc;
        if (disc < 0.0f) continue;
        float t = -b - std::sqrt(disc);
        if (t < 0.0f) t = -b + std::sqrt(disc);   // origin inside the sphere
        if (t >= 0.0f && t < bestT) { bestT = t; best = int(i); }
    }
    if (best < 0) return false;
    SurvivalEnemy& e = enemies_[size_t(best)];
    e.hp -= damage;
    if (e.hp <= 0.0f) {
        e.alive = false;
        e.deadT = 0.0f;
        kills_++;
        money_ += 40 + 5 * wave_;
    }
    return true;
}

bool SurvivalMode::spend(int amount) {
    if (amount < 0 || money_ < amount) return false;
    money_ -= amount;
    return true;
}

float SurvivalMode::fade() const { return fadeT_ / kFadeTime; }

bool SurvivalMode::nearShop(const Vec3& p) const {
    if (!active_) return false;
    float dx = p.x - shopPos_.x, dz = p.z - shopPos_.z;
    return dx * dx + dz * dz <= kShopRange * kShopRange;
}

void SurvivalMode::openShop() {
    if (!active_ || !shopUnlocked()) return;
    shopOpen_ = true;
    shopLevel_ = 0;
    shopSel_ = 0;
}

void SurvivalMode::closeShop() {
    shopOpen_ = false;
    shopLevel_ = 0;
}

SurvivalMode::ShopAction SurvivalMode::shopKey(Key k, int listSize, const std::vector<std::string>& weaponsOfCat) {
    ShopAction a;
    if (!shopOpen_) return a;
    int n = std::max(1, listSize);
    if (k == Key::Up) shopSel_ = (shopSel_ + n - 1) % n;
    else if (k == Key::Down) shopSel_ = (shopSel_ + 1) % n;
    else if (k == Key::Escape || k == Key::Backspace) {
        if (shopLevel_ == 1) { shopLevel_ = 0; shopSel_ = shopCat_; }
        else { closeShop(); a.close = true; }
    } else if (k == Key::Enter) {
        if (shopLevel_ == 0) {
            shopCat_ = shopSel_;
            shopLevel_ = 1;
            shopSel_ = 0;
            a.category = shopCat_;
        } else if (shopSel_ >= 0 && shopSel_ < int(weaponsOfCat.size())) {
            a.buy = true;
            a.weapon = weaponsOfCat[size_t(shopSel_)];
        }
    }
    return a;
}

void SurvivalMode::noteWaveRecord(int reached) {
    if (reached > bestWave_) bestWave_ = reached;
}

// ------------------------------------------------------------------ drawing

void renderSurvivalFade(Renderer& r, const SurvivalMode& s) {
    float a = s.fade();
    if (a <= 0.001f) return;
    r.drawRect2D(0, 0, float(r.width()), float(r.height()), Color(0.0f, 0.0f, 0.0f, a));
}

void renderSurvivalHud(Renderer& r, Text& text, const SurvivalMode& s, float now) {
    (void)now;
    if (!s.active()) return;
    float W = float(r.width()), H = float(r.height());
    float sc = H / 720.0f;
    Color white(0.93f, 0.95f, 0.95f), lime(0.55f, 0.87f, 0.28f), dim(0.62f, 0.66f, 0.66f);
    // Wave counter under the minimap (minimap: y 24..200 at this scale).
    text.draw(r, 24 * sc, 212 * sc, "ВОЛНА " + std::to_string(s.wave()), 20 * sc, white);
    // Money, top right under the journal hint.
    text.drawRight(r, W - 22 * sc, 60 * sc, "ДЕНЬГИ  $" + std::to_string(s.money()), 18 * sc, lime);
    // Break countdown in the upper middle of the screen.
    if (s.onBreak()) {
        int sec = int(std::ceil(std::max(0.0f, s.breakLeft())));
        text.drawCentered(r, W * 0.5f, 70 * sc,
                          "СЛЕДУЮЩАЯ ВОЛНА ЧЕРЕЗ " + std::to_string(sec) + " с", 22 * sc, white);
        text.drawCentered(r, W * 0.5f, 100 * sc, "F5 — пропустить перерыв", 15 * sc, dim);
    } else if (s.aliveCount() > 0) {
        text.drawCentered(r, W * 0.5f, 70 * sc,
                          "ОСТАЛОСЬ: " + std::to_string(s.aliveCount()), 18 * sc, dim);
    }
}

void renderSurvivalShop(Renderer& r, Text& text, const SurvivalMode& s, const WeaponLibrary& lib, int money) {
    if (!s.shopOpen()) return;
    float W = float(r.width()), H = float(r.height());
    float sc = H / 720.0f;
    Color white(0.93f, 0.95f, 0.95f), lime(0.55f, 0.87f, 0.28f), dim(0.62f, 0.66f, 0.66f);
    r.drawRect2D(0, 0, W, H, Color(0.0f, 0.0f, 0.0f, 0.55f));
    float pw = 460 * sc, rowH = 26 * sc;
    const auto& cats = shopCategories();
    std::vector<std::string> names;
    if (s.shopLevel() == 1) names = lib.names(cats[size_t(s.shopCat())].cls);
    const int rows = s.shopLevel() == 0 ? int(cats.size()) : int(names.size());
    int visible = 12;
    int first = std::max(0, std::min(s.shopSel() - visible / 2, std::max(0, rows - visible)));
    int shown = std::min(visible, rows - first);
    float ph = 90 * sc + float(shown) * rowH + 50 * sc;
    float px = (W - pw) * 0.5f, py = std::max(20 * sc, (H - ph) * 0.5f);
    r.drawRect2D(px, py, pw, ph, Color(0.04f, 0.05f, 0.05f, 0.94f));
    r.drawRect2D(px, py + 42 * sc, pw, 1.5f * sc, Color(0.55f, 0.87f, 0.28f, 0.55f));
    text.drawCentered(r, px + pw * 0.5f, py + 12 * sc, "АРСЕНАЛ ВООРУЖЕНИЯ", 20 * sc, white);
    text.drawRight(r, px + pw - 14 * sc, py + 14 * sc, "$" + std::to_string(money), 18 * sc, lime);
    float y = py + 52 * sc;
    for (int k = 0; k < shown; ++k) {
        int i = first + k;
        bool sel = (i == s.shopSel());
        if (sel) r.drawRect2D(px + 10 * sc, y - 2 * sc, pw - 20 * sc, rowH, Color(0.30f, 0.44f, 0.22f, 0.70f));
        if (s.shopLevel() == 0) {
            const ShopCategory& c = cats[size_t(i)];
            text.draw(r, px + 20 * sc, y + 2 * sc, c.caption, 16 * sc, sel ? Color(1, 1, 1) : white);
            text.drawRight(r, px + pw - 20 * sc, y + 2 * sc, "от $" + std::to_string(c.price), 15 * sc, dim);
        } else {
            const ShopCategory& c = cats[size_t(s.shopCat())];
            const WeaponDef* d = lib.get(names[size_t(i)]);
            text.draw(r, px + 20 * sc, y + 2 * sc, names[size_t(i)], 16 * sc, sel ? Color(1, 1, 1) : white);
            bool can = money >= c.price;
            text.drawRight(r, px + pw - 20 * sc, y + 2 * sc, "$" + std::to_string(c.price),
                           15 * sc, can ? lime : Color(0.8f, 0.35f, 0.3f));
            (void)d;
        }
        y += rowH;
    }
    std::string hint = s.shopLevel() == 0
        ? "ENTER — выбрать категорию    ESC — закрыть"
        : "ENTER — купить (заменит оружие в руках)    ESC — назад";
    text.drawCentered(r, px + pw * 0.5f, py + ph - 30 * sc, hint, 13 * sc, dim);
}

} // namespace enc
