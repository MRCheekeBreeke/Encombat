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

float Terrain::heightAt(float x, float z) const {
    if (!present || nx < 2 || nz < 2) return -1e9f;
    float fx = (x - originX) / cell, fz = (z - originZ) / cell;
    if (fx < 0.0f || fz < 0.0f || fx > float(nx - 1) || fz > float(nz - 1)) return -1e9f;
    int ix = int(fx), iz = int(fz);
    if (ix >= nx - 1) ix = nx - 2;
    if (iz >= nz - 1) iz = nz - 2;
    float tx = fx - float(ix), tz = fz - float(iz);
    float h00 = heights[size_t(iz) * nx + ix];
    float h10 = heights[size_t(iz) * nx + ix + 1];
    float h01 = heights[size_t(iz + 1) * nx + ix];
    float h11 = heights[size_t(iz + 1) * nx + ix + 1];
    return lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
}

Vec3 Terrain::normalAt(float x, float z) const {
    float hx = heightAt(x + cell, z), hx2 = heightAt(x - cell, z);
    float hz = heightAt(x, z + cell), hz2 = heightAt(x, z - cell);
    if (hx < -1e8f) hx = heightAt(x, z);
    if (hx2 < -1e8f) hx2 = hx;
    if (hz < -1e8f) hz = heightAt(x, z);
    if (hz2 < -1e8f) hz2 = hz;
    return glm::normalize(Vec3(-(hx - hx2) / (2.0f * cell), 1.0f, -(hz - hz2) / (2.0f * cell)));
}

void Terrain::buildMesh() {
    meshVerts.clear(); meshUVs.clear(); meshNorms.clear();
    rockVerts.clear(); rockUVs.clear(); rockNorms.clear();
    if (!present || nx < 2 || nz < 2) return;
    normals.assign(size_t(nx) * nz * 3, 0.0f);
    for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
        Vec3 n = normalAt(originX + x * cell, originZ + z * cell);
        size_t i = (size_t(z) * nx + x) * 3;
        normals[i] = n.x; normals[i + 1] = n.y; normals[i + 2] = n.z;
    }
    // Steep triangles (average vertex normal pointing sideways) use the rock texture.
    auto isSteep = [&](int x0, int z0, int x1, int z1, int x2, int z2) {
        if (texture2.empty()) return false;
        float ny = (normals[(size_t(z0) * nx + x0) * 3 + 1] + normals[(size_t(z1) * nx + x1) * 3 + 1] +
                    normals[(size_t(z2) * nx + x2) * 3 + 1]) / 3.0f;
        return ny < 0.80f;
    };
    auto emit = [&](int x0, int z0, int x1, int z1, int x2, int z2) {
        bool rock = isSteep(x0, z0, x1, z1, x2, z2);
        auto& V = rock ? rockVerts : meshVerts;
        auto& U = rock ? rockUVs : meshUVs;
        auto& N = rock ? rockNorms : meshNorms;
        int xs[3] = {x0, x1, x2}, zs[3] = {z0, z1, z2};
        for (int k = 0; k < 3; ++k) {
            size_t i = size_t(zs[k]) * nx + xs[k];
            V.push_back(originX + xs[k] * cell);
            V.push_back(heights[i]);
            V.push_back(originZ + zs[k] * cell);
            U.push_back((originX + xs[k] * cell) / tile);
            U.push_back((originZ + zs[k] * cell) / tile);
            N.push_back(normals[i * 3]);
            N.push_back(normals[i * 3 + 1]);
            N.push_back(normals[i * 3 + 2]);
        }
    };
    for (int z = 0; z + 1 < nz; ++z) for (int x = 0; x + 1 < nx; ++x) {
        emit(x, z, x, z + 1, x + 1, z);
        emit(x + 1, z, x, z + 1, x + 1, z + 1);
    }
}

// Parse one `.elvl` file into a Level (no physics, no state).  Returns false on a bad
// header or a truncated file.  v6 appends two sections after the targets: the overlay
// dependencies (names of base maps this level is built on) and the embedded Lua scripts.
static bool parseLevel(const std::vector<uint8_t>& raw, const std::string& mapName, Level& out) {
    if (raw.size() < 32 || std::memcmp(raw.data(), "ENCELVL1", 8) != 0) return false;
    size_t p = 8;
    auto u32 = [&]() -> uint32_t { if (p + 4 > raw.size()) return 0; uint32_t v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    auto f32 = [&]() -> float { if (p + 4 > raw.size()) return 0; float v=0; std::memcpy(&v, raw.data()+p, 4); p+=4; return v; };
    // NOTE: never write Vec3(f32(), f32(), f32()) — C++ argument evaluation order is
    // unspecified and GCC evaluates right-to-left, which silently scrambles the axes.
    auto vec3 = [&]() -> Vec3 { float x = f32(), y = f32(), z = f32(); return Vec3(x, y, z); };
    auto bounds = [&]() { if (p + 4 > raw.size()) { p = raw.size(); return; } };
    uint32_t version = u32();
    if (version < 1 || version > 7) { LOGE_C("world", "unsupported level version " + std::to_string(version)); return false; }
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
    out = Level{};
    out.name = str(); out.author = str(); out.description = str();
    uint32_t sky = u32(), fog = u32(), flags = u32();
    out.skyHex = sky; out.fogHex = fog;
    out.night = (flags & 1) != 0;
    out.nvAvailable = (flags & 2) != 0;
    if (version >= 2) {
        out.skyTex = str();
        out.fogStart = f32();
        out.fogEnd = f32();
        out.boundsMin = vec3();
        out.boundsMax = vec3();
        out.hasBounds = out.boundsMax.x > out.boundsMin.x + 1.0f;
        if (out.skyTex.empty()) out.skyTex = out.night ? "tex/sky_night.etx" : "tex/sky_day.etx";
        if (out.fogEnd <= out.fogStart) { out.fogStart = 70.0f; out.fogEnd = 650.0f; }
    } else {
        out.skyTex = out.night ? "tex/sky_night.etx" : "tex/sky_day.etx";
    }

    if (version >= 3) {
        uint32_t hasTerrain = u32();
        if (hasTerrain) {
            Terrain& t = out.terrain;
            t.present = true;
            t.originX = f32(); t.originZ = f32();
            t.cell = f32();
            t.nx = int(u32()); t.nz = int(u32());
            t.texture = str();
            t.texture2 = str();
            t.tile = f32();
            if (t.nx < 2 || t.nz < 2 || t.nx > 512 || t.nz > 512 || t.cell <= 0.05f) {
                LOGE_C("world", "bad terrain header in level " + mapName);
                t.present = false;
                return false;
            }
            size_t n = size_t(t.nx) * t.nz;
            if (p + n * 4 > raw.size()) { LOGE_C("world", "truncated terrain heights"); return false; }
            t.heights.resize(n);
            std::memcpy(t.heights.data(), raw.data() + p, n * 4);
            p += n * 4;
            t.buildMesh();
        }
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
        if (version >= 4) b.yaw = f32();
        if (version >= 5) b.topTexture = str();
        out.boxes.push_back(b);
    }
    if (version >= 5) {
        uint32_t decoCount = u32();
        for (uint32_t i = 0; i < decoCount; ++i) {
            LevelDeco d;
            float px = f32(), py = f32(), pz = f32();
            d.pos = Vec3(px, py, pz);
            d.scale = f32(); d.yaw = f32();
            d.model = str();
            out.decos.push_back(d);
        }
    }
    uint32_t propCount = u32();
    for (uint32_t i = 0; i < propCount; ++i) {
        LevelProp pr;
        pr.pos = vec3();
        pr.size = vec3();
        pr.model = str(); pr.texture = str();
        pr.mass = f32(); pr.material = int(u32()); pr.shape = int(u32());
        out.props.push_back(pr);
    }
    uint32_t weaponCount = u32();
    for (uint32_t i = 0; i < weaponCount; ++i) {
        LevelWeapon w;
        w.pos = vec3();
        w.defName = str();
        std::string atts = str();
        if (!atts.empty()) w.attachments = split(atts, ',');
        out.weapons.push_back(w);
    }
    uint32_t spawnCount = u32();
    for (uint32_t i = 0; i < spawnCount; ++i) {
        SpawnPoint s; s.pos = vec3(); s.yaw = f32();
        out.spawns.push_back(s);
    }
    uint32_t targetCount = u32();
    for (uint32_t i = 0; i < targetCount; ++i) {
        Target t; t.pos = vec3(); t.size = vec3(); t.type = int(u32());
        out.targets.push_back(t);
    }
    if (version >= 6) {
        // Overlay dependencies: names of the maps this one is built on top of.
        uint32_t depCount = u32();
        for (uint32_t i = 0; i < depCount; ++i) out.depends.push_back(lower(str()));
        // Embedded Lua scripts (map logic lives in the map file, not in the engine).
        uint32_t scrCount = u32();
        for (uint32_t i = 0; i < scrCount; ++i) {
            uint32_t nlen = u32();
            if (p + nlen > raw.size()) return false;
            LevelScript sc;
            sc.name.assign((const char*)raw.data() + p, nlen); p += nlen;
            uint32_t slen = u32();
            if (p + slen > raw.size()) return false;
            sc.source.assign((const char*)raw.data() + p, slen); p += slen;
            out.scripts.push_back(std::move(sc));
        }
    }
    if (version >= 7) {
        // Spawn sets: enemy entry points (survival waves arrive from the map edges) and
        // multiplayer player spawns (one per corner). Both are plain (eye position, yaw)
        // pairs, the same encoding as `spawns`.
        uint32_t enemyCount = u32();
        for (uint32_t i = 0; i < enemyCount; ++i) {
            SpawnPoint s; s.pos = vec3(); s.yaw = f32();
            out.enemySpawns.push_back(s);
        }
        uint32_t playerCount = u32();
        for (uint32_t i = 0; i < playerCount; ++i) {
            SpawnPoint s; s.pos = vec3(); s.yaw = f32();
            out.playerSpawns.push_back(s);
        }
    }
    return true;
}

// Merge an overlay layer onto the base it depends on: the base keeps its geometry and
// the overlay adds its own boxes/decos/props/weapons/targets, overrides the sky/fog/mood
// and appends its scripts.  Spawns/targets are replaced only when the overlay defines any
// (so an overlay can move the spawn without copying the whole base map).
static void applyOverlay(Level& base, const Level& over) {
    if (!over.description.empty()) base.description = over.description;
    base.name = over.name;
    if (!over.author.empty()) base.author = over.author;
    base.skyHex = over.skyHex; base.fogHex = over.fogHex;
    base.night = over.night; base.nvAvailable = over.nvAvailable;
    if (!over.skyTex.empty()) base.skyTex = over.skyTex;
    base.fogStart = over.fogStart; base.fogEnd = over.fogEnd;
    if (over.hasBounds) { base.boundsMin = over.boundsMin; base.boundsMax = over.boundsMax; base.hasBounds = true; }
    if (over.terrain.present) base.terrain = over.terrain;
    base.boxes.insert(base.boxes.end(), over.boxes.begin(), over.boxes.end());
    base.decos.insert(base.decos.end(), over.decos.begin(), over.decos.end());
    base.props.insert(base.props.end(), over.props.begin(), over.props.end());
    base.weapons.insert(base.weapons.end(), over.weapons.begin(), over.weapons.end());
    if (!over.spawns.empty()) base.spawns = over.spawns;
    if (!over.enemySpawns.empty()) base.enemySpawns = over.enemySpawns;
    if (!over.playerSpawns.empty()) base.playerSpawns = over.playerSpawns;
    base.targets.insert(base.targets.end(), over.targets.begin(), over.targets.end());
    base.scripts.insert(base.scripts.end(), over.scripts.begin(), over.scripts.end());
}

bool World::load(const std::string& dataDir, const std::string& mapName) {
    Archive* ar = g_textureManager ? &g_textureManager->archive() : nullptr;
    // Resolve the layer chain depth-first: bases first, then the mods that depend on them.
    // A dependency cycle or a missing base fails the load with a clear log line.
    std::vector<std::pair<std::string, Level>> chain;
    std::vector<std::string> visiting;
    auto collect = [&](auto&& self, const std::string& rawName) -> bool {
        std::string name = lower(rawName);
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".elvl") == 0)
            name = name.substr(0, name.size() - 5);
        for (auto& v : visiting) if (v == name) {
            LOGE_C("world", "level dependency cycle: " + name);
            return false;
        }
        std::vector<uint8_t> raw = readLevelFile(dataDir, name, ar);
        Level lv;
        if (!parseLevel(raw, name, lv)) {
            LOGE_C("world", "level not found or bad magic: " + name);
            return false;
        }
        visiting.push_back(name);
        for (auto& dep : lv.depends) {
            if (!self(self, dep)) return false;
        }
        visiting.pop_back();
        chain.push_back({name, std::move(lv)});
        return true;
    };
    if (!collect(collect, mapName)) return false;

    level_ = std::move(chain.front().second);
    level_.layers.clear();
    level_.layers.push_back(chain.front().first);
    for (size_t i = 1; i < chain.size(); ++i) {
        applyOverlay(level_, chain[i].second);
        level_.layers.push_back(chain[i].first);
    }
    mapName_ = chain.back().first;
    // Playable bounds can come from the level file (v2) or be derived from the footprint of
    // the visible solid geometry.  The derived box is ALSO used to widen an authored box
    // that does not cover the level: `level_bounds(boxes)` only looks at visible solids and
    // skips distant aprons, so a terrain map with a couple of small bunkers produced a box
    // of 49 x 28 m while its spawn point and props sat tens of metres outside it - every
    // prop then failed the physics clamp on the first tick and got teleported to its home
    // position ~86 times a second, spamming the log and burning substeps on dead bodies.
    {
        bool anyVis = false;
        Vec3 mn(1e9f), mx(-1e9f);
        for (auto& b : level_.boxes) {
            if (!b.solid || !b.visible) continue;
            if (b.size.y > 24.0f) continue;
            Vec3 lo = b.pos - b.size * 0.5f, hi = b.pos + b.size * 0.5f;
            mn = glm::min(mn, Vec3(lo.x, lo.y, lo.z));
            mx = glm::max(mx, Vec3(hi.x, hi.y, hi.z));
            anyVis = true;
        }
        if (anyVis) {
            const float pad = 8.0f;
            // Special case: a map built on a heightfield with almost no solid architecture
            // (forest valley, snow fields) has a footprint that does not describe the
            // playable area; the boundary walls of the map do.  Use the invisible walls'
            // extent when the visible solids are a tiny island in the middle of them.
            Vec3 wmn(1e9f), wmx(-1e9f);
            bool anyWall = false;
            for (auto& b : level_.boxes) {
                if (b.visible || !b.solid) continue;
                Vec3 lo = b.pos - b.size * 0.5f, hi = b.pos + b.size * 0.5f;
                wmn = glm::min(wmn, lo); wmx = glm::max(wmx, hi);
                anyWall = true;
            }
            bool tiny = (mx.x - mn.x) < 80.0f || (mx.z - mn.z) < 80.0f;
            bool wallCovers = level_.terrain.present && anyWall && tiny &&
                              wmx.x - wmn.x > (mx.x - mn.x) * 1.5f && wmx.z - wmn.z > (mx.z - mn.z) * 1.5f;
            if (wallCovers) {
                mn = Vec3(std::min(mn.x, wmn.x), mn.y, std::min(mn.z, wmn.z));
                mx = Vec3(std::max(mx.x, wmx.x), mx.y, std::max(mx.z, wmx.z));
            }
            Vec3 dmin(mn.x - pad, -50.0f, mn.z - pad);
            Vec3 dmax(mx.x + pad, std::max(400.0f, mx.y), mx.z + pad);
            if (!level_.hasBounds) {
                level_.boundsMin = dmin;
                level_.boundsMax = dmax;
                level_.hasBounds = true;
            } else {
                // Never shrink an authored box; grow it so the spawn points, props and the
                // player's feet distance always sit inside.
                Vec3 emin = glm::min(level_.boundsMin, dmin);
                Vec3 emax = glm::max(level_.boundsMax, dmax);
                if (emin.x != level_.boundsMin.x || emin.z != level_.boundsMin.z ||
                    emax.x != level_.boundsMax.x || emax.z != level_.boundsMax.z) {
                    LOGW_C("world", "level bounds widened to cover the map: " +
                           std::to_string(emin.x) + ".." + std::to_string(emax.x) + " x " +
                           std::to_string(emin.z) + ".." + std::to_string(emax.z));
                    level_.boundsMin = emin;
                    level_.boundsMax = emax;
                }
            }
        }
    }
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

    int decoMeshCount = 0;
    if (g_physics) {
        g_physics->clear();
        if (level_.terrain.present) {
            const Terrain* tp = &level_.terrain;
            g_physics->setTerrain([tp](float x, float z) { return tp->heightAt(x, z); });
        }
        for (auto& b : level_.boxes) {
            if (!b.solid) continue;
            if (b.yaw != 0.0f) {
                // Rotated box: collide with the real rotated volume (a triangle-mesh box
                // instance) instead of its enclosing world-aligned box, which collided
                // along empty space around the corners.
                static std::map<std::pair<uint32_t, uint32_t>, std::shared_ptr<const TriMesh>> boxMeshes;
                uint32_t kx, ky;
                std::memcpy(&kx, &b.size.x, 4); std::memcpy(&ky, &b.size.y, 4);
                uint32_t kz; std::memcpy(&kz, &b.size.z, 4);
                auto makeKey = [](uint32_t a, uint32_t b_, uint32_t c) {
                    uint64_t h = (uint64_t(a) * 73856093ull) ^ (uint64_t(b_) * 19349663ull) ^ (uint64_t(c) * 83492791ull);
                    return std::pair<uint32_t, uint32_t>(uint32_t(h >> 32), uint32_t(h & 0xffffffffu));
                };
                auto key = makeKey(kx, ky, kz);
                auto it = boxMeshes.find(key);
                if (it == boxMeshes.end()) {
                    auto mesh = std::make_shared<TriMesh>();
                    *mesh = buildBoxMesh(b.size, 4);
                    it = boxMeshes.emplace(key, std::move(mesh)).first;
                }
                g_physics->addStaticMesh(it->second, b.pos, b.yaw, 1.0f,
                                         b.visible ? "level" : "boundary", b.visible ? b.material : -1);
            } else {
                g_physics->addStaticBox(b.pos, b.size, b.visible ? "level" : "boundary", b.visible ? b.material : -1);
            }
        }
        for (auto& pr : level_.props) {
            RigidBody rb;
            rb.kind = pr.mass <= 0.0f ? BodyKind::Static : BodyKind::Dynamic;
            rb.shape = pr.shape == 1 ? BodyShape::Sphere : (pr.shape == 2 ? BodyShape::Cylinder : BodyShape::Box);
            rb.halfExtents = pr.size * 0.5f;
            rb.radius = std::max(pr.size.x, pr.size.z) * 0.5f;
            if (rb.shape == BodyShape::Sphere) rb.halfExtents = Vec3(rb.radius);
            else if (rb.shape == BodyShape::Cylinder) rb.halfExtents = Vec3(rb.radius, pr.size.y * 0.5f, rb.radius);
            rb.pos = pr.pos;
            rb.setMass(pr.mass);
            rb.restitution = 0.12f; rb.friction = 0.72f;
            rb.linearDamping = 0.10f; rb.angularDamping = 0.30f;
            rb.model = pr.model; rb.material = pr.texture;
            rb.color = Color(0.6f,0.6f,0.6f).rgb();
            rb.homePos = pr.pos;
            // Dynamic props collide with their real model mesh when one exists: a barrel
            // rests and rolls on its rim and hoops, not on an idealised cylinder.
            if (rb.kind == BodyKind::Dynamic && !pr.model.empty()) {
                if (auto mesh = sharedTriMesh(pr.model)) {
                    if (mesh->triangleCount() > 0) PhysicsWorld::setBodyMesh(rb, mesh);
                }
            }
            if (rb.kind == BodyKind::Static) {
                // Static props are part of the collision world: register their box so
                // bullets and capsules hit them like any other solid geometry, and the
                // render model itself as a triangle mesh so bodies collide with its real
                // silhouette (a barrel's rim, a crate's bevels).
                Vec3 sz = pr.shape == 1 ? Vec3(rb.radius * 2.0f) : pr.size;
                g_physics->addStaticBox(pr.pos, sz, "prop", pr.material);
                if (!pr.model.empty()) {
                    // The prop is rendered from the model at scale 1, so its collision mesh
                    // is the same model mesh: what is drawn is what is hit.
                    if (auto mesh = sharedTriMesh(pr.model))
                        g_physics->addStaticMesh(mesh, pr.pos, 0.0f, 1.0f, "propmesh", pr.material);
                }
                // A STATIC prop's collision lives in the static geometry above, so its
                // proxy body must not collide a second time.  A DYNAMIC prop (barrels,
                // crates on the proving ground) has no static geometry: its own body IS
                // the collider.  Clearing collidesBodies for dynamic props dropped them
                // out of raycastBodies() and out of every body/body pair - the barrels
                // became intangible (no bullet hit, no push, no collision with the player).
                rb.collidesBodies = false;
            }
            g_physics->addBody(rb);
        }
        // Decorative models: trees collide with their trunks, boulders, logs, vehicles,
        // lamps and watchtowers with their whole mesh.  Alpha-card bushes, mountains and
        // visual-only foliage stay without collision.
        for (auto& d : level_.decos) {
            if (d.model.empty()) continue;
            if (d.model.find("bush") != std::string::npos) continue;
            if (d.model.find("mountain") != std::string::npos) continue;
            if (d.model.find("foliage") != std::string::npos) continue;
            auto mesh = sharedTriMesh(d.model);
            if (!mesh) continue;
            g_physics->addStaticMesh(mesh, d.pos, d.yaw, d.scale, "deco", 0);
            decoMeshCount++;
        }
        if (level_.hasBounds) g_physics->setBounds(level_.boundsMin, level_.boundsMax);
        else g_physics->clearBounds();
        g_physics->rebuildBroadphase();
    }
    LOGI_C("world", "loaded map '" + level_.name + "' terrain=" + (level_.terrain.present ?
         (std::to_string(level_.terrain.nx) + "x" + std::to_string(level_.terrain.nz)) : std::string("no")) +
         " boxes=" + std::to_string(level_.boxes.size()) +
         " props=" + std::to_string(level_.props.size()) +
         " meshes=" + std::to_string(g_physics ? g_physics->staticMeshCount() : size_t(0)) +
         " decoMeshes=" + std::to_string(decoMeshCount) +
         " weapons=" + std::to_string(level_.weapons.size()) +
         " spawns=" + std::to_string(level_.spawns.size()) +
         " enemySpawns=" + std::to_string(level_.enemySpawns.size()) +
         " playerSpawns=" + std::to_string(level_.playerSpawns.size()) +
         " targets=" + std::to_string(level_.targets.size()) +
         " layers=" + std::to_string(level_.layers.size()) +
         " scripts=" + std::to_string(level_.scripts.size()) +
         (level_.hasBounds ? (" bounds=" + std::to_string(level_.boundsMin.x) + ".." + std::to_string(level_.boundsMax.x) +
                              " x " + std::to_string(level_.boundsMin.z) + ".." + std::to_string(level_.boundsMax.z)) : std::string()));
    return true;
}

void World::render(Renderer& r, TextureManager& tex, ModelManager& models) const {
    if (level_.terrain.present) {
        const Terrain& t = level_.terrain;
        Mat4 identity = glm::identity<Mat4>();
        if (!t.meshVerts.empty()) {
            unsigned tid = t.texture.empty() ? 0 : tex.get(t.texture);
            r.drawMesh(t.meshVerts.data(), int(t.meshVerts.size() / 3), t.meshUVs.data(), t.meshNorms.data(),
                       identity, Color(1, 1, 1), tid, tid != 0);
        }
        if (!t.rockVerts.empty()) {
            unsigned tid2 = t.texture2.empty() ? 0 : tex.get(t.texture2);
            r.drawMesh(t.rockVerts.data(), int(t.rockVerts.size() / 3), t.rockUVs.data(), t.rockNorms.data(),
                       identity, Color(1, 1, 1), tid2, tid2 != 0);
        }
    }
    // Level tints are authored as relative palette weights (0.3..0.9) on top of mid-tone
    // textures, which made every wall read near-black under the key+fill lighting. Boost
    // the effective tint so surfaces land in a readable range while keeping their variation.
    auto boost = [](float v) { return std::min(1.35f, v * 1.55f); };
    // World metres per texture repeat: facades carry storeys and windows, so one repeat must
    // span a whole building floor rather than two metres. Everything else falls back to the
    // historical 2 m tile.
    auto tileMetres = [](const std::string& t) -> float {
        auto has = [&](const char* k) { return t.find(k) != std::string::npos; };
        if (has("facade_arab")) return 6.8f;          // two storeys (upper windows + viga cornice + shopfront)
        if (has("facade_brick")) return 15.0f;
        if (has("facade_panel")) return 12.0f;
        if (has("roof_tiles")) return 3.2f;
        if (has("roof_metal") || has("corrugated")) return 2.2f;
        if (has("concrete_panel")) return 3.0f;
        if (has("concrete")) return 4.0f;
        if (has("asphalt_road")) return 12.0f;
        if (has("asphalt")) return 6.0f;
        if (has("forest_ground") || has("grass")) return 6.0f;
        if (has("snow_ground") || has("snow.")) return 8.0f;
        if (has("dirt_road") || has("gravel") || has("mud")) return 5.0f;
        if (has("cliff_rock")) return 8.0f;
        if (has("rock") || has("mossy")) return 6.0f;
        if (has("ice")) return 6.0f;
        if (has("stone_wall")) return 3.0f;
        if (has("stucco")) return 3.2f;
        if (has("zellige")) return 2.0f;
        if (has("sand_ground")) return 6.0f;
        if (has("sand_street")) return 4.0f;
        if (has("ground_tiles")) return 4.0f;
        if (has("roof_flat")) return 4.0f;
        if (has("kilim")) return 2.2f;
        if (has("shutter")) return 1.6f;
        if (has("sign_")) return 1.0f;
        if (has("awning_")) return 1.6f;
        if (has("metal_painted") || has("light_metal")) return 1.6f;
        if (has("canvas")) return 1.4f;
        if (has("water_dark")) return 2.5f;
        if (has("car_paint_sand")) return 1.4f;
        if (has("brick") || has("plaster")) return 3.0f;
        if (has("wood_planks")) return 2.0f;
        if (has("wood")) return 1.8f;
        if (has("crate")) return 1.5f;
        if (has("metal")) return 2.4f;
        if (has("rust")) return 2.4f;
        if (has("camo_net")) return 2.2f;
        return 2.0f;
    };
    // Static boxes are batched by texture: a city block has 400+ boxes with six faces each,
    // which used to be ~2500 separate draws (and, on GL, 2500 vertex-buffer uploads per
    // frame). Opaque and depth-tested, so the submission order does not matter.
    r.beginGeoBatch();
    for (auto& b : level_.boxes) {
        if (!b.visible) continue;               // invisible boundary walls
        unsigned tid = b.texture.empty() ? 0 : tex.get(b.texture);
        Color tint(boost(b.color.x), boost(b.color.y), boost(b.color.z));
        float uvk = 1.0f / tileMetres(b.texture);
        if (!b.topTexture.empty() && b.topTexture != b.texture) {
            // Roof texture on the +Y face only: walls keep their facade material.
            unsigned tidTop = tex.get(b.topTexture);
            Renderer::BoxTex bt;
            bt.top = tidTop;
            r.drawBoxTex(b.pos, b.size, b.yaw, tint, tid, tid != 0, bt, uvk);
        } else if (b.yaw != 0.0f || uvk != 0.5f) {
            r.drawBoxTex(b.pos, b.size, b.yaw, tint, tid, tid != 0, Renderer::BoxTex{}, uvk);
        } else {
            r.drawBox(b.pos, b.size, tint, tid, tid != 0);
        }
    }
    r.flushGeoBatch();
    // Static decorative models (trees, vehicles, towers): visual only, no collision.
    // Frustum + distance culling: forest maps have 650+ trees and most of them are behind
    // the camera or far past the fog wall, so skipping them saves hundreds of draws.
    std::vector<Vec4> planes;
    r.frustumPlanes(planes);
    const Camera& cam = r.camera();
    // r_drawdistance (when set) overrides the automatic fog-based cull radius.
    const float cullDist = r.farDistance(std::max(level_.fogEnd, 120.0f) * 1.15f);
    for (auto& d : level_.decos) {
        if (d.model.empty()) continue;
        Vec3 toCam = d.pos - cam.pos;
        if (glm::dot(toCam, toCam) > cullDist * cullDist) continue;
        const Model* mdl = models.load(d.model);
        if (!mdl) continue;
        // model-space bounds centre, rotated by yaw and scaled into world space
        Vec3 bc = (mdl->boundsMin + mdl->boundsMax) * 0.5f * d.scale;
        float cs = std::cos(d.yaw), sn = std::sin(d.yaw);
        Vec3 wc = d.pos + Vec3(bc.x * cs + bc.z * sn, bc.y, -bc.x * sn + bc.z * cs);
        float rad = mdl->boundRadius * d.scale;
        bool cut = false;
        for (const auto& pl : planes) {
            if (pl.x * wc.x + pl.y * wc.y + pl.z * wc.z + pl.w < -rad) { cut = true; break; }
        }
        if (cut) continue;
        Mat4 m = glm::translate(glm::identity<Mat4>(), d.pos);
        if (d.yaw != 0.0f) m = glm::rotate(m, d.yaw, Vec3(0, 1, 0));
        if (d.scale != 1.0f) m = glm::scale(m, Vec3(d.scale));
        models.draw(mdl, m, Color(1, 1, 1, 1));
    }
    if (g_physics) {
        // Frustum + distance culling for bodies: the proving ground parks all 76 weapon stands
        // on static bodies and a city map can hold dozens of crates; without a cull every one
        // of them cost a full model draw even when behind the camera.
        for (auto& rb : g_physics->bodies()) {
            // Ground weapons are owned and drawn by Game (which tracks their bob/pickup
            // state); drawing their body model here too was a second full draw of every gun
            // on the racks (76 models, ~200k triangles a frame).
            if (rb.ownerKind == 1) continue;
            if (rb.model.empty() && rb.material.empty() && rb.kind == BodyKind::Static) continue;
            Vec3 he = rb.worldHalfExtents();
            float rad = glm::length(he) + 0.05f;
            if (glm::dot(rb.pos - cam.pos, rb.pos - cam.pos) > (cullDist + rad) * (cullDist + rad)) continue;
            if (!r.sphereInFrame(rb.pos, rad)) continue;
            if (!rb.model.empty() && rb.model != "box") {
                // Model meshes carry their own origin (the weapon receiver); the collider
                // can be offset via localCenter, so the mesh is drawn from pos/orient.
                models.drawNamed(rb.model, rb.transform(), Color(boost(rb.color.x), boost(rb.color.y), boost(rb.color.z)));
            } else {
                unsigned tid = rb.material.empty() ? 0 : tex.get(rb.material);
                // A plain box body is drawn where its collision box actually is.
                r.drawBox(rb.com(), rb.halfExtents * 2.0f, Color(boost(rb.color.x), boost(rb.color.y), boost(rb.color.z)), tid, tid != 0);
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
    // Cast shadows for the scenery: trees, bushes, lamps and watchtowers throw their REAL
    // silhouette along the key light (built once per map from the model's opaque triangles
    // - see buildDecoShadows()).  The old soft box blob under every tree was a square
    // puddle that did not follow the sun, the trunk or the crown.  Solid level boxes take
    // their shadow from Game::renderSunShadows(), which projects their hulls from the same
    // light so both passes agree.
    buildDecoShadows(r, tex, models);
    r.beginShadowBatch();
    const float shadowRange = 90.0f;
    for (size_t i = 0; i < level_.decos.size() && i < decoShadows_.size(); ++i) {
        const DecoShadow& ds = decoShadows_[i];
        if (!ds.valid) continue;
        Vec3 toCam = ds.center - cam.pos;
        const float cull = shadowRange + ds.radius;
        if (glm::dot(toCam, toCam) > cull * cull) continue;
        // Frustum test against the shadow's own bounding sphere (the shadow centre sits at
        // ground level, `ds.center` is the middle of the silhouette).
        if (!r.sphereInFrame(ds.center, ds.radius)) continue;
        r.pushShadowMesh(ds.mesh);
    }
    r.flushShadowBatch();
}

// Builds the cast-shadow silhouette for every shadow-casting deco once per map + light
// direction.  The geometry is the model's opaque triangles (foliage alpha cards are
// skipped: their bounding quads would project as a giant square), transformed by the
// deco's placement and projected along the key light by buildShadowSilhouette().
void World::buildDecoShadows(const Renderer& r, TextureManager& tex, ModelManager& models) const {
    Vec3 toSun = r.lightDir();
    // Quantise the light direction: the shader/cvars can nudge it, and a 0.03 step rebuild is
    // invisible while keeping the cache valid between frames.
    const int sunKey = int(std::lround(toSun.x * 32.0f)) * 1024 +
                       int(std::lround(toSun.y * 32.0f)) * 32 +
                       int(std::lround(toSun.z * 32.0f));
    if (decoShadowBuilt_ && decoShadowSunKey_ == sunKey && decoShadows_.size() == level_.decos.size())
        return;
    decoShadowSunKey_ = sunKey;
    decoShadowBuilt_ = true;
    decoShadows_.assign(level_.decos.size(), DecoShadow{});
    for (size_t i = 0; i < level_.decos.size(); ++i) {
        const LevelDeco& d = level_.decos[i];
        if (d.model.empty()) continue;
        bool tree = d.model.find("tree") != std::string::npos;
        bool bush = d.model.find("bush") != std::string::npos;
        bool lamp = d.model.find("lamp") != std::string::npos || d.model.find("watchtower") != std::string::npos;
        if (!tree && !bush && !lamp) continue;
        if (d.pos.y > 4.0f) continue;                     // skip things sitting on roofs
        const Model* mdl = const_cast<ModelManager&>(models).load(d.model);
        if (!mdl) continue;
        // Ground plane under the deco: terrain if the map has one, otherwise the deco's base.
        float groundY = d.pos.y;
        if (level_.terrain.present) {
            float gh = level_.terrain.heightAt(d.pos.x, d.pos.z);
            if (gh > -1e8f) groundY = gh;
        }
        // Compose the model matrix once (placement = translate, yaw, scale).
        Mat4 m = glm::translate(glm::identity<Mat4>(), d.pos);
        if (d.yaw != 0.0f) m = glm::rotate(m, d.yaw, Vec3(0, 1, 0));
        if (d.scale != 1.0f) m = glm::scale(m, Vec3(d.scale));
        std::vector<float> tris;
        tris.reserve(1024);
        for (const SubMesh& sm : mdl->submeshes) {
            if (sm.verts.empty()) continue;
            // Skip alpha foliage cards (far too large as a bounding quad) and skinned parts.
            if (!sm.texture.empty() && tex.get(sm.texture)) {
                const Texture* ti = tex.info(tex.get(sm.texture));
                if (ti && ti->hasAlpha) continue;
            }
            if (sm.skinned()) continue;
            const size_t n = sm.verts.size();
            // Indexed submeshes are already expanded to a flat vertex list by the loader,
            // but honour sm.indices when it is a genuine index buffer so a future indexed
            // path still projects the right triangles.
            if (sm.indices.size() == n) {
                for (size_t v = 0; v + 2 < n; v += 3) {
                    for (int k = 0; k < 3; ++k) {
                        Vec3 p = Vec3(m * Vec4(sm.verts[v + k].pos, 1.0f));
                        tris.push_back(p.x); tris.push_back(p.y); tris.push_back(p.z);
                    }
                }
            } else {
                for (size_t t = 0; t + 2 < sm.indices.size(); t += 3) {
                    for (int k = 0; k < 3; ++k) {
                        uint32_t vi = sm.indices[t + k];
                        if (vi >= n) continue;
                        Vec3 p = Vec3(m * Vec4(sm.verts[vi].pos, 1.0f));
                        tris.push_back(p.x); tris.push_back(p.y); tris.push_back(p.z);
                    }
                }
            }
        }
        if (tris.empty()) continue;
        float strength = tree ? 0.58f : (bush ? 0.46f : 0.36f);
        // Penumbra radius in metres: a fraction of the model's scale so a small tree does not
        // get the same soft edge as a big one.
        float feather = tree ? 0.20f * std::max(0.6f, d.scale) : (bush ? 0.14f : 0.10f);
        // LOD: resolution depends on the model's size (a 6 m tree needs ~40 cells so the
        // crown tiers still read; a lamp post ~16).  The cache is per map, so a single
        // resolution is plenty.
        int res = tree ? 40 : 16;
        Renderer::ShadowMesh sm = Renderer::buildShadowSilhouette(tris.data(), int(tris.size() / 3),
                                                                 toSun, groundY + 0.035f, strength,
                                                                 feather, res);
        if (sm.pos.empty()) continue;
        DecoShadow& ds = decoShadows_[i];
        ds.mesh = std::move(sm);
        Vec3 mn(1e9f), mx(-1e9f);
        for (size_t v = 0; v + 2 < ds.mesh.pos.size(); v += 3) {
            Vec3 p(ds.mesh.pos[v], ds.mesh.pos[v + 1], ds.mesh.pos[v + 2]);
            mn = glm::min(mn, p); mx = glm::max(mx, p);
        }
        ds.center = (mn + mx) * 0.5f;
        ds.radius = glm::length(mx - mn) * 0.5f + 0.5f;
        ds.valid = true;
    }
}

bool World::traceSegment(const Vec3& a, const Vec3& b, Vec3& point, Vec3& normal, int& material, RigidBody** body) const {
    Vec3 dir = b - a;
    float len = glm::length(dir);
    if (len < 1e-6f) return false;
    dir /= len;
    bool hit = false;
    float best = len;

    // static AABBs (broadphase grid query: only the boxes the segment's bounds touch)
    if (g_physics) {
        const auto& geom = g_physics->staticGeometry();
        // Pad the query box slightly so grazing hits on a box face are never missed.
        AABB seg{glm::min(a, b) - Vec3(0.02f), glm::max(a, b) + Vec3(0.02f)};
        static thread_local std::vector<int> cand;
        g_physics->queryStatics(seg, cand);
        for (int si : cand) {
            const auto& sb = geom[size_t(si)];
            const auto& box = sb.box;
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
                // The static record carries the surface material; invisible boundary
                // walls report -1 so they leave no decals and make no impact sound.
                material = sb.boundary ? -1 : sb.material;
                if (body) *body = nullptr;
            }
        }
        // static triangle meshes (rotated boxes, props, decorative vehicles/boulders/trees)
        {
            Vec3 mhit, mnrm; int mmat = 0;
            if (g_physics->raycastStaticMeshes(a, dir, best, mhit, mnrm, mmat)) {
                float t = glm::dot(mhit - a, dir);
                if (t <= best) {
                    best = t; hit = true;
                    point = mhit; normal = mnrm;
                    material = mmat;
                    if (body) *body = nullptr;
                }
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
    // terrain heightfield: march the segment and bisect the crossing of the surface
    if (level_.terrain.present) {
        const Terrain& tr = level_.terrain;
        float t0 = 0.0f, t1 = best;
        auto hAt = [&](float tt) { Vec3 q = a + dir * tt; return q.y - tr.heightAt(q.x, q.z); };
        float step = std::max(0.25f, tr.cell * 0.5f);
        float prevT = t0, prevD = hAt(t0);
        if (prevD > 1e8f) prevD = 1e9f;   // outside terrain footprint
        for (float tt = t0 + step; tt <= t1 + step; tt += step) {
            float ct = std::min(tt, t1);
            float cd = hAt(ct);
            bool insidePrev = prevD < 1e8f && prevD >= 0.0f;
            bool insideCur = cd < 1e8f && cd < 0.0f;
            if (insidePrev && insideCur) {
                float lo = prevT, hi = ct;
                for (int k = 0; k < 18; ++k) {
                    float mid = (lo + hi) * 0.5f;
                    if (hAt(mid) > 0.0f) lo = mid; else hi = mid;
                }
                float ht = hi;
                if (ht < best) {
                    best = ht; hit = true;
                    point = a + dir * ht;
                    Vec3 hp = point;
                    normal = tr.normalAt(hp.x, hp.z);
                    material = 5;          // ground/dirt: dust + soil decals
                    if (body) *body = nullptr;
                }
                break;
            }
            prevT = ct; prevD = cd;
            if (ct >= t1 - 1e-4f) break;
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
    // The player's horizontal motion this step. A capsule that walks into a dynamic body
    // shoves it ALONG THIS DIRECTION; that is the whole point of the contact and it is
    // what keeps the barrel in front of the player instead of behind him.
    Vec3 moveDir(to.x - from.x, 0.0f, to.z - from.z);
    const float moveLen = glm::length(moveDir);
    // Iterative resolution: a capsule wedged into a corner needs a couple of passes before
    // every push-out stops overlapping anything.
    for (int iter = 0; iter < 4; ++iter) {
        bool any = false;
        AABB q{resolved - Vec3(radius + 0.1f, 0.0f, radius + 0.1f),
               resolved + Vec3(radius + 0.1f, height + 0.1f, radius + 0.1f)};
        std::vector<int> cand;
        g_physics->queryStatics(q, cand);
        for (int idx : cand) {
            Vec3 push;
            if (capsuleVsAABB(resolved, radius, height, g_physics->staticGeometry()[size_t(idx)].box, push)) {
                resolved += push;
                any = true; collided = true;
            }
        }
        // Static triangle meshes (rotated boxes, vehicle bodies, boulders, tree trunks, lamp
        // posts): the capsule is swept against the real triangles, not their bounding boxes.
        {
            Vec3 push;
            if (g_physics->capsuleVsMeshes(resolved, radius, height, push)) {
                resolved += push;
                any = true; collided = true;
            }
        }
        // Dynamic bodies (the proving-ground barrels, dropped weapons, crates): the player
        // is a solid capsule, so he must not walk THROUGH them - he pushes them and they
        // push him.  There was no player-vs-body code at all: the barrels were reachable by
        // a bullet (raycastBodies) but the player passed straight through, which is why the
        // barrels felt intangible.  The light body is shoved away, the capsule is pushed out
        // by the part of the overlap the body did not absorb (a heavy body acts as a wall,
        // a light one gives way and the player barely slows).
        for (auto& rb : g_physics->bodiesMut()) {
            if (!rb.dynamic) continue;
            if (!rb.collidesBodies) continue;
            // Cheap reject by the body's bounding sphere.
            Vec3 c = rb.com();
            float rad = rb.supportRadius();
            float dx = c.x - resolved.x, dz = c.z - resolved.z;
            if (dx * dx + dz * dz > (rad + radius) * (rad + radius)) continue;
            if (c.y + rad < resolved.y || c.y - rad > resolved.y + height) continue;
            AABB bb{c - rb.worldHalfExtents(), c + rb.worldHalfExtents()};
            Vec3 push;
            if (!capsuleVsAABB(resolved, radius, height, bb, push)) continue;
            const float pl = glm::length(push);
            if (pl <= 1e-5f) continue;
            Vec3 dir = push / pl;
            // Standing ON a dynamic body (the push points straight up): the player is
            // supported by its top face.  This used to fall through the horizontal-shove
            // path below, which pushed the barrel UP with the player's whole weight every
            // tick (a 12 kg barrel took off at 9 m/s) while the capsule was levitated by
            // the same correction and never registered the ground - the "flying with the
            // barrel" bug.  Now the capsule is simply set on top and the body is left
            // alone: the body rests on the floor, and the player can jump off it.
            if (dir.y > 0.6f) {
                resolved += push;
                any = true; collided = true;
                continue;
            }
            // Shove the body the way the player is walking (the contact is resolved every
            // frame, so walking into a barrel keeps feeding it momentum until it clears).
            // `push` is the capsule's push-OUT vector: it points from the body towards the
            // player, so the old "impulse along the push direction" drove the barrel BACK
            // INTO the walker - the barrel chased the player and shoved him backwards
            // ("отпор") instead of rolling away.  The body must be pushed along the
            // capsule -> body direction (the negated horizontal push-out), or better still
            // along the player's own movement direction when he is actually walking into it.
            // The impulse is applied at the centre of mass: a side contact must translate
            // the body, not spin it around the vertical axis, and carrying no vertical part
            // means walking into a barrel slides/rolls it instead of lofting it.
            if (rb.mass > 0.01f) {
                Vec3 away(-dir.x, 0.0f, -dir.z);           // capsule -> body, horizontal
                const float al = glm::length(away);
                if (al > 1e-5f) {
                    away /= al;
                    Vec3 shove = away;
                    if (moveLen > 1e-4f) {
                        const Vec3 md = moveDir / moveLen;
                        // Only when the player is closing in on the body: brushing past it
                        // sideways or backing away must not launch it.
                        if (glm::dot(md, away) > 0.05f) shove = md;
                    }
                    // The impulse is capped so a 12 kg barrel does not get launched by a walk:
                    // a heavy body only takes the share of the correction it can carry.
                    const float give = std::min(1.0f, 60.0f / std::max(1.0f, rb.mass));
                    if (moveLen > 1e-4f)
                        g_physics->applyImpulseAt(rb, shove * (pl * rb.mass * 0.55f * give), c);
                }
            }
            // The capsule keeps the remainder of the correction. How much it is pushed back
            // depends on who wins the mass contest: a 12 kg barrel barely slows the walker
            // (it is the barrel that should move, and its impulse above does that), while a
            // heavy body is a wall and takes almost the whole push-out.  The old formula
            // (9/mass) was inverted - it threw the player back off a light barrel and let
            // him sink into a heavy one.
            const float absorb = clampf(rb.mass / (rb.mass + 80.0f), 0.05f, 0.95f);
            resolved += push * absorb;
            // A sleeping body is solid too: walking into it wakes it instead of passing
            // through (it used to be skipped entirely, so a barrel that had gone to sleep
            // could be walked through while an awake one blocked).
            if (rb.sleeping) { rb.sleeping = false; rb.sleepTimer = 0.0f; }
            any = true; collided = true;
        }
        // Terrain: the capsule's feet may not sink below the ground. A steep slope pushes
        // the body out along the surface normal's horizontal part so it slides, not sticks.
        if (level_.terrain.present) {
            float g = level_.terrain.heightAt(resolved.x, resolved.z);
            if (g > -1e8f && resolved.y < g) {
                resolved.y = g;
                any = true; collided = true;
            }
        }
        if (!any) break;
    }
    return collided;
}

bool World::overlapsSolid(const Vec3& foot, float radius, float height) const {
    if (!g_physics) return false;
    AABB q{foot - Vec3(radius + 0.1f, 0.1f, radius + 0.1f), foot + Vec3(radius + 0.1f, height + 0.1f, radius + 0.1f)};
    std::vector<int> cand;
    g_physics->queryStatics(q, cand);
    for (int idx : cand) {
        Vec3 push;
        if (capsuleVsAABB(foot, radius, height, g_physics->staticGeometry()[size_t(idx)].box, push)) return true;
    }
    {
        Vec3 push;
        if (g_physics->capsuleVsMeshes(foot, radius, height, push)) return true;
    }
    return false;
}

bool World::floorBelow(const Vec3& foot, float radius, float maxDrop, float& floorY) const {
    if (!g_physics) return false;
    bool found = false;
    float best = -1e9f;
    AABB q{Vec3(foot.x - radius, foot.y - maxDrop, foot.z - radius), Vec3(foot.x + radius, foot.y + 0.05f, foot.z + radius)};
    std::vector<int> cand;
    g_physics->queryStatics(q, cand);
    for (int idx : cand) {
        const auto& b = g_physics->staticGeometry()[size_t(idx)].box;
        // Must overlap horizontally
        if (foot.x + radius <= b.min.x || foot.x - radius >= b.max.x) continue;
        if (foot.z + radius <= b.min.z || foot.z - radius >= b.max.z) continue;
        // Top must be at or below the foot (with a small tolerance for standing exactly on it)
        if (b.max.y > foot.y + 0.02f) continue;
        if (b.max.y < foot.y - maxDrop) continue;
        if (b.max.y > best) { best = b.max.y; found = true; }
    }
    // Static triangle meshes: a ray straight down from the foot finds a floor on a boulder,
    // a vehicle roof or a rotated box's top face.
    if (g_physics) {
        Vec3 mh, mn;
        int mmat = 0;
        if (g_physics->raycastStaticMeshes(Vec3(foot.x, foot.y + 0.05f, foot.z), Vec3(0, -1, 0),
                                           maxDrop + 0.05f, mh, mn, mmat) && mn.y > 0.45f) {
            if (mh.y <= foot.y + 0.06f && mh.y >= foot.y - maxDrop && mh.y > best) { best = mh.y; found = true; }
        }
    }
    // Terrain: on a slope the ground rises away from the foot centre, so only the height
    // directly under the capsule is a valid floor candidate (sampling a radius would reject
    // the uphill side and make steep slopes behave like air).
    if (level_.terrain.present) {
        float gh = level_.terrain.heightAt(foot.x, foot.z);
        if (gh > -1e8f && gh <= foot.y + 0.06f && gh >= foot.y - maxDrop && gh > best) {
            best = gh; found = true;
        }
    }
    if (found) floorY = best;
    return found;
}

bool World::floorBelowDynamic(const Vec3& foot, float radius, float maxDrop, float& floorY) const {
    if (!g_physics) return false;
    bool found = false;
    float best = -1e9f;
    for (const auto& rb : g_physics->bodies()) {
        if (!rb.dynamic || !rb.collidesBodies) continue;
        Vec3 c = rb.com();
        Vec3 he = rb.worldHalfExtents();
        float top = c.y + he.y;
        // The capsule must overlap the body's footprint and the top must sit at or below
        // the feet within the probe depth (a body taller than the feet is a wall, not a
        // floor, and was already handled by the horizontal push).
        if (top > foot.y + 0.02f || top < foot.y - maxDrop) continue;
        if (foot.x + radius <= c.x - he.x || foot.x - radius >= c.x + he.x) continue;
        if (foot.z + radius <= c.z - he.z || foot.z - radius >= c.z + he.z) continue;
        if (top > best) { best = top; found = true; }
    }
    if (found) floorY = best;
    return found;
}

bool World::grounded(const Vec3& foot, float radius, float height, float tol) const {
    (void)height;
    if (level_.terrain.present) {
        float g = level_.terrain.heightAt(foot.x, foot.z);
        if (g > -1e8f && std::abs(foot.y - g) <= tol + radius * 0.5f) return true;
    }
    if (!g_physics) return false;
    AABB q{Vec3(foot.x - radius, foot.y - tol - 0.05f, foot.z - radius), Vec3(foot.x + radius, foot.y + tol + 0.05f, foot.z + radius)};
    std::vector<int> cand;
    g_physics->queryStatics(q, cand);
    for (int idx : cand) {
        const auto& b = g_physics->staticGeometry()[size_t(idx)].box;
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
void World::unload() {
    // Drop the level and everything derived from it. The physics world keeps its dynamic
    // bodies separately (Game clears those first), so only the map statics are rebuilt on
    // the next load.
    mapName_.clear();
    level_ = Level{};
    if (g_physics) g_physics->clear();
}

void World::hitTarget(int idx) {
    if (idx >= 0 && idx < int(level_.targets.size())) level_.targets[idx].hit = true;
}
int World::targetsHit() const {
    int n = 0; for (auto& t : level_.targets) if (t.hit) ++n; return n;
}

} // namespace enc
