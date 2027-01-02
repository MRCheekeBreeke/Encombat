#pragma once
#include "common.hpp"
#include "physics.hpp"
#include "renderer.hpp"

namespace enc {

struct LevelBox {
    Vec3 pos, size, color{1,1,1};
    std::string texture;
    std::string topTexture;  // optional roof texture for the +Y face (level v5)
    int material = 0;
    bool solid = true;
    bool visible = true;     // invisible boundary walls are solid but never drawn
    float yaw = 0.0f;        // rotation around Y (radians); physics/minimap use the AABB
};
// Static decorative model (level v5): trees, vehicles, watchtowers, lamps. Visual only.
struct LevelDeco {
    Vec3 pos;
    float scale = 1.0f, yaw = 0.0f;
    std::string model;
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

// Heightfield terrain (level v3). A regular grid of heights over [originX..originX+(nx-1)*cell] x
// [originZ..originZ+(nz-1)*cell]; sampled bilinearly for rendering, physics and the minimap.
struct Terrain {
    bool present = false;
    float originX = 0, originZ = 0, cell = 5.0f, tile = 8.0f;
    int nx = 0, nz = 0;
    std::string texture;                 // ground texture (gentle slopes / tops)
    std::string texture2;                // rock texture for steep slopes (optional)
    std::vector<float> heights;          // nx * nz row-major (z rows, x columns)
    std::vector<float> normals;          // nx * nz * 3 (precomputed vertex normals)
    // Render meshes (positions / uvs / normals), built once at load: [0] ground, [1] rock.
    std::vector<float> meshVerts, meshUVs, meshNorms;
    std::vector<float> rockVerts, rockUVs, rockNorms;
    float heightAt(float x, float z) const;   // -1e9 when outside the terrain
    Vec3 normalAt(float x, float z) const;
    void buildMesh();
};

// One Lua script embedded in a level file (`.elvl` v6).  A map's logic lives with the
// map, not in the engine: the base map carries its own scripts (ambient wildlife, traffic,
// scripted timelines) and every overlay may add more.
struct LevelScript {
    std::string name;      // cosmetic tag ("snd_test", "proving_ground/night", ...)
    std::string source;    // Lua chunk text
};

// .elvl binary level format (no JSON): see tools/make_assets.py
struct Level {
    std::string name, author, description;
    uint32_t skyHex = 0x8ca0b4, fogHex = 0x8ca0b4;
    bool night = false, nvAvailable = false;
    std::string skyTex = "tex/sky_day.etx";
    float fogStart = 70.0f, fogEnd = 650.0f;
    std::vector<LevelBox> boxes;
    std::vector<LevelDeco> decos;
    std::vector<LevelProp> props;
    std::vector<LevelWeapon> weapons;
    std::vector<SpawnPoint> spawns;        // coop / default player spawns (spawn 0 = map start)
    // Spawn sets (v7): a survival map carries its own enemy entry points (spread along the
    // map edges so waves arrive from outside) and multiplayer player spawns (one per corner).
    // They live in the level file next to the geometry: the engine spawns, the map decides where.
    std::vector<SpawnPoint> enemySpawns;
    std::vector<SpawnPoint> playerSpawns;
    std::vector<Target> targets;
    // Playable area (footprint of the solid geometry, excluding invisible boundary walls
    // and decorative scenery). Used for minimap bounds and physics limits.
    Vec3 boundsMin{-1e9f}, boundsMax{1e9f};
    bool hasBounds = false;
    Terrain terrain;
    // Overlay layers (v6): the map this one was built on (`depends`), and every layer's
    // name from the base outward ("proving_ground", "night_proving_ground").  A base map
    // has an empty dependency list; an overlay inherits the base geometry and adds its own.
    std::vector<std::string> depends;
    std::vector<std::string> layers;
    // Lua scripts from every layer, base first, in load order.
    std::vector<LevelScript> scripts;
};

class World {
public:
    bool load(const std::string& dataDir, const std::string& mapName);
    void render(class Renderer& r, class TextureManager& tex, class ModelManager& models) const;
    bool traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const;
    // Sweeps a vertical capsule (feet at `to`) out of all solid static geometry.
    // Returns true when anything was pushed out.
    bool moveCapsule(const Vec3& from, const Vec3& to, float radius, float height, Vec3& resolved) const;
    // True when the capsule at `foot` intersects any solid geometry.
    bool overlapsSolid(const Vec3& foot, float radius, float height) const;
    // True when the capsule stands on (or within `tol` of) a solid surface.
    bool grounded(const Vec3& foot, float radius, float height, float tol = 0.03f) const;
    // Nearest floor height under the capsule (searches downward from `foot` up to maxDrop).
    bool floorBelow(const Vec3& foot, float radius, float maxDrop, float& floorY) const;
    // Same for dynamic bodies: the top face of a barrel/crate the capsule can stand on.
    bool floorBelowDynamic(const Vec3& foot, float radius, float maxDrop, float& floorY) const;
    const Level& level() const { return level_; }
    // Terrain height at a world position (-1e9 when the map has no terrain / is outside it).
    float terrainHeight(float x, float z) const { return level_.terrain.present ? level_.terrain.heightAt(x, z) : -1e9f; }
    bool hasTerrain() const { return level_.terrain.present; }
    const Terrain& terrain() const { return level_.terrain; }
    const std::vector<LevelWeapon>& groundWeapons() const { return level_.weapons; }
    const std::string& currentMap() const { return mapName_; }
    bool loaded() const { return !mapName_.empty(); }
    // Drop everything the loaded map owns: geometry, terrain, props, physics statics and
    // dynamic bodies.  Called when leaving a map to the menu so nothing from the level stays
    // resident (and nothing keeps drawing / colliding after the map is unloaded).
    void unload();
    std::vector<std::string> availableMaps(const std::string& dataDir) const;
    Vec3 spawnPos(int index = 0) const;
    float spawnYaw(int index = 0) const;
    // Spawn sets (v7): the enemy entry points (survival: along the map edge) and the
    // multiplayer player spawns (one per corner). Empty on maps that do not declare them.
    const std::vector<SpawnPoint>& enemySpawns() const { return level_.enemySpawns; }
    const std::vector<SpawnPoint>& playerSpawns() const { return level_.playerSpawns; }
    // Cached cast-shadow silhouettes for the scenery (trees, bushes, lamps, towers): built
    // once per map from the model's opaque triangles, drawn every frame in the shadow batch.
    // `entry[i]` belongs to level_.decos[i]; `sunKey` is the quantised key-light direction.
    struct DecoShadow {
        Renderer::ShadowMesh mesh;
        Vec3 center{0};
        float radius = 0.0f;
        bool valid = false;
    };
    mutable std::vector<DecoShadow> decoShadows_;
    mutable int decoShadowSunKey_ = 0;
    mutable bool decoShadowBuilt_ = false;
    void buildDecoShadows(const Renderer& r, class TextureManager& tex,
                          class ModelManager& models) const;
    void hitTarget(int idx);
    int targetsHit() const;
    int targetCount() const { return int(level_.targets.size()); }
private:
    std::string mapName_;
    Level level_;
};

} // namespace enc
