#include "world.hpp"
#include "renderer.hpp"
#include "texture.hpp"
#include "model.hpp"
#include "log.hpp"
#include "globals.hpp"
#include <fstream>
#include <filesystem>
#include <cstring>

namespace enc {
namespace fs = std::filesystem;

static std::vector<uint8_t> readLevelFile(const std::string& dataDir, const std::string& mapName, Archive* ar) {
    std::string clean = lower(mapName);
    if (clean.find(".elvl") == std::string::npos) clean += ".elvl";
    std::string path = "maps/" + clean;
    std::vector<uint8_t> raw;
    if (ar && ar->read(path, raw)) return raw;
    std::ifstream f(dataDir + "/" + path, std::ios::binary);
    if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return raw;
}

bool World::load(const std::string& dataDir, const std::string& mapName) {
    Archive* ar = g_textureManager ? &g_textureManager->archive() : nullptr;
    std::vector<uint8_t> raw = readLevelFile(dataDir, mapName, ar);
    if (raw.size() < 32 || std::memcmp(raw.data(), "ENCELVL1", 8) != 0) {
        LOGE("level not found or bad magic: " + mapName);
        return false;
    }
    size_t p = 8;
    auto u32 = [&]() -> uint32_t { if (p + 4 > raw.size()) return 0; uint32_t v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    auto f32 = [&]() -> float { if (p + 4 > raw.size()) return 0; float v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    // NOTE: never write Vec3(f32(), f32(), f32()) — C++ argument evaluation order is
    // unspecified and GCC evaluates right-to-left, which silently scrambles the axes.
    auto vec3 = [&]() -> Vec3 { float x = f32(), y = f32(), z = f32(); return Vec3(x, y, z); };
    auto bounds = [&]() { if (p + 4 > raw.size()) { p = raw.size(); return; } };
    uint32_t version = u32();
    if (version < 1 || version > 2) { LOGE("unsupported level version " + std::to_string(version)); return false; }
    uint32_t strCount = u32();
    std::vector<std::string> strings(strCount);
    for (uint32_t i = 0; i < strCount; ++i) {
        uint32_t len = u32();
        if (p + len > raw.size()) return false;
        strings[i].assign((const char*)raw.data() + p, len); p += len;
    }
    auto str = [&]() -> std::string {
        uint32_t idx = u32();
        return idx < strings.size() ? strings[idx] : "";
    };
    level_ = Level{};
    level_.name = str(); level_.author = str(); level_.description = str();
    uint32_t sky = u32(), fog = u32(), flags = u32();
    level_.skyHex = sky; level_.fogHex = fog;
    level_.night = (flags & 1) != 0;
    level_.nvAvailable = (flags & 2) != 0;
    if (version >= 2) {
        level_.skyTex = str();
        level_.fogStart = f32();
        level_.fogEnd = f32();
        level_.boundsMin = vec3();
        level_.boundsMax = vec3();
        level_.hasBounds = level_.boundsMax.x > level_.boundsMin.x + 1.0f;
        if (level_.skyTex.empty()) level_.skyTex = level_.night ? "tex/sky_night.etx" : "tex/sky_day.etx";
        if (level_.fogEnd <= level_.fogStart) { level_.fogStart = 70.0f; level_.fogEnd = 650.0f; }
    } else {
        level_.skyTex = level_.night ? "tex/sky_night.etx" : "tex/sky_day.etx";
    }

    uint32_t boxCount = u32();
    for (uint32_t i = 0; i < boxCount; ++i) {
        LevelBox b;
        b.pos = vec3();
        b.size = vec3();
        b.color = vec3();
        b.texture = str();
        b.material = int(u32());
        uint32_t bf = u32();
        b.solid = (bf & 1) != 0;
        b.visible = (bf & 2) == 0;   // bit 1 = never rendered (invisible boundary wall)
        level_.boxes.push_back(b);
    }
    uint32_t propCount = u32();
    for (uint32_t i = 0; i < propCount; ++i) {
        LevelProp pr;
        pr.pos = vec3();
        pr.size = vec3();
        pr.model = str(); pr.texture = str();
        pr.mass = f32(); pr.material = int(u32()); pr.shape = int(u32());
        level_.props.push_back(pr);
    }
    uint32_t weaponCount = u32();
    for (uint32_t i = 0; i < weaponCount; ++i) {
        LevelWeapon w;
        w.pos = vec3();
        w.defName = str();
        std::string atts = str();
        if (!atts.empty()) w.attachments = split(atts, ',');
        level_.weapons.push_back(w);
    }
    uint32_t spawnCount = u32();
    for (uint32_t i = 0; i < spawnCount; ++i) {
        SpawnPoint s; s.pos = vec3(); s.yaw = f32();
        level_.spawns.push_back(s);
    }
    uint32_t targetCount = u32();
    for (uint32_t i = 0; i < targetCount; ++i) {
        Target t; t.pos = vec3(); t.size = vec3(); t.type = int(u32());
        level_.targets.push_back(t);
    }
    mapName_ = mapName;

    // Playable bounds come from the level file (v2). For v1 levels fall back to the footprint
    // of the visible solid geometry.
    if (!level_.hasBounds) {
        bool any = false;
        Vec3 mn(1e9f), mx(-1e9f);
        for (auto& b : level_.boxes) {
            if (!b.solid || !b.visible) continue;
            if (b.size.y > 24.0f) continue;
            Vec3 lo = b.pos - b.size * 0.5f, hi = b.pos + b.size * 0.5f;
            mn = glm::min(mn, Vec3(lo.x, lo.y, lo.z));
            mx = glm::max(mx, Vec3(hi.x, hi.y, hi.z));
            any = true;
        }
        if (any) {
            level_.boundsMin = Vec3(mn.x, -50.0f, mn.z);
            level_.boundsMax = Vec3(mx.x, std::max(400.0f, mx.y), mx.z);
            level_.hasBounds = true;
        }
    }

    if (g_physics) {
        g_physics->clear();
        for (auto& b : level_.boxes)
            if (b.solid) g_physics->addStaticBox(b.pos, b.size, b.visible ? "level" : "boundary");
        for (auto& pr : level_.props) {
            RigidBody rb;
            rb.shape = pr.shape == 1 ? BodyShape::Sphere : (pr.shape == 2 ? BodyShape::Cylinder : BodyShape::Box);
            rb.halfExtents = pr.size * 0.5f;
            rb.radius = std::max(pr.size.x, pr.size.z) * 0.5f;
            if (rb.shape == BodyShape::Sphere) rb.halfExtents = Vec3(rb.radius);
            else if (rb.shape == BodyShape::Cylinder) rb.halfExtents = Vec3(rb.radius, pr.size.y * 0.5f, rb.radius);
            rb.pos = pr.pos;
            rb.setMass(pr.mass);
            rb.restitution = 0.15f; rb.friction = 0.65f;
            rb.model = pr.model; rb.material = pr.texture;
            rb.color = Color(0.6f,0.6f,0.6f).rgb();
            rb.homePos = pr.pos;
            g_physics->addBody(rb);
        }
        if (level_.hasBounds) g_physics->setBounds(level_.boundsMin, level_.boundsMax);
        else g_physics->clearBounds();
    }
    LOGI("loaded map '" + level_.name + "' boxes=" + std::to_string(level_.boxes.size()) +
         " props=" + std::to_string(level_.props.size()) +
         " weapons=" + std::to_string(level_.weapons.size()) +
         " spawns=" + std::to_string(level_.spawns.size()) +
         " targets=" + std::to_string(level_.targets.size()) +
         (level_.hasBounds ? (" bounds=" + std::to_string(level_.boundsMin.x) + ".." + std::to_string(level_.boundsMax.x) +
                              " x " + std::to_string(level_.boundsMin.z) + ".." + std::to_string(level_.boundsMax.z)) : std::string()),
         "world");
    return true;
}

void World::render(Renderer& r, TextureManager& tex, ModelManager& models) const {
    for (auto& b : level_.boxes) {
        if (!b.visible) continue;               // invisible boundary walls
        unsigned tid = b.texture.empty() ? 0 : tex.get(b.texture);
        r.drawBox(b.pos, b.size, Color(b.color.x, b.color.y, b.color.z), tid, tid != 0);
    }
    if (g_physics) {
        for (auto& rb : g_physics->bodies()) {
            if (!rb.model.empty() && rb.model != "box") {
                models.drawNamed(rb.model, rb.transform(), Color(rb.color.x, rb.color.y, rb.color.z));
            } else {
                unsigned tid = rb.material.empty() ? 0 : tex.get(rb.material);
                r.drawBox(rb.pos, rb.halfExtents * 2.0f, Color(rb.color.x, rb.color.y, rb.color.z), tid, tid != 0);
            }
        }
    }
    for (size_t i = 0; i < level_.targets.size(); ++i) {
        auto& t = level_.targets[i];
        Color c = t.hit ? Color(0.9f, 0.2f, 0.15f) : Color(0.95f, 0.95f, 0.92f);
        r.drawBox(t.pos, Vec3(t.size.x, t.size.y, 0.12f), c);
        r.drawBox(t.pos + Vec3(0, -t.size.y * 0.15f, 0.07f), Vec3(t.size.x * 0.35f, t.size.y * 0.35f, 0.02f),
                  t.hit ? Color(0,0,0) : Color(0.85f, 0.15f, 0.1f));
        (void)i;
    }
}

bool World::traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const {
    Vec3 dir = b - a;
    float len = glm::length(dir);
    if (len < 1e-6f) return false;
    dir /= len;
    bool hit = false;
    float best = len;

    // static AABBs
    if (g_physics) {
        const auto& statics = g_physics->statics();
        for (size_t si = 0; si < statics.size(); ++si) {
            const auto& box = statics[si];
            float tmin = 0, tmax = best;
            Vec3 nrm(0,1,0);
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                if (std::abs(dir[i]) < 1e-7f) {
                    if (a[i] < box.min[i] || a[i] > box.max[i]) { ok = false; break; }
                } else {
                    float inv = 1.0f / dir[i];
                    float t1 = (box.min[i] - a[i]) * inv, t2 = (box.max[i] - a[i]) * inv;
                    float tn = std::min(t1, t2), tf = std::max(t1, t2);
                    if (tn > tmin) { tmin = tn; nrm = Vec3(0); nrm[i] = t1 > t2 ? 1.0f : -1.0f; }
                    tmax = std::min(tmax, tf);
                    if (tmin > tmax) { ok = false; break; }
                }
            }
            if (ok && tmin <= best) {
                best = tmin; hit = true;
                point = a + dir * tmin; normal = nrm;
                // Look up the level box so the impact can pick the right decal/particles.
                // Invisible boundary walls report material -1 (hard, no decals).
                material = 0;
                for (auto& lb : level_.boxes) {
                    if (!lb.solid) continue;
                    Vec3 lo = lb.pos - lb.size * 0.5f - Vec3(0.03f), hi = lb.pos + lb.size * 0.5f + Vec3(0.03f);
                    if (point.x >= lo.x && point.x <= hi.x && point.y >= lo.y && point.y <= hi.y && point.z >= lo.z && point.z <= hi.z &&
                        lb.pos.y - lb.size.y * 0.5f <= point.y) {
                        material = lb.visible ? lb.material : -1;
                        break;
                    }
                }
                if (body) *body = nullptr;
            }
        }
        // dynamic bodies
        Vec3 bhit, bnrm; RigidBody* bbody = nullptr;
        if (g_physics->raycastBodies(a, dir, best, bhit, bnrm, &bbody) && bbody) {
            float t = glm::dot(bhit - a, dir);
            if (t <= best) {
                best = t; hit = true;
                point = bhit; normal = bnrm; material = 2;
                if (body) *body = bbody;
            }
        }
    }
    // shooting targets
    for (auto& t : level_.targets) {
        Vec3 mn = t.pos - Vec3(t.size.x*0.5f, t.size.y*0.5f, 0.1f);
        Vec3 mx = t.pos + Vec3(t.size.x*0.5f, t.size.y*0.5f, 0.1f);
        float tmin = 0, tmax = best;
        bool ok = true;
        for (int i = 0; i < 3; ++i) {
            if (std::abs(dir[i]) < 1e-7f) { if (a[i] < mn[i] || a[i] > mx[i]) { ok = false; break; } }
            else {
                float inv = 1.0f/dir[i], t1=(mn[i]-a[i])*inv, t2=(mx[i]-a[i])*inv;
                if (std::min(t1,t2) > tmin) tmin = std::min(t1,t2);
                tmax = std::min(tmax, std::max(t1,t2));
                if (tmin > tmax) { ok = false; break; }
            }
        }
        if (ok && tmin <= best) { best = tmin; hit = true; point = a + dir*tmin; normal = Vec3(0,0,1); material = 4; if (body) *body=nullptr; }
    }
    return hit;
}

bool World::moveCapsule(const Vec3& from, const Vec3& to, float radius, float height, Vec3& resolved) const {
    (void)from;
    resolved = to;
    if (!g_physics) return false;
    bool collided = false;
    // Iterative resolution: a capsule wedged into a corner needs a couple of passes before
    // every push-out stops overlapping anything.
    for (int iter = 0; iter < 4; ++iter) {
        bool any = false;
        for (const auto& b : g_physics->statics()) {
            Vec3 push;
            if (capsuleVsAABB(resolved, radius, height, b, push)) {
                resolved += push;
                any = true; collided = true;
            }
        }
        if (!any) break;
    }
    return collided;
}

bool World::overlapsSolid(const Vec3& foot, float radius, float height) const {
    if (!g_physics) return false;
    for (const auto& b : g_physics->statics()) {
        Vec3 push;
        if (capsuleVsAABB(foot, radius, height, b, push)) return true;
    }
    return false;
}

bool World::floorBelow(const Vec3& foot, float radius, float maxDrop, float& floorY) const {
    if (!g_physics) return false;
    bool found = false;
    float best = -1e9f;
    for (const auto& b : g_physics->statics()) {
        // Must overlap horizontally
        if (foot.x + radius <= b.min.x || foot.x - radius >= b.max.x) continue;
        if (foot.z + radius <= b.min.z || foot.z - radius >= b.max.z) continue;
        // Top must be at or below the foot (with a small tolerance for standing exactly on it)
        if (b.max.y > foot.y + 0.02f) continue;
        if (b.max.y < foot.y - maxDrop) continue;
        if (b.max.y > best) { best = b.max.y; found = true; }
    }
    if (found) floorY = best;
    return found;
}

bool World::grounded(const Vec3& foot, float radius, float height, float tol) const {
    (void)height;
    if (!g_physics) return false;
    for (const auto& b : g_physics->statics()) {
        if (foot.x + radius <= b.min.x + 0.001f || foot.x - radius >= b.max.x - 0.001f) continue;
        if (foot.z + radius <= b.min.z + 0.001f || foot.z - radius >= b.max.z - 0.001f) continue;
        if (b.max.y <= foot.y + tol && b.max.y >= foot.y - tol) return true;
    }
    return false;
}

std::vector<std::string> World::availableMaps(const std::string& dataDir) const {
    std::vector<std::string> out;
    std::string dir = dataDir + "/maps";
    if (fs::exists(dir)) {
        for (auto& e : fs::directory_iterator(dir))
            if (e.path().extension() == ".elvl") out.push_back(e.path().stem().string());
    }
    if (g_textureManager) {
        for (auto& n : g_textureManager->archive().names())
            if (n.rfind("maps/", 0) == 0 && n.size() > 9 && n.substr(n.size()-5) == ".elvl")
                out.push_back(n.substr(5, n.size() - 10));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

Vec3 World::spawnPos(int index) const {
    if (level_.spawns.empty()) return Vec3(0, 1.7f, 0);
    return level_.spawns[size_t(index) % level_.spawns.size()].pos;
}
float World::spawnYaw(int index) const {
    if (level_.spawns.empty()) return 0;
    return level_.spawns[size_t(index) % level_.spawns.size()].yaw;
}
void World::hitTarget(int idx) {
    if (idx >= 0 && idx < int(level_.targets.size())) level_.targets[idx].hit = true;
}
int World::targetsHit() const {
    int n = 0; for (auto& t : level_.targets) if (t.hit) ++n; return n;
}

} // namespace enc
