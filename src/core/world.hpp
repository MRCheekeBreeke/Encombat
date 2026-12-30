#pragma once
#include "common.hpp"
#include "physics.hpp"

namespace enc {

struct LevelBox {
    Vec3 pos, size, color{1,1,1};
    std::string texture;
    int material = 0;
    bool solid = true;
};
struct LevelProp {
    Vec3 pos, size;
    std::string model, texture;
    float mass = 5;
    int material = 0;
    int shape = 0; // 0 box, 1 sphere, 2 cylinder
};
struct LevelWeapon {
    Vec3 pos;
    std::string defName;
    std::vector<std::string> attachments;
};
struct SpawnPoint { Vec3 pos; float yaw = 0; };
struct Target { Vec3 pos, size; int type = 0; bool hit = false; };

// .elvl binary level format (no JSON): see tools/make_assets.py
struct Level {
    std::string name, author, description;
    uint32_t skyHex = 0x8ca0b4, fogHex = 0x8ca0b4;
    bool night = false, nvAvailable = false;
    std::vector<LevelBox> boxes;
    std::vector<LevelProp> props;
    std::vector<LevelWeapon> weapons;
    std::vector<SpawnPoint> spawns;
    std::vector<Target> targets;
};

class World {
public:
    bool load(const std::string& dataDir, const std::string& mapName);
    void render(class Renderer& r, class TextureManager& tex, class ModelManager& models) const;
    bool traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const;
    bool moveCapsule(const Vec3& from, const Vec3& to, float radius, float height, Vec3& resolved) const;
    const Level& level() const { return level_; }
    const std::vector<LevelWeapon>& groundWeapons() const { return level_.weapons; }
    const std::string& currentMap() const { return mapName_; }
    std::vector<std::string> availableMaps(const std::string& dataDir) const;
    Vec3 spawnPos(int index = 0) const;
    float spawnYaw(int index = 0) const;
    void hitTarget(int idx);
    int targetsHit() const;
    int targetCount() const { return int(level_.targets.size()); }
private:
    std::string mapName_;
    Level level_;
};

} // namespace enc
