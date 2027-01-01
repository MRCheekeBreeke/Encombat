#include "particles.hpp"
#include "renderer.hpp"
#include "texture.hpp"
#include <algorithm>
#include <cmath>

namespace enc {

namespace {
// Every effect sprite is a 2x2 variant atlas: the particle picks a cell once at spawn so a
// cloud of smoke is built from four different fractal puffs instead of one stamped sprite.
inline void atlasCell(int cell, float& u0, float& v0, float& u1, float& v1) {
    int c = cell & 3;
    u0 = (c & 1) ? 0.5f : 0.0f;
    v0 = (c & 2) ? 0.5f : 0.0f;
    u1 = u0 + 0.5f;
    v1 = v0 + 0.5f;
}
inline float randSign() { return (randf() < 0.5f) ? -1.0f : 1.0f; }
} // namespace

void ParticleSystem::spawn(ParticleKind kind, const Vec3& pos, const Vec3& vel, float scale) {
    Particle p;
    p.kind = kind; p.pos = pos; p.vel = vel;
    // Randomized roll + roll speed: billboards tumble slowly instead of standing upright,
    // which is what made the old sprites read as flat decals / circles.
    p.roll = randf(0.0f, 6.28318f);
    p.rollVel = randf(-0.9f, 0.9f);
    p.atlas = int(randf() * 4.0f) & 3;
    switch (kind) {
        case ParticleKind::Smoke:
            p.maxLife = randf(1.6f, 3.4f);
            p.size = randf(0.42f, 0.70f) * scale;
            p.grow = randf(0.55f, 0.95f) * scale;
            p.color = Color(0.62f, 0.62f, 0.64f, 0.55f);
            p.gravity = -0.30f;          // negative = rises (warm smoke lifts off the muzzle)
            p.drag = 1.4f;
            p.fadeIn = 0.08f;
            p.alphaPeak = 0.62f;
            break;
        case ParticleKind::Fire:
            p.maxLife = randf(0.28f, 0.55f);
            p.size = randf(0.30f, 0.52f) * scale;
            p.grow = randf(0.5f, 0.9f) * scale;
            p.color = Color(1.0f, 1.0f, 1.0f, 0.9f);
            p.gravity = -0.9f;
            p.drag = 1.8f;
            p.fadeIn = 0.06f;
            p.alphaPeak = 0.95f;
            p.hot = true;
            break;
        case ParticleKind::Spark:
            p.maxLife = randf(0.22f, 0.65f);
            p.size = randf(0.10f, 0.19f) * scale;
            p.grow = -0.06f;
            p.color = Color(1.0f, 0.92f, 0.60f, 1.0f);
            p.gravity = 9.8f;            // gravity is stored as +down (applied as -= in update)
            p.drag = 0.8f;
            p.fadeIn = 0.0f;
            p.alphaPeak = 1.0f;
            p.hot = true;
            p.streak = 1.0f;
            p.rollVel = 0.0f;
            break;
        case ParticleKind::Debris:
            p.maxLife = randf(0.7f, 1.5f);
            p.size = randf(0.06f, 0.12f) * scale;
            p.grow = 0.0f;
            p.color = Color(0.9f, 0.88f, 0.84f, 1.0f);
            p.gravity = 9.8f;
            p.drag = 0.15f;
            p.fadeIn = 0.0f;
            p.alphaPeak = 1.0f;
            p.rollVel = randf(-7.0f, 7.0f);
            p.atlas = -1;
            break;
        case ParticleKind::Dust:
            p.maxLife = randf(0.9f, 1.9f);
            p.size = randf(0.36f, 0.62f) * scale;
            p.grow = randf(0.7f, 1.1f) * scale;
            p.color = Color(0.80f, 0.74f, 0.62f, 0.50f);
            p.gravity = -0.06f;
            p.drag = 1.8f;
            p.fadeIn = 0.10f;
            p.alphaPeak = 0.55f;
            break;
        case ParticleKind::Blood:
            p.maxLife = randf(0.32f, 0.62f);
            p.size = randf(0.10f, 0.18f) * scale;
            p.grow = 0.25f * scale;
            p.color = Color(1.0f, 1.0f, 1.0f, 0.95f);
            p.gravity = 6.0f;
            p.drag = 1.1f;
            p.fadeIn = 0.0f;
            p.alphaPeak = 0.95f;
            p.streak = 0.6f;
            break;
        case ParticleKind::Explosion:
            p.maxLife = randf(0.30f, 0.65f);
            p.size = randf(0.75f, 1.20f) * scale;
            p.grow = randf(1.6f, 2.4f) * scale;
            p.color = Color(1.0f, 1.0f, 1.0f, 1.0f);
            p.gravity = -1.4f;
            p.drag = 2.2f;
            p.fadeIn = 0.04f;
            p.alphaPeak = 0.95f;
            p.hot = true;
            break;
        case ParticleKind::Flash:
            p.maxLife = randf(0.055f, 0.085f);
            p.size = randf(0.50f, 0.78f) * scale;
            p.grow = 0.9f * scale;
            p.color = Color(1.0f, 0.96f, 0.82f, 1.0f);
            p.gravity = 0.0f;
            p.drag = 0.0f;
            p.fadeIn = 0.0f;
            p.alphaPeak = 1.0f;
            p.hot = true;
            p.rollVel = 0.0f;
            p.atlas = -1;
            break;
        case ParticleKind::SmokeTrail:
            p.maxLife = randf(0.55f, 1.30f);
            p.size = randf(0.12f, 0.22f) * scale;
            p.grow = randf(0.45f, 0.75f) * scale;
            p.color = Color(0.74f, 0.74f, 0.76f, 0.40f);
            p.gravity = -0.25f;
            p.drag = 1.6f;
            p.fadeIn = 0.05f;
            p.alphaPeak = 0.45f;
            break;
    }
    p.life = p.maxLife;
    particles_.push_back(p);
    // fx_maxparticles: the budget is a cvar (default 4000); when exceeded the oldest
    // quarter is dropped in one erase (not a full re-scan per spawn).
    if (particles_.size() > maxParticles_) {
        size_t drop = particles_.size() - maxParticles_ + maxParticles_ / 4;
        particles_.erase(particles_.begin(), particles_.begin() + std::min(drop, particles_.size()));
    }
}

void ParticleSystem::spawnImpact(const Vec3& pos, const Vec3& normal, int material,
                               int bodyKind, uint32_t bodyId, const Mat4* bodyXform) {
    // Bullet hole (smaller and bloodless on the target boards) plus a material-specific
    // burst: sparks + a puff of smoke on metal/stone/wood, dust on concrete, blood spray.
    addDecal(pos, normal, material == 4 ? 0.11f : 0.18f, material, bodyKind, bodyId, bodyXform);
    int nSpark = (material == 4) ? 0 : (material == 2 ? 12 : 6);
    for (int i = 0; i < nSpark; ++i) {
        Vec3 v = normal * randf(2.0f, 5.5f) + Vec3(randf(-2.6f, 2.6f), randf(-1.0f, 2.8f), randf(-2.6f, 2.6f));
        spawn(ParticleKind::Spark, pos + normal * 0.02f, v, 0.8f + (material == 2 ? 0.35f : 0.0f));
    }
    int nSmoke = (material == 1 || material == 5) ? 0 : (material == 4 ? 2 : 3);
    for (int i = 0; i < nSmoke; ++i) {
        Vec3 v = normal * randf(0.25f, 1.1f) + Vec3(randf(-0.35f, 0.35f), randf(0.1f, 0.6f), randf(-0.35f, 0.35f));
        spawn(ParticleKind::Smoke, pos + normal * 0.04f, v, 0.42f);
    }
    int nDust = (material == 1 || material == 5) ? 4 : 1;
    for (int i = 0; i < nDust; ++i) {
        Vec3 v = normal * randf(0.3f, 1.2f) + Vec3(randf(-0.4f, 0.4f), randf(0.0f, 0.5f), randf(-0.4f, 0.4f));
        spawn(ParticleKind::Dust, pos + normal * 0.05f, v, 0.45f);
    }
    if (material == 4) {
        Vec3 side = glm::cross(normal, Vec3(0, 1, 0));
        if (glm::length(side) < 0.1f) side = Vec3(1, 0, 0);
        side = glm::normalize(side);
        for (int i = 0; i < 2; ++i)
            spawn(ParticleKind::Blood, pos + normal * 0.05f,
                  normal * randf(0.4f, 1.2f) + side * randf(-0.8f, 0.8f) + Vec3(0, randf(-0.3f, 0.5f), 0), 0.55f);
        // a small burst of chips from the board
        for (int i = 0; i < 3; ++i)
            spawn(ParticleKind::Debris, pos + normal * 0.03f,
                  normal * randf(1.0f, 2.6f) + Vec3(randf(-1.0f, 1.0f), randf(0.2f, 1.4f), randf(-1.0f, 1.0f)), 0.55f);
    }
}

void ParticleSystem::addDecal(const Vec3& pos, const Vec3& normal, float size, int material,
                              int bodyKind, uint32_t bodyId, const Mat4* bodyXform) {
    if (material < 0) return;            // invisible boundary walls leave no marks
    Vec3 n = glm::length(normal) > 1e-5f ? glm::normalize(normal) : Vec3(0, 1, 0);
    Decal d;
    // Sit just proud of the surface.  The conform pass below pulls each grid vertex back to
    // the real geometry, so this offset only has to beat the depth buffer's resolution.
    d.pos = pos + n * 0.006f;
    d.normal = n;
    // Stable tangent frame for the patch.
    Vec3 tangent = std::abs(n.y) > 0.9f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
    d.right = glm::normalize(glm::cross(tangent, n));
    d.up = glm::normalize(glm::cross(n, d.right));
    d.size = size;
    d.rot = randf(0.0f, 6.28318f);
    d.life = 0.0f;
    d.material = material;
    if (bodyXform) {
        d.bodyKind = bodyKind;
        d.bodyId = bodyId;
        d.bodyInv = glm::inverse(*bodyXform);
        // Carry the anchor into the body's local frame: when the body moves, the decal's
        // world position is recomputed as bodyXform * bodyInv * pos.
    }
    decals_.push_back(d);
    if (decals_.size() > kMaxDecals) decals_.erase(decals_.begin(), decals_.begin() + (decals_.size() - kMaxDecals));
}

void ParticleSystem::addScorch(const Vec3& pos, float size, const Vec3& normal) {
    // Scorch is a decal like any other, but with its own soot sprite.  Material 6 is the
    // scorch slot in the decal texture table (see renderDecals).
    addDecal(pos, normal, size, 6);
}

void ParticleSystem::renderDecals(Renderer& r, const Camera& cam, TextureManager& tex) {
    if (decals_.empty()) return;
    auto decalTex = [&](int material) -> unsigned {
        switch (material) {
            case 1: return tex.get("tex/decal_concrete.etx");
            case 2: return tex.get("tex/decal_metal.etx");
            case 3: return tex.get("tex/decal_wood.etx");
            case 5: return tex.get("tex/decal_concrete.etx");   // dirt/ground hit: dust ring
            case 6: return tex.get("tex/decal_scorch.etx");
            default: return tex.get("tex/decal_hole.etx");
        }
    };
    // Grid patch: 3x3 cells so a decal on a barrel or a car door bends around the shape
    // instead of floating in front of it as one flat quad.  Each inner vertex is snapped
    // back onto the geometry by the surface probe; a vertex that misses keeps its planar
    // position (so the patch never folds through a hole in the surface).
    const int N = 3;
    for (size_t di = 0; di < decals_.size(); ) {
        Decal& d = decals_[di];
        Vec3 anchor = d.pos;
        Vec3 nrm = d.normal;
        if (d.bodyKind >= 0 && bodyQuery_) {
            Mat4 m;
            if (!bodyQuery_(d.bodyKind, d.bodyId, m)) {
                // The body this mark was stuck to is gone (picked up, removed, respawned):
                // drop the decal instead of leaving it hovering where the object used to be.
                decals_.erase(decals_.begin() + long(di));
                continue;
            }
            Vec4 loc = d.bodyInv * Vec4(anchor, 1.0f);
            anchor = Vec3(m * Vec4(loc.x, loc.y, loc.z, 1.0f));
            Vec4 ln = d.bodyInv * Vec4(d.normal, 0.0f);
            nrm = glm::normalize(Mat3(m) * Vec3(ln.x, ln.y, ln.z));
        }
        ++di;
        float cr = std::cos(d.rot), sr = std::sin(d.rot);
        Vec3 rx = d.right * cr + d.up * sr;
        Vec3 uy = d.up * cr - d.right * sr;
        unsigned tid = decalTex(d.material);
        const float half = d.size * 0.5f;

        // Corner-first fast path: no probe -> plain quad, exactly as before.
        if (!surfaceQuery_) {
            r.drawQuad3D(anchor, rx, uy, d.size, d.size, Color(1, 1, 1, d.alpha), tid);
            continue;
        }
        struct GV { Vec3 p; Vec2 uv; bool ok; };
        GV grid[(N + 1) * (N + 1)];
        for (int gy = 0; gy <= N; ++gy) {
            for (int gx = 0; gx <= N; ++gx) {
                const float u = -1.0f + 2.0f * float(gx) / float(N);
                const float v = -1.0f + 2.0f * float(gy) / float(N);
                GV& g = grid[gy * (N + 1) + gx];
                g.uv = Vec2(float(gx) / float(N), float(gy) / float(N));
                Vec3 planar = anchor + rx * (u * half) + uy * (v * half);
                Vec3 hit, hn;
                // Probe a little further than the offset so an edge vertex still lands.
                if (surfaceQuery_(planar + nrm * 0.06f, -nrm, 0.20f, hit, hn)) {
                    g.p = hit + hn * 0.006f;
                    g.ok = true;
                } else {
                    g.p = planar;
                    g.ok = false;
                }
            }
        }
        // Draw as a triangle list through the mesh path (one call for the whole patch).
        std::vector<float> verts, uvs, norms;
        verts.reserve(size_t(N * N * 6 * 3));
        uvs.reserve(size_t(N * N * 6 * 2));
        norms.reserve(size_t(N * N * 6 * 3));
        auto emit = [&](const GV& a, const GV& b, const GV& c) {
            for (const GV* g : {&a, &b, &c}) {
                verts.push_back(g->p.x); verts.push_back(g->p.y); verts.push_back(g->p.z);
                uvs.push_back(g->uv.x); uvs.push_back(g->uv.y);
                norms.push_back(nrm.x); norms.push_back(nrm.y); norms.push_back(nrm.z);
            }
        };
        for (int gy = 0; gy < N; ++gy) {
            for (int gx = 0; gx < N; ++gx) {
                const GV& a = grid[gy * (N + 1) + gx];
                const GV& b = grid[gy * (N + 1) + gx + 1];
                const GV& c = grid[(gy + 1) * (N + 1) + gx + 1];
                const GV& e = grid[(gy + 1) * (N + 1) + gx];
                emit(a, b, c);
                emit(a, c, e);
            }
        }
        Mat4 model = glm::identity<Mat4>();
        r.drawMesh(verts.data(), int(verts.size() / 3), uvs.data(), norms.data(), model,
                   Color(1, 1, 1, d.alpha), tid, tid != 0);
    }
    (void)cam;
}

void ParticleSystem::spawnExplosion(const Vec3& pos, float radius) {
    float k = radius / 3.0f;
    // 1) Expanding fireball: big additive fire tongues from the blast core.
    for (int i = 0; i < 22; ++i) {
        Vec3 v(randf(-1, 1), randf(-0.15f, 1.0f), randf(-1, 1));
        if (glm::length(v) < 0.05f) v = Vec3(0, 1, 0);
        v = glm::normalize(v) * randf(2.5f, 9.5f) * k;
        spawn(ParticleKind::Explosion, pos + v * 0.04f, v, k * randf(0.75f, 1.15f));
    }
    // 2) Rolling smoke: slower, rising, four different puffs.
    for (int i = 0; i < 30; ++i) {
        Vec3 v(randf(-1, 1), randf(0.0f, 1.1f), randf(-1, 1));
        if (glm::length(v) < 0.05f) v = Vec3(0, 1, 0);
        v = glm::normalize(v) * randf(0.8f, 4.4f) * k;
        spawn(ParticleKind::Smoke, pos + v * 0.06f, v, k * randf(0.85f, 1.4f));
    }
    // 3) Sparks and burning fragments: fast, flat trajectories, stretched streaks.
    for (int i = 0; i < 30; ++i) {
        Vec3 v(randf(-1, 1), randf(-0.1f, 1.0f), randf(-1, 1));
        if (glm::length(v) < 0.05f) v = Vec3(0, 1, 0);
        v = glm::normalize(v) * randf(7.0f, 20.0f) * (0.5f + 0.5f * k);
        spawn(ParticleKind::Spark, pos, v, 1.0f + k * 0.25f);
    }
    for (int i = 0; i < 10; ++i) {
        Vec3 v(randf(-1, 1), randf(0.2f, 1.0f), randf(-1, 1));
        if (glm::length(v) < 0.05f) v = Vec3(0, 1, 0);
        v = glm::normalize(v) * randf(3.0f, 8.0f) * k;
        spawn(ParticleKind::Debris, pos, v, 1.0f * k);
    }
    // 4) Ground dust ring: low, wide, slow — sells the radial blast on the floor.
    for (int i = 0; i < 12; ++i) {
        float a = float(i) / 12.0f * 6.28318f + randf(-0.2f, 0.2f);
        Vec3 dir(std::cos(a), 0.0f, std::sin(a));
        Vec3 v = dir * randf(1.5f, 3.6f) * k + Vec3(0, randf(0.1f, 0.6f), 0);
        spawn(ParticleKind::Dust, pos + Vec3(0, 0.05f, 0) + dir * 0.25f * k, v, k * randf(0.9f, 1.3f));
    }
    // NOTE: no scorch here.  spawnExplosion() is called with the BLAST CENTRE, which is
    // often in mid-air (a rocket that detonated on a wall, a grenade that went off at head
    // height): the scorch decal then hung in the air under it.  Game::onExplosion() traces
    // down from the blast and calls addScorch() on the real surface it hits.
}

void ParticleSystem::spawnMuzzleFlash(const Vec3& pos, const Vec3& dir) {
    Vec3 d = glm::length(dir) > 1e-4f ? glm::normalize(dir) : Vec3(0, 0, -1);
    // A compact hot core plus a few sideways tongues; `Flash` sprites are star-shaped so
    // these read as a burst, not as a glowing ball.
    spawn(ParticleKind::Flash, pos + d * 0.06f, d * randf(0.2f, 0.8f), randf(0.55f, 0.78f));
    for (int i = 0; i < 2; ++i) {
        Vec3 off(randf(-0.22f, 0.22f), randf(-0.22f, 0.22f), randf(-0.22f, 0.22f));
        spawn(ParticleKind::Flash, pos + d * 0.04f + off * 0.25f, d * randf(0.4f, 1.2f), randf(0.34f, 0.50f));
    }
    // smoke pushed out of the barrel
    for (int i = 0; i < 2; ++i)
        spawn(ParticleKind::Smoke, pos + d * 0.10f,
              d * randf(0.8f, 2.2f) + Vec3(randf(-0.35f, 0.35f), randf(0.05f, 0.5f), randf(-0.35f, 0.35f)),
              randf(0.20f, 0.30f));
}

void ParticleSystem::spawnMuzzleSmoke(const Vec3& pos, const Vec3& dir, float scale) {
    Vec3 d = glm::length(dir) > 1e-4f ? glm::normalize(dir) : Vec3(0, 0, -1);
    spawn(ParticleKind::Smoke, pos + d * 0.08f,
          d * randf(0.6f, 1.8f) + Vec3(randf(-0.3f, 0.3f), randf(0.1f, 0.45f), randf(-0.3f, 0.3f)), scale);
}

void ParticleSystem::spawnTrail(const Vec3& pos, const Vec3& vel, float scale) {
    // Grey exhaust puff: the tail of a flying rocket/grenade, drifting back along -vel.
    spawn(ParticleKind::SmokeTrail, pos + Vec3(randf(-0.04f, 0.04f), randf(-0.04f, 0.04f), randf(-0.04f, 0.04f)),
          -vel * 0.12f + Vec3(randf(-0.25f, 0.25f), randf(0.0f, 0.35f), randf(-0.25f, 0.25f)), scale);
}

void ParticleSystem::spawnDust(const Vec3& pos, const Vec3& vel, float scale) {
    spawn(ParticleKind::Dust, pos, vel, scale);
}

void ParticleSystem::spawnFlash(const Vec3& pos, const Vec3& vel, float scale) {
    spawn(ParticleKind::Flash, pos, vel, scale);
}

void ParticleSystem::spawnSpray(const Vec3& pos, const Vec3& normal, const Vec3& dir, int count,
                                float spread, float speed, float damage) {
    // Shotgun / flamethrower cone: short-lived fire-sparks that inherit the blast direction.
    for (int i = 0; i < count; ++i) {
        Vec3 v = dir * speed + Vec3(randf(-spread, spread), randf(-spread, spread), randf(-spread, spread));
        spawn(ParticleKind::Fire, pos + dir * 0.05f, v, 0.5f + damage * 0.01f);
    }
    (void)normal;
}

void ParticleSystem::screenEffect(const std::string& tex, float x, float y, float scale, float life, const Color& col) {
    ScreenEffect e; e.texture = tex; e.x = x; e.y = y; e.scale = scale; e.life = life; e.maxLife = life; e.color = col;
    screen_.push_back(e);
    if (screen_.size() > 64) screen_.erase(screen_.begin());
}

void ParticleSystem::update(float dt) {
    // fx_decal_life: when set > 0, decals age out after that many seconds (0 = permanent).
    if (decalLife_ > 0.0f && !decals_.empty()) {
        for (auto it = decals_.begin(); it != decals_.end(); ) {
            it->age += dt;
            if (it->age >= decalLife_) it = decals_.erase(it);
            else { it->alpha = 1.0f - std::max(0.0f, (it->age - decalLife_ * 0.7f) / (decalLife_ * 0.3f)); ++it; }
        }
    }
    for (auto it = particles_.begin(); it != particles_.end(); ) {
        it->life -= dt;
        if (it->life <= 0) { it = particles_.erase(it); continue; }
        it->vel.y -= it->gravity * dt;
        it->vel *= std::max(0.0f, 1.0f - it->drag * dt);
        it->pos += it->vel * dt;
        it->size = std::max(0.01f, it->size + it->grow * dt);
        it->roll += it->rollVel * dt;
        ++it;
    }
    for (auto it = screen_.begin(); it != screen_.end(); ) {
        it->life -= dt;
        if (it->life <= 0) it = screen_.erase(it); else ++it;
    }
}

void ParticleSystem::render3D(Renderer& r, const Camera& cam, TextureManager& tex) {
    if (particles_.empty()) return;
    struct TexSet { unsigned smoke, smokeAtlas, fire, fireAtlas, dust, dustAtlas, flash, spark, blood, debris; };
    TexSet t0;
    t0.smoke = tex.get("tex/smoke.etx");
    t0.smokeAtlas = tex.get("tex/smoke_atlas.etx");
    t0.fire = tex.get("tex/fire.etx");
    t0.fireAtlas = tex.get("tex/fire_atlas.etx");
    t0.dust = tex.get("tex/dust.etx");
    t0.dustAtlas = tex.get("tex/dust_atlas.etx");
    t0.flash = tex.get("tex/flash.etx");
    t0.spark = tex.get("tex/spark.etx");
    t0.blood = tex.get("tex/blood.etx");
    t0.debris = tex.get("tex/debris.etx");
    Vec3 camRight = glm::normalize(cam.right());
    Vec3 camUp = glm::normalize(glm::cross(cam.forward(), cam.right()) * -1.0f);

    // Depth-sort back to front using the squared distance (cheap; the old code took a
    // sqrt per comparison inside the comparator).
    std::vector<std::pair<float, size_t>> order;
    order.reserve(particles_.size());
    for (size_t i = 0; i < particles_.size(); ++i) {
        Vec3 d = particles_[i].pos - cam.pos;
        order.emplace_back(glm::dot(d, d), i);
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

    for (const auto& ord : order) {
        const Particle& p = particles_[ord.second];
        float st = p.maxLife > 0 ? p.life / p.maxLife : 0.0f;      // 1 -> 0
        float age = 1.0f - st;
        float alpha;
        if (p.hot) {
            // Fire / flash fade out quickly and keep their colour to the end.
            alpha = st;
        } else {
            // Smoke / dust / blood: fade in briefly, then fade out with the remaining life.
            float fin = p.fadeIn > 0.0f ? std::min(1.0f, age / p.fadeIn) : 1.0f;
            alpha = fin * (st * st * 0.55f + st * 0.45f);
        }
        alpha *= p.alphaPeak;
        if (alpha <= 0.008f) continue;

        unsigned tid = 0;
        float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        Color c = p.color;
        switch (p.kind) {
            case ParticleKind::Smoke:
            case ParticleKind::SmokeTrail:
                tid = (p.atlas >= 0) ? t0.smokeAtlas : t0.smoke;
                if (p.atlas >= 0) atlasCell(p.atlas, u0, v0, u1, v1);
                break;
            case ParticleKind::Fire:
            case ParticleKind::Explosion:
                tid = (p.atlas >= 0) ? t0.fireAtlas : t0.fire;
                if (p.atlas >= 0) atlasCell(p.atlas, u0, v0, u1, v1);
                // Explosion tongues start white-hot and cool to orange-red over their life.
                if (p.kind == ParticleKind::Explosion) {
                    float heat = st * st;
                    c = Color(1.0f, 0.42f + 0.55f * heat, 0.10f + 0.42f * heat, 1.0f);
                }
                break;
            case ParticleKind::Dust:
                tid = (p.atlas >= 0) ? t0.dustAtlas : t0.dust;
                if (p.atlas >= 0) atlasCell(p.atlas, u0, v0, u1, v1);
                break;
            case ParticleKind::Flash: tid = t0.flash; break;
            case ParticleKind::Spark: tid = t0.spark; break;
            case ParticleKind::Blood: tid = t0.blood; break;
            case ParticleKind::Debris: tid = t0.debris; break;
        }
        c.a = alpha;

        Vec3 right = camRight, up = camUp;
        if (p.streak > 0.0f && glm::length(p.vel) > 0.3f) {
            // Sparks and blood drops stretch along their velocity: an axis-aligned billboard
            // rotated so its +X follows the motion (projected into the view plane).
            Vec3 v = glm::normalize(p.vel);
            Vec3 vp = v - cam.forward() * glm::dot(v, cam.forward());
            if (glm::length(vp) > 1e-3f) {
                vp = glm::normalize(vp);
                float cs = glm::dot(vp, camRight);
                float sn = glm::dot(vp, camUp);
                right = camRight * cs + camUp * sn;
                up = camUp * cs - camRight * sn;
            }
        } else if (p.roll != 0.0f) {
            Renderer::billboardAxes(p.pos, p.roll, camRight, camUp, right, up);
        }

        // Size: non-hot particles get a slight extra shrink at the very end of life so they
        // never pop out at full size.
        float size = p.size;
        if (!p.hot) size *= 0.82f + 0.18f * st;
        if (p.streak > 0.0f) {
            float stretch = 1.0f + p.streak * 2.4f * std::min(1.0f, glm::length(p.vel) / 14.0f);
            if (p.hot) r.drawQuad3DAdd(p.pos, right, up, size * stretch, size * 0.75f, u0, v0, u1, v1, c, tid);
            else       r.drawQuad3DUV(p.pos, right, up, size * stretch, size * 0.75f, u0, v0, u1, v1, c, tid);
        } else {
            if (p.hot) r.drawQuad3DAdd(p.pos, right, up, size, size, u0, v0, u1, v1, c, tid);
            else       r.drawQuad3DUV(p.pos, right, up, size, size, u0, v0, u1, v1, c, tid);
        }
    }
}

void ParticleSystem::render2D(Renderer& r, TextureManager& tex) {
    for (auto& e : screen_) {
        float t = e.life / e.maxLife;
        Color c = e.color; c.a *= t;
        float s = e.scale * r.height();
        unsigned id = tex.get(e.texture);
        r.drawImage2D(e.x * r.width() - s * 0.5f, e.y * r.height() - s * 0.5f, s, s, id, c);
    }
}

} // namespace enc
