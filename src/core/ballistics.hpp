#pragma once
#include "common.hpp"
#include "physics.hpp"

namespace enc {

struct AmmoType {
    std::string name;
    float caliberMM = 5.56f;
    float muzzleVelocity = 900.0f;   // m/s
    float massGrams = 4.0f;
    float dragCoeff = 0.0012f;       // quadratic drag factor
    float penetration = 1.0f;        // 0..10
    float damage = 35.0f;
    bool supersonic = true;
};

enum class ProjectileKind { Bullet, Grenade, Rocket };

struct Projectile {
    Vec3 pos, prevPos, vel;
    float age = 0, maxAge = 4.0f;
    AmmoType ammo;
    int ownerId = 0;
    bool alive = true;
    int bounces = 0;
    // Ballistic ordnance (grenade launchers, underbarrel 40 mm, rockets):
    ProjectileKind kind = ProjectileKind::Bullet;
    float fuse = -1.0f;          // seconds to detonation; < 0 = impact fused (maxAge as fallback)
    float armTime = 0.0f;        // minimum flight time before the impact fuse is live
    float explodeRadius = 0.0f;
    float explodeDamage = 0.0f;
    bool flash = false;          // flashbang instead of fragmentation
    bool smokeTrail = false;
    int audioVoice = 0;          // live rocket-loop voice id (managed by Game)
    float thrustTime = 0.0f;     // rocket motor burn time
    float thrustAccel = 0.0f;    // m/s^2 added along the flight direction while burning
    Vec3 thrustDir{0};
};

using SegmentHit = std::function<bool(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body)>;
// Called when a projectile detonates (a grenade/rocket warhead goes off).
using ExplosionFn = std::function<void(const Vec3& pos, float radius, float damage, bool flash, int ownerId)>;
// Called for bullet/ordnance impacts (material is the surface material id).
using ImpactFn = std::function<void(const Vec3& pos, const Vec3& normal, int material, int ownerId, bool heavy)>;
// Called when a grenade bounces off geometry (noise for the player).
using BounceFn = std::function<void(const Vec3& pos)>;

class Ballistics {
public:
    void setQuery(SegmentHit q) { query_ = q; }
    void setWind(const Vec3& w) { wind_ = w; }
    const Vec3& wind() const { return wind_; }
    void setExplosionCallback(ExplosionFn fn) { onExplode_ = std::move(fn); }
    void setImpactCallback(ImpactFn fn) { onImpact_ = std::move(fn); }
    void setBounceCallback(BounceFn fn) { onBounce_ = std::move(fn); }
    void fire(const Vec3& origin, const Vec3& dir, const AmmoType& ammo, int ownerId = 0);
    // Launches ballistic ordnance (a grenade or a rocket) instead of a hitscan-like bullet.
    void launch(const Vec3& origin, const Vec3& dir, const AmmoType& ammo, int ownerId,
                ProjectileKind kind, float explodeRadius, float explodeDamage, float fuse,
                bool flash = false, bool rocket = false, bool smokeTrail = false);
    void update(float dt);
    void clear() { projectiles_.clear(); }
    size_t count() const { return projectiles_.size(); }
    const std::vector<Projectile>& projectiles() const { return projectiles_; }
    std::vector<Projectile>& projectilesMut() { return projectiles_; }
    // pure ballistic integration helper (also used by tests)
    static Vec3 stepVelocity(const Vec3& vel, const Vec3& wind, const AmmoType& ammo, float dt);
private:
    void detonate(const Projectile& p);
    std::vector<Projectile> projectiles_;
    SegmentHit query_;
    ExplosionFn onExplode_;
    ImpactFn onImpact_;
    BounceFn onBounce_;
    Vec3 wind_{0};
};

} // namespace enc
