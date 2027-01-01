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

void Ballistics::launch(const Vec3& origin, const Vec3& dir, const AmmoType& ammo, int ownerId,
                        ProjectileKind kind, float explodeRadius, float explodeDamage, float fuse,
                        bool flash, bool rocket, bool smokeTrail) {
    Projectile p;
    p.pos = p.prevPos = origin;
    Vec3 d = glm::length(dir) > 1e-5f ? glm::normalize(dir) : Vec3(0, 0, -1);
    p.vel = d * ammo.muzzleVelocity;
    p.ammo = ammo;
    p.ownerId = ownerId;
    p.kind = kind;
    p.fuse = fuse;
    p.explodeRadius = explodeRadius;
    p.explodeDamage = explodeDamage;
    p.flash = flash;
    p.smokeTrail = smokeTrail || rocket;
    p.maxAge = 12.0f;
    p.armTime = 0.0f;
    if (rocket) {
        // Rocket motor: accelerates along the launch direction for a short burn, then coasts.
        p.thrustDir = d;
        p.thrustTime = 0.55f;
        p.thrustAccel = 110.0f;
    }
    projectiles_.push_back(p);
}

void Ballistics::detonate(const Projectile& p) {
    if (onExplode_) onExplode_(p.pos, p.explodeRadius, p.explodeDamage, p.flash, p.ownerId);
}

void Ballistics::update(float dt) {
    extern ParticleSystem* g_particles;
    const int steps = std::max(1, int(std::ceil(dt / 0.004f)));
    float h = dt / steps;
    for (auto it = projectiles_.begin(); it != projectiles_.end(); ) {
        Projectile& p = *it;
        bool remove = false;
        const bool ordnance = p.kind != ProjectileKind::Bullet;
        for (int s = 0; s < steps && !remove; ++s) {
            p.prevPos = p.pos;
            if (ordnance) {
                // Grenades/rockets: gravity + drag + rocket thrust. No wind drift for heavy rounds.
                Vec3 accel(0, -9.81f, 0);
                if (p.thrustTime > 0.0f) {
                    accel += p.thrustDir * p.thrustAccel;
                    p.thrustTime -= h;
                }
                float sp = glm::length(p.vel);
                if (sp > 1e-4f) accel -= p.vel * (sp * p.ammo.dragCoeff);
                p.vel += accel * h;
            } else {
                p.vel = stepVelocity(p.vel, wind_, p.ammo, h);
            }
            Vec3 next = p.pos + p.vel * h;
            p.age += h;
            if (p.fuse > 0.0f) {
                p.fuse -= h;
                if (p.fuse <= 0.0f) {
                    p.pos = next;
                    detonate(p);
                    remove = true;
                    break;
                }
            }
            Vec3 hitPos, hitNormal;
            int material = 0;
            RigidBody* body = nullptr;
            if (query_ && query_(p.pos, next, hitPos, hitNormal, material, &body)) {
                if (!ordnance) {
                    // Bind the bullet hole to the body it hit so it rides a barrel that rolls
                    // away instead of staying behind in mid-air.
                    if (g_particles) {
                        if (body && body->dynamic) {
                            Mat4 xf = body->transform();
                            g_particles->spawnImpact(hitPos, hitNormal, material,
                                                     body->ownerKind, body->ownerId, &xf);
                        } else {
                            g_particles->spawnImpact(hitPos, hitNormal, material);
                        }
                    }
                    if (onImpact_) onImpact_(hitPos, hitNormal, material, p.ownerId, p.ammo.caliberMM >= 12.0f || p.ammo.damage >= 70.0f);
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
                    } else {
                        // If a bullet hits a human-sized hit volume (material 4), remember the hit.
                        remove = true;
                    }
                } else {
                    // Ordnance: an impact-fused rocket (fuse < 0) detonates on contact, a
                    // timed grenade bounces and keeps rolling until its fuse burns out.
                    if (p.fuse < 0.0f) {
                        p.pos = hitPos + hitNormal * 0.05f;
                        detonate(p);
                        remove = true;
                        break;
                    }
                    float speed = glm::length(p.vel);
                    if (g_particles && speed > 1.5f)
                        g_particles->spawnImpact(hitPos, hitNormal, material == 4 ? 1 : material);
                    if (onBounce_ && speed > 1.2f) onBounce_(hitPos);
                    // Restitution per ordnance class: 40 mm grenades bounce and roll, heavy
                    // rockets barely glance off.
                    float rest = p.kind == ProjectileKind::Grenade ? 0.36f : 0.16f;
                    p.vel = glm::reflect(p.vel, hitNormal) * rest;
                    // Roll friction: damp the tangential component on contact.
                    p.vel *= 0.86f;
                    p.pos = hitPos + hitNormal * 0.05f;
                    p.bounces++;
                    if (p.kind == ProjectileKind::Rocket) { detonate(p); remove = true; break; }
                }
            } else {
                p.pos = next;
            }
            if (p.smokeTrail && g_particles) {
                // Emit an exhaust puff every few centimetres of flight.
                static float acc = 0.0f;
                acc += glm::length(p.vel) * h;
                if (acc > 0.55f) { acc = 0.0f; g_particles->spawnTrail(p.pos, p.vel, 0.5f); }
            }
            if (p.age > p.maxAge || p.pos.y < -100.0f) {
                if (ordnance && p.explodeRadius > 0.0f && p.pos.y > -100.0f && p.fuse < 0.0f) detonate(p);
                remove = true;
            }
            if (p.fuse > 0.0f && p.age > p.maxAge) { detonate(p); remove = true; }
        }
        if (remove) it = projectiles_.erase(it); else ++it;
    }
}

} // namespace enc
