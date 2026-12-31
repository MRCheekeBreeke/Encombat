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

struct Projectile {
    Vec3 pos, prevPos, vel;
    float age = 0, maxAge = 4.0f;
    AmmoType ammo;
    int ownerId = 0;
    bool alive = true;
    int bounces = 0;
};

using SegmentHit = std::function<bool(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body)>;

class Ballistics {
public:
    void setQuery(SegmentHit q) { query_ = q; }
    void setWind(const Vec3& w) { wind_ = w; }
    const Vec3& wind() const { return wind_; }
    void fire(const Vec3& origin, const Vec3& dir, const AmmoType& ammo, int ownerId = 0);
    void update(float dt);
    void clear() { projectiles_.clear(); }
    size_t count() const { return projectiles_.size(); }
    // pure ballistic integration helper (also used by tests)
    static Vec3 stepVelocity(const Vec3& vel, const Vec3& wind, const AmmoType& ammo, float dt);
private:
    std::vector<Projectile> projectiles_;
    SegmentHit query_;
    Vec3 wind_{0};
};

} // namespace enc
