#pragma once
#include "common.hpp"
#include "camera.hpp"
#include <functional>

namespace enc {

enum class ParticleKind { Smoke, Fire, Spark, Debris, Dust, Blood, Explosion, Flash, SmokeTrail };

struct Particle {
    ParticleKind kind = ParticleKind::Smoke;
    Vec3 pos, vel;
    float life = 0, maxLife = 1;
    float size = 0.5f, grow = 0.5f;
    Color color{1,1,1,1};
    float gravity = 0, drag = 0.5f;
    // Per-particle animation state: billboards are rolled and pick one cell of a 2x2
    // variant atlas, so a cloud of smoke never looks like the same sprite stamped twice.
    float roll = 0, rollVel = 0;
    int atlas = -1;              // 0..3 variant cell, -1 = plain (non-atlas) sprite
    float spin = 0;              // extra billboard spin driven by the velocity
    float fadeIn = 0.12f;        // fraction of life spent fading in (no popping sprites)
    float alphaPeak = 1.0f;      // peak opacity multiplier
    bool hot = false;            // additive blend (fire / sparks / flash)
    float streak = 0.0f;         // sparks: stretch the billboard along its velocity
};

struct ScreenEffect {
    float x = 0.5f, y = 0.5f;  // normalized
    float scale = 0.2f;
    float life = 0, maxLife = 1;
    std::string texture;
    Color color{1,1,1,1};
};

// A persistent bullet hole / surface mark. Drawn as a small PATCH that follows the surface
// it is on: each grid vertex is snapped back onto the geometry along the hit normal, so a
// mark on a barrel, a car door or a box edge wraps around the shape instead of hovering as
// a flat quad in front of it.  Decals on dynamic bodies ride the body's transform.
struct Decal {
    Vec3 pos;
    Vec3 normal;
    Vec3 right, up;       // in-surface basis
    float size = 0.15f;
    float rot = 0.0f;
    float alpha = 1.0f;
    float life = 0.0f;    // 0 = permanent
    float age = 0.0f;
    int material = 0;
    // Dynamic-body binding (0 = world-static decal).  The body's ownerKind/ownerId pair is
    // recorded at impact and the transform delta since then is applied on every draw, so a
    // hole in a barrel rolls with the barrel instead of staying behind in mid-air.
    int bodyKind = -1;
    uint32_t bodyId = 0;
    Mat4 bodyInv{1.0f};   // inverse of the body transform at impact time
};

class ParticleSystem {
public:
    void spawn(ParticleKind kind, const Vec3& pos, const Vec3& vel = Vec3(0), float scale = 1.0f);
    // `bodyKind`/`bodyId`/`bodyXform` bind the impact decal to a dynamic body so it rides
    // the body (default: a world-static mark).
    void spawnImpact(const Vec3& pos, const Vec3& normal, int material,
                     int bodyKind = -1, uint32_t bodyId = 0, const Mat4* bodyXform = nullptr);
    // Adds a bullet hole and returns it; the game decides the texture from the material.
    void addDecal(const Vec3& pos, const Vec3& normal, float size = 0.16f, int material = 0,
                  int bodyKind = -1, uint32_t bodyId = 0, const Mat4* bodyXform = nullptr);
    // A scorch mark on the surface under an explosion (own soot sprite, radial alpha).
    void addScorch(const Vec3& pos, float size, const Vec3& normal = Vec3(0, 1, 0));
    void renderDecals(class Renderer& r, const struct Camera& cam, class TextureManager& tex);
    // Surface probe used to conform each decal grid vertex to the geometry it sits on:
    // trace from `p` along `-n` by `reach` and return the hit point/normal.  Set by the game
    // to World::traceSegment; without it decals fall back to a flat quad.
    void setSurfaceQuery(std::function<bool(const Vec3&, const Vec3&, float, Vec3&, Vec3&)> fn) {
        surfaceQuery_ = std::move(fn);
    }
    // Resolves a body by its (kind, id) pair to the current 4x4 transform.  Set by the game
    // so decals bound to dynamic bodies follow them.
    void setBodyTransformQuery(std::function<bool(int, uint32_t, Mat4&)> fn) {
        bodyQuery_ = std::move(fn);
    }
    const Decal& decalAt(size_t i) const { return decals_[i]; }
    void clearDecals() { decals_.clear(); }
    size_t decalCount() const { return decals_.size(); }
    // fx_maxparticles / fx_decal_life: runtime budgets read by Game::applyCvars().
    void setMaxParticles(int n) { maxParticles_ = size_t(std::max(16, std::min(50000, n))); }
    void setDecalLife(float s) { decalLife_ = s; }
    int maxParticles() const { return int(maxParticles_); }
    float decalLife() const { return decalLife_; }
    void spawnExplosion(const Vec3& pos, float radius);
    void spawnMuzzleFlash(const Vec3& pos, const Vec3& dir);
    // Muzzle smoke that actually drifts out of the barrel after a shot.
    void spawnMuzzleSmoke(const Vec3& pos, const Vec3& dir, float scale = 1.0f);
    // Cheap per-frame emitters used by flying grenades/rockets.
    void spawnTrail(const Vec3& pos, const Vec3& vel, float scale = 0.4f);
    void spawnDust(const Vec3& pos, const Vec3& vel, float scale = 0.6f);
    void spawnFlash(const Vec3& pos, const Vec3& vel, float scale = 1.0f);
    void spawnSpray(const Vec3& pos, const Vec3& normal, const Vec3& dir, int count, float spread, float speed, float damage);
    void screenEffect(const std::string& tex, float x, float y, float scale, float life, const Color& col = Color(1,1,1,1));
    void update(float dt);
    void render3D(class Renderer& r, const Camera& cam, class TextureManager& tex);
    void render2D(class Renderer& r, class TextureManager& tex);
    void clear() { particles_.clear(); screen_.clear(); decals_.clear(); }
    void clearEffects() { particles_.clear(); screen_.clear(); }
    size_t count() const { return particles_.size(); }
    size_t liveCount() const { return particles_.size(); }
private:
    std::vector<Particle> particles_;
    std::vector<ScreenEffect> screen_;
    std::vector<Decal> decals_;
    std::function<bool(const Vec3&, const Vec3&, float, Vec3&, Vec3&)> surfaceQuery_;
    std::function<bool(int, uint32_t, Mat4&)> bodyQuery_;
    static constexpr size_t kMaxDecals = 96;
    size_t maxParticles_ = 4000;
    float decalLife_ = 12.0f;
};

} // namespace enc
