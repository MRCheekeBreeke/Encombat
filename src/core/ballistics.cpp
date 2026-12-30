#include "ballistics.hpp"
#include "particles.hpp"

namespace enc {

Vec3 Ballistics::stepVelocity(const Vec3& vel, const Vec3& wind, const AmmoType& ammo, float dt) {
    Vec3 rel = vel - wind;
    float speed = glm::length(rel);
    if (speed < 1e-5f) return Vec3(0, -9.81f * dt, 0) + vel;
    // F_drag = -0.5 * rho * Cd * A * v^2 / m ; simplified into ammo.dragCoeff
    Vec3 drag = -rel * (speed * ammo.dragCoeff);
    return vel + (Vec3(0, -9.81f, 0) + drag + wind * ammo.dragCoeff * speed * 0.1f) * dt;
}

void Ballistics::fire(const Vec3& origin, const Vec3& dir, const AmmoType& ammo, int ownerId) {
    Projectile p;
    p.pos = p.prevPos = origin;
    p.vel = glm::normalize(dir) * ammo.muzzleVelocity;
    p.ammo = ammo;
    p.ownerId = ownerId;
    p.maxAge = std::min(4.0f, ammo.muzzleVelocity / 120.0f + 1.5f);
    projectiles_.push_back(p);
}

void Ballistics::update(float dt) {
    extern ParticleSystem* g_particles;
    const int steps = std::max(1, int(std::ceil(dt / 0.004f)));
    float h = dt / steps;
    for (auto it = projectiles_.begin(); it != projectiles_.end(); ) {
        Projectile& p = *it;
        bool remove = false;
        for (int s = 0; s < steps && !remove; ++s) {
            p.prevPos = p.pos;
            p.vel = stepVelocity(p.vel, wind_, p.ammo, h);
            Vec3 next = p.pos + p.vel * h;
            p.age += h;
            Vec3 hitPos, hitNormal;
            int material = 0;
            RigidBody* body = nullptr;
            if (query_ && query_(p.pos, next, hitPos, hitNormal, material, &body)) {
                if (g_particles) g_particles->spawnImpact(hitPos, hitNormal, material);
                if (body && body->dynamic) {
                    extern class PhysicsWorld* g_physics;
                    if (g_physics) g_physics->applyImpulseAt(*body,
                        glm::normalize(p.vel) * (p.ammo.massGrams * 0.001f * glm::length(p.vel)), hitPos);
                }
                // ricochet for small calibre on hard surfaces
                if (p.bounces < 1 && p.ammo.caliberMM < 9.0f && material == 0 && randf() < 0.35f) {
                    p.vel = glm::reflect(p.vel, hitNormal) * 0.5f;
                    p.pos = hitPos + hitNormal * 0.02f;
                    p.bounces++;
                } else remove = true;
            } else {
                p.pos = next;
            }
            if (p.age > p.maxAge || p.pos.y < -100.0f) remove = true;
        }
        if (remove) it = projectiles_.erase(it); else ++it;
    }
}

} // namespace enc
