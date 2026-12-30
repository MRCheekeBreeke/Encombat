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
    auto u32 = [&]() -> uint32_t { uint32_t v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    auto f32 = [&]() -> float { float v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    // NOTE: never write Vec3(f32(), f32(), f32()) — C++ argument evaluation order is
    // unspecified and GCC evaluates right-to-left, which silently scrambles the axes.
    auto vec3 = [&]() -> Vec3 { float x = f32(), y = f32(), z = f32(); return Vec3(x, y, z); };
    auto bounds = [&]() { if (p + 4 > raw.size()) { p = raw.size(); return; } };
    uint32_t version = u32();
    if (version != 1) { LOGE("unsupported level version"); return false; }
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

    uint32_t boxCount = u32();
    for (uint32_t i = 0; i < boxCount; ++i) {
        LevelBox b;
        b.pos = vec3();
        b.size = vec3();
        b.color = vec3();
        b.texture = str();
        b.material = int(u32());
        b.solid = (u32() & 1) != 0;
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

    if (g_physics) {
        g_physics->clear();
        for (auto& b : level_.boxes)
            if (b.solid) g_physics->addStaticBox(b.pos, b.size, "level");
        for (auto& pr : level_.props) {
            RigidBody rb;
            rb.shape = pr.shape == 1 ? BodyShape::Sphere : (pr.shape == 2 ? BodyShape::Cylinder : BodyShape::Box);
            rb.halfExtents = pr.size * 0.5f;
            rb.radius = std::max(pr.size.x, pr.size.z) * 0.5f;
            rb.pos = pr.pos;
            rb.setMass(pr.mass);
            rb.restitution = 0.2f; rb.friction = 0.6f;
            rb.model = pr.model; rb.material = pr.texture;
            rb.color = Color(0.6f,0.6f,0.6f).rgb();
            g_physics->addBody(rb);
        }
    }
    LOGI("loaded map '" + level_.name + "' boxes=" + std::to_string(level_.boxes.size()) +
         " props=" + std::to_string(level_.props.size()) +
         " weapons=" + std::to_string(level_.weapons.size()) +
         " spawns=" + std::to_string(level_.spawns.size()) +
         " targets=" + std::to_string(level_.targets.size()));
    return true;
}

void World::render(Renderer& r, TextureManager& tex, ModelManager& models) const {
    for (auto& b : level_.boxes) {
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
        for (const auto& box : g_physics->statics()) {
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
                point = a + dir * tmin; normal = nrm; material = 0;
                if (body) *body = nullptr;
            }
        }
        // dynamic bodies (sphere approximation, good enough for 6DOF props)
        for (auto& rb : g_physics->bodies()) {
            Vec3 oc = a - rb.pos;
            float r = rb.supportRadius() * 0.9f;
            float bq = glm::dot(oc, dir), cq = glm::dot(oc, oc) - r*r;
            float disc = bq*bq - cq;
            if (disc < 0) continue;
            float t = -bq - std::sqrt(disc);
            if (t < 0 || t > best) continue;
            best = t; hit = true;
            point = a + dir * t;
            normal = glm::normalize(point - rb.pos);
            material = 2;
            if (body) *body = (RigidBody*)&rb;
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
    resolved = to;
    if (!g_physics) return false;
    bool collided = false;
    // horizontal check against statics expanded by player radius
    for (const auto& b : g_physics->statics()) {
        float cy = resolved.y + height * 0.5f;
        if (b.max.y < resolved.y + 0.15f || b.min.y > resolved.y + height - 0.05f) continue;
        if (resolved.x + radius > b.min.x && resolved.x - radius < b.max.x &&
            resolved.z + radius > b.min.z && resolved.z - radius < b.max.z) {
            // push out along smallest penetration
            float px = std::min(resolved.x + radius - b.min.x, b.max.x - (resolved.x - radius));
            float pz = std::min(resolved.z + radius - b.min.z, b.max.z - (resolved.z - radius));
            if (px < pz) resolved.x += (resolved.x > (b.min.x + b.max.x)*0.5f ? px : -px);
            else resolved.z += (resolved.z > (b.min.z + b.max.z)*0.5f ? pz : -pz);
            collided = true;
        }
        (void)cy;
    }
    // ground support
    float foot = resolved.y;
    float bestFloor = -1e9f;
    for (const auto& b : g_physics->statics()) {
        if (resolved.x + radius < b.min.x || resolved.x - radius > b.max.x ||
            resolved.z + radius < b.min.z || resolved.z - radius > b.max.z) continue;
        if (b.max.y <= foot + 0.35f && b.max.y > bestFloor) bestFloor = b.max.y;
    }
    if (bestFloor > -1e8f && resolved.y < bestFloor + 0.05f) { resolved.y = bestFloor; collided = true; }
    return collided;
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
