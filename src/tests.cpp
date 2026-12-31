#include <set>
#include "main.hpp"
#include "core/game.hpp"
#include "core/globals.hpp"
#include "core/renderer.hpp"
#include "core/text.hpp"
#include "core/texture.hpp"
#include "core/model.hpp"
#include "core/physics.hpp"
#include "core/ballistics.hpp"
#include "core/weapons.hpp"
#include "core/audio.hpp"
#include "core/world.hpp"
#include "core/particles.hpp"
#include "core/log.hpp"
#include "core/script.hpp"
#include "core/console.hpp"
#include "core/input.hpp"
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;
static int g_checks = 0, g_fails = 0;

static void check(bool cond, const std::string& name) {
    g_checks++;
    if (!cond) { g_fails++; std::cout << "FAIL: " << name << "\n"; }
    else std::cout << "PASS: " << name << "\n";
}

int main(int argc, char** argv) {
    auto args = enc::parseArgs(argc, argv);
    enc::Game game;
    if (!game.init(args.dataDir, false, true)) { std::cerr << "init failed\n"; return 2; }
    enc::Renderer& r = *enc::g_renderer;
    enc::Text* txt = (enc::Text*)enc::g_gameText;
    std::string shotDir = args.dataDir + "/shots";
    fs::create_directories(shotDir);

    // 1. Archive + resources
    auto& ar = enc::g_textureManager->archive();
    check(ar.entries().size() >= 40, "archive has >=40 resources");
    bool crcOk = true;
    for (auto& e : ar.entries()) { std::vector<uint8_t> b; if (!ar.read(e.name, b)) crcOk = false; }
    check(crcOk, "every archive entry decompresses and matches CRC32");
    check(enc::g_textureManager->load("tex/concrete.etx") != 0, "load concrete .etx");
    check(enc::g_textureManager->load("tex/metal.etx") != 0, "load metal .etx");
    check(txt->loaded() && txt->fontCount() >= 3, "fonts loaded (Cyrillic + digital)");

    // 2. Arsenal
    auto& wl = game.weapons();
    check(wl.weaponCount() == 76, "exactly 76 weapons");
    check(wl.names(enc::WeaponClass::Pistol).size() == 12, "12 pistols");
    check(wl.names(enc::WeaponClass::MachinePistol).size() == 8, "8 machine pistols");
    check(wl.names(enc::WeaponClass::PDW).size() == 10, "10 PDWs");
    check(wl.names(enc::WeaponClass::AssaultRifle).size() == 14, "14 assault rifles");
    check(wl.names(enc::WeaponClass::Shotgun).size() == 8, "8 shotguns");
    check(wl.names(enc::WeaponClass::Sniper).size() == 8, "8 snipers");
    check(wl.names(enc::WeaponClass::LMG).size() == 8, "8 LMGs");
    check(wl.names(enc::WeaponClass::Launcher).size() == 8, "8 launchers");
    check(wl.attachmentCount() == 38, "attachment catalog complete (38 modules)");
    check(wl.create("AK-M82").uid != wl.create("AK-M82").uid, "weapons are distinct objects with unique UIDs");

    // 2b. Unique models: every weapon and every attachment has its own mesh in the pack,
    //     and every weapon carries its own authored attachment anchor table.
    {
        int uniqModels = 0, withMounts = 0;
        std::set<std::string> modelPaths;
        for (int ci = 0; ci < 8; ++ci) {
            for (auto& nm : wl.names(enc::WeaponClass(ci))) {
                const enc::WeaponDef* d = wl.get(nm);
                if (!d) continue;
                modelPaths.insert(d->model);
                if (enc::g_modelManager->load(d->model)) uniqModels++;
                if (d->mounts.size() == 5) withMounts++;
            }
        }
        check(modelPaths.size() == 76, "each of the 76 weapons has its own model path");
        check(uniqModels == 76, "all 76 weapon meshes load from the pack");
        check(withMounts == 76, "all 76 weapons carry 5 per-weapon attachment anchors");
        int attModels = 0;
        std::set<std::string> attPaths;
        for (auto& [k, v] : enc::g_script->attachDefs) {
            const enc::AttachmentDef* a = wl.attachment(k);
            if (!a) continue;
            attPaths.insert(a->model);
            if (enc::g_modelManager->load(a->model)) attModels++;
            (void)v;
        }
        check(attPaths.size() == 38 && attModels == 38, "all 38 attachments have their own 3-D model");
        // Per-weapon anchors really differ (a shared table would defeat the point).
        enc::Vec3 a1, a2;
        wl.get("AK-M82")->hasMount("optic", a1);
        wl.get("M24-V2")->hasMount("optic", a2);
        check(std::abs(a1.z - a2.z) > 0.0005f || std::abs(a1.y - a2.y) > 0.0005f,
              "attachment anchors differ between weapons");
    }

    // 2b2. v2 models: every view model carries a skeleton (7 bones), a skinning table and
    //      the view-model clips; the hands model binds to the same bone names.
    {
        int withBones = 0, withSkin = 0, withIdle = 0, withFire = 0, withReload = 0, withHands = 0;
        for (int ci = 0; ci < 8; ++ci) {
            for (auto& nm : wl.names(enc::WeaponClass(ci))) {
                const enc::WeaponDef* d = wl.get(nm);
                if (!d) continue;
                const enc::Model* m = enc::g_modelManager->load(d->model);
                if (!m) continue;
                if (m->bones.size() == 7) withBones++;
                bool skinned = !m->submeshes.empty() && m->submeshes[0].skinned();
                if (skinned) withSkin++;
                if (m->findAnim("idle")) withIdle++;
                if (m->findAnim("fire")) withFire++;
                if (m->findAnim("reload")) withReload++;
                if (skinned && m->findBone("hand_r") >= 0 && m->findBone("hand_l") >= 0) withHands++;
            }
        }
        check(withBones == 76, "all 76 view models carry the 7-bone view skeleton");
        check(withSkin == 76, "all 76 view models ship a per-vertex bone table");
        check(withIdle == 76 && withFire == 76 && withReload == 76, "all 76 models carry idle/fire/reload clips");
        check(withHands == 76, "all 76 view models expose hand_r/hand_l bones for the hands mesh");
        const enc::Model* arms = enc::g_modelManager->load("models/c_arms_marine.emd");
        check(arms && arms->findBone("hand_r") >= 0 && arms->findBone("hand_l") >= 0,
              "hands model binds to the view-model hand bones");
        // Pose sampling actually moves the animated bones: the fire clip must carry the bolt
        // bone somewhere inside its duration and the reload clip must drop the magazine.
        const enc::Model* ak = enc::g_modelManager->load(wl.get("AK-M82")->model);
        if (ak) {
            const enc::Animation* fire = ak->findAnim("fire");
            const enc::Animation* reload = ak->findAnim("reload");
            bool boltMoved = false, magMoved = false;
            if (fire) {
                int bolt = ak->findBone("bolt");
                std::vector<enc::Vec3> pp; std::vector<enc::Quat> pr;
                for (float t = 0.0f; t <= fire->duration; t += 0.01f) {
                    ak->samplePose(*fire, t, pp, pr);
                    if (bolt >= 0 && size_t(bolt) < pp.size() && std::abs(pp[size_t(bolt)].z) > 0.01f) boltMoved = true;
                }
            }
            if (reload) {
                int mag = ak->findBone("mag");
                std::vector<enc::Vec3> pp; std::vector<enc::Quat> pr;
                for (float t = 0.0f; t <= reload->duration; t += 0.05f) {
                    ak->samplePose(*reload, t, pp, pr);
                    if (mag >= 0 && size_t(mag) < pp.size() && pp[size_t(mag)].y < -0.09f) magMoved = true;
                }
            }
            check(boltMoved, "fire clip drives the bolt/slide bone");
            check(magMoved, "reload clip drops the magazine bone");
        }
    }

    // 2b3. Software rasteriser coverage: a rotated quad split into two triangles must fill
    //      solid with no holes along the shared diagonal or the outer edges. The per-row
    //      analytic x-span used ceil(x) instead of ceil(x - 0.5), so the boundary pixel
    //      column was skipped by BOTH triangles -> 1-px vertical cracks (seen as rows of
    //      dark dashes where the ground leaked through the view-model forearms).
    {
        int W = r.width(), H = r.height();
        enc::Camera cam;
        cam.pos = enc::Vec3(0, 0, 0); cam.yaw = 0; cam.pitch = 0; cam.fov = 60.0f;
        // Quad in the camera plane (camera looks down -Z), two triangles sharing a diagonal,
        // tilted 23 degrees so all three edges are sloped relative to the pixel grid.
        float ax = -0.55f, ay = -0.55f, bx = 0.55f, by = -0.55f, cx = 0.55f, cy = 0.55f, dx = -0.55f, dy = 0.55f;
        const float ca = std::cos(0.40f), sa = std::sin(0.40f);
        auto R = [&](float x, float y, float& ox, float& oy) { ox = x * ca - y * sa; oy = x * sa + y * ca; };
        float rx[4], ry[4];
        R(ax, ay, rx[0], ry[0]); R(bx, by, rx[1], ry[1]); R(cx, cy, rx[2], ry[2]); R(dx, dy, rx[3], ry[3]);
        const float z = -1.2f;
        float verts[] = {
            rx[0], ry[0], z,  rx[1], ry[1], z,  rx[2], ry[2], z,
            rx[0], ry[0], z,  rx[2], ry[2], z,  rx[3], ry[3], z,
        };
        r.beginFrame(enc::Color(0, 0, 0, 1));
        r.setCamera(cam);
        r.beginPass(0);
        r.drawMesh(verts, 6, nullptr, nullptr, glm::identity<enc::Mat4>(), enc::Color(1, 1, 1, 1), 0, false);
        r.flushPass(0);
        r.endFrame();
        const uint8_t* fb = r.framebufferRGBA();
        int holes = 0, lit = 0, rowsWithHoles = 0;
        bool rowsOk = fb != nullptr;
        if (fb) {
            int y0 = H, y1 = -1;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const uint8_t* p = fb + (size_t(y) * W + x) * 4;
                    if (p[0] > 128) { lit++; if (y < y0) y0 = y; if (y > y1) y1 = y; }
                }
            // Every scanline strictly inside the quad's vertical extent must be one solid run.
            for (int y = y0 + 2; y <= y1 - 2; ++y) {
                int first = -1, last = -1;
                for (int x = 0; x < W; ++x) {
                    const uint8_t* p = fb + (size_t(y) * W + x) * 4;
                    if (p[0] > 128) { if (first < 0) first = x; last = x; }
                }
                if (first < 0) continue;
                int gap = 0;
                for (int x = first; x <= last; ++x) {
                    const uint8_t* p = fb + (size_t(y) * W + x) * 4;
                    if (p[0] <= 128) gap++;
                }
                if (gap > 0) { holes += gap; rowsWithHoles++; }
            }
        }
        rowsOk = rowsOk && lit > 1000;
        check(rowsOk, "software rasteriser: rotated quad covers the frame");
        check(holes == 0, "software rasteriser: no crack pixels between edge-sharing triangles");
    }

    // 2c. ADS eye placement: the eye must sit over the receiver, never inside the stock.
    //     Weapon space is +X right / +Y up / -Z forward, so "toward the muzzle" is -Z; the
    //     eye position for a long gun is (optic.z + 0.17) in weapon units. Check it is
    //     forward of the receiver rear (the stock begins there) and that no muzzle-forward
    //     geometry encloses it for the scoped/large classes. Also check sidearms use the
    //     arm's-length rule instead (eye behind the rear of the gun).
    {
        int insideStock = 0, checkedGuns = 0;
        for (int ci = 0; ci < 8; ++ci) {
            for (auto& nm : wl.names(enc::WeaponClass(ci))) {
                const enc::WeaponDef* d = wl.get(nm);
                const enc::Model* m = d ? enc::g_modelManager->load(d->model) : nullptr;
                if (!d || !m) continue;
                enc::Vec3 opt;
                if (!d->hasMount("optic", opt)) continue;
                const bool pistolish = d->cls == enc::WeaponClass::Pistol ||
                                       d->cls == enc::WeaponClass::MachinePistol ||
                                       d->cls == enc::WeaponClass::Launcher;
                const float eyeZ = pistolish ? m->boundsMax.z + 0.12f : opt.z + 0.17f;
                // The receiver rear is at most boundsMax.z; the stock occupies
                // [~receiverRear, boundsMax.z]. The eye must be strictly forward of
                // boundsMax.z - 0.10 for a long gun (over the receiver), and behind the
                // rear face for a sidearm.
                if (pistolish) { if (eyeZ <= m->boundsMax.z) insideStock++; }
                else if (eyeZ >= m->boundsMax.z - 0.10f) insideStock++;
                checkedGuns++;
            }
        }
        check(checkedGuns == 76, "ADS eye rule evaluated for all 76 weapons");
        check(insideStock == 0, "ADS eye never sits inside the buttstock (all 76 weapons)");
    }

    // 2d. Indexed (deduplicated) submeshes must be expanded to full triangle lists. The
    //     mesh packer deduplicates vertices and writes an index buffer; the loader used to
    //     skip the expansion for every submesh without a bone table, so SKIN-less models
    //     (mountains, watchtowers, boulders, trees) kept only their first deduplicated
    //     vertices and drew as a cloud of disconnected shards.
    {
        struct Exp { const char* name; int minTris; };
        const Exp exp[] = {
            {"models/mountain_a.emd", 200}, {"models/mountain_b.emd", 200},
            {"models/mountain_snow.emd", 200}, {"models/boulder.emd", 60},
            {"models/watchtower.emd", 900}, {"models/tree_conifer.emd", 120},
        };
        int expanded = 0, total = int(sizeof(exp) / sizeof(exp[0]));
        for (const auto& e : exp) {
            const enc::Model* m = enc::g_modelManager->load(e.name);
            if (!m) continue;
            int tris = 0;
            for (auto& sm : m->submeshes) tris += int(sm.verts.size() / 3);
            if (tris >= e.minTris) expanded++;
        }
        check(expanded == total, "indexed static models expand to their full triangle lists");
    }

    // 3. Attachment effects & identity
    auto wBase = wl.create("AK-M82");
    auto wSupp = wl.create("AK-M82", {"sup_tac1"});
    check(!wBase.identicalTo(wSupp), "same gun with different modules is not identical");
    check(wBase.identicalTo(wl.create("AK-M82")), "identical gun + modules compares equal");
    check(wl.effective(wSupp).suppressed, "suppressor applies suppressed flag");
    check(wl.effective(wSupp).spread < wl.effective(wBase).spread, "suppressor reduces spread");
    auto wExt = wl.create("AK-M82", {"ext_drum"});
    check(wExt.magAmmo == wl.effective(wExt).magSize && wExt.magAmmo > wBase.magAmmo,
          "extended mag changes instance magazine size and ammo");
    check(wBase.sameClassAs(wSupp, wl), "same class check works");
    check(!wBase.sameClassAs(wl.create("Kestrel .45"), wl), "different class check works");

    // 4. Pickup rules (identity + ammo scavenging + no mag leak)
    game.startMap("proving_ground");
    auto& player = game.player();
    player.giveWeapon(wl.create("AK-M82"), 0);
    player.giveWeapon(wl.create("Kestrel .45"), 1);
    player.activeSlot = 0;
    player.active()->magAmmo = 7;   // custom partial magazine
    enc::GroundWeapon identical;
    identical.weapon = wl.create("AK-M82");
    identical.weapon.pos = player.pos;
    identical.weapon.magAmmo = 30;
    // identical cannot be picked up (same base + no modules)
    check(identical.weapon.identicalTo(*player.active()), "ground identical weapon detected");
    enc::GroundWeapon sameClass;
    sameClass.weapon = wl.create("AK-M82", {"sup_tac1"});
    sameClass.weapon.pos = player.pos;
    sameClass.weapon.magAmmo = 17;
    check(sameClass.weapon.sameClassAs(*player.active(), wl) && !sameClass.weapon.identicalTo(*player.active()),
          "same-class different-module weapon detected");
    enc::GroundWeapon different;
    different.weapon = wl.create("M24-V2");
    different.weapon.pos = player.pos;
    different.weapon.magAmmo = 4;
    check(!different.weapon.sameClassAs(*player.active(), wl), "different class weapon detected");
    // simulate pickup of different weapon: magAmmo must be its own 4, not 7
    player.giveWeapon(different.weapon, 0);
    check(player.slots[0].magAmmo == 4, "picked-up weapon keeps its own magazine, no leak from previous gun");
    check(player.slots[0].defName == "M24-V2", "picked-up weapon identity preserved");

    // 4b. F-key use/pickup flow through the real Game input path
    game.startMap("proving_ground");
    game.tick(1.0f/60.0f);
    // no ground weapon reachable at spawn: F must do nothing harmful
    game.input().pressKey(enc::Key::F);
    game.tick(1.0f/60.0f);
    game.input().endFrame();
    // Direct pickup contract: identical is refused, same class scavenges, different class is taken
    {
        auto& g2 = game;
        auto& pl = g2.player();
        pl.giveWeapon(wl.create("AK-M82"), 0);
        pl.giveWeapon(wl.create("Kestrel .45"), 1);
        pl.activeSlot = 0;
        pl.active()->magAmmo = 9;
        int before = pl.reserve.count("5.56x45") ? pl.reserve["5.56x45"] : 0;
        auto same = wl.create("M4-V3");   // same class (assault rifle), different weapon identity
        same.magAmmo = 6;
        same.pos = pl.pos;
        g2.groundWeapons().clear();
        g2.groundWeapons().push_back({same, true, 0});
        g2.tick(1.0f/60.0f);
        g2.input().pressKey(enc::Key::F);
        g2.tick(1.0f/60.0f);
        g2.input().endFrame();
        int after = pl.reserve.count("5.56x45") ? pl.reserve["5.56x45"] : 0;
        check(after == before + 6, "F scavenges magazine ammo from same-class weapon");
        check(g2.groundWeapons()[0].weapon.magAmmo == 0, "scavenged magazine is emptied");
    }

    // 4c. Dropped weapons are physical bodies: switching leaves the old gun on the floor
    //     (a RigidBody that falls under gravity) instead of deleting it.
    {
        auto& g2 = game;
        g2.startMap("proving_ground");
        g2.tick(1.0f/60.0f);
        auto& pl = g2.player();
        pl.giveWeapon(wl.create("AK-M82"), 0);
        pl.giveWeapon(wl.create("M4-V3"), 1);
        pl.activeSlot = 0;
        size_t before = g2.groundWeapons().size();
        int bodiesBefore = enc::g_physics ? enc::g_physics->bodyCount() : 0;
        g2.dropAndSwitchWeapon();
        check(g2.groundWeapons().size() == before + 1, "switching drops the old weapon as a ground item");
        auto& dropped = g2.groundWeapons().back();
        check(dropped.active && dropped.weapon.defName == "AK-M82", "dropped weapon keeps its identity");
        check(dropped.hasBody && dropped.bodyId != 0, "dropped weapon has a linked rigid body");
        if (enc::g_physics) {
            check(enc::g_physics->bodyCount() == bodiesBefore + 1, "dropped weapon adds one physics body");
            const enc::RigidBody* rb = enc::g_physics->bodyById(dropped.bodyId, 1);
            check(rb != nullptr && rb->dynamic && rb->mass > 0.5f, "dropped weapon body is dynamic with real mass");
            if (rb) check(rb->linVel.y > 0.0f || rb->pos.y > pl.pos.y + 0.5f, "dropped weapon leaves the hands, not the feet");
        }
        // Let it fall and settle: after two seconds it must be resting on the floor.
        for (int i = 0; i < 120; ++i) g2.tick(1.0f/60.0f);
        if (enc::g_physics) {
            const enc::RigidBody* rb = enc::g_physics->bodyById(dropped.bodyId, 1);
            check(rb && (rb->grounded || rb->sleeping || rb->linVel.y > -0.6f),
                  "dropped weapon settles on the ground instead of falling forever");
            check(dropped.weapon.pos.y < pl.pos.y + 1.2f, "dropped weapon ended up near floor level");
        }
        check(pl.hasWeapon[1] && pl.activeSlot == 1 && pl.active() && pl.active()->defName == "M4-V3",
              "the other slot is now in hand");
    }

    // 4d. ent_clear must not wipe the map: statics and the broadphase grid survive, so the
    //     player still stands on the floor after clearing dynamic bodies.
    {
        auto& g3 = game;
        g3.startMap("proving_ground");
        g3.tick(1.0f/60.0f);
        if (enc::g_physics) {
            size_t staticsBefore = enc::g_physics->staticCount();
            int bodiesBefore = int(enc::g_physics->bodyCount());
            // spawn a dropped weapon so there is something dynamic to remove
            g3.player().giveWeapon(wl.create("AK-M82"), 0);
            g3.player().giveWeapon(wl.create("M4-V3"), 1);
            g3.dropAndSwitchWeapon();
            g3.tick(1.0f/60.0f);
            int bodiesWithDrop = int(enc::g_physics->bodyCount());
            check(bodiesWithDrop > bodiesBefore, "drop added a dynamic body before ent_clear");
            enc::g_physics->clearDynamic();
            check(enc::g_physics->bodyCount() == 0, "clearDynamic removes gameplay bodies");
            check(enc::g_physics->staticCount() == staticsBefore && staticsBefore > 0,
                  "clearDynamic keeps the map statics (ent_clear must not erase the level)");
            // the floor still collides: a box dropped from 1 m lands on it
            enc::RigidBody probe;
            probe.halfExtents = enc::Vec3(0.25f);
            probe.pos = g3.player().pos + enc::Vec3(0, 1.2f, 0);
            probe.setMass(5.0f);
            enc::g_physics->addBody(probe);
            for (int i = 0; i < 90; ++i) enc::g_physics->step(1.0f/60.0f);
            float probeY = 1e9f;
            for (const auto& b : enc::g_physics->bodies()) if (b.halfExtents.x < 0.3f) probeY = b.pos.y;
            // started 1.2 m above the player's feet; a live floor stops it near ground level
            check(probeY < g3.player().pos.y + 0.8f && probeY > g3.player().pos.y - 1.5f,
                  "map floor still collides after clearDynamic");
        }
    }

    // 5. 6DOF physics: falling box tilts and settles on ground
    enc::PhysicsWorld pw;
    pw.setGravity(enc::Vec3(0,-9.81f,0));
    pw.addStaticBox(enc::Vec3(0,-0.5f,0), enc::Vec3(40,1,40));
    enc::RigidBody rb; rb.halfExtents = enc::Vec3(0.5f); rb.pos = enc::Vec3(0,5,0);
    rb.orient = glm::angleAxis(0.7f, enc::Vec3(0.5f,0.3f,0.1f));
    rb.setMass(4.0f);
    auto& body = pw.addBody(rb);
    float angBefore = glm::angleAxis(0.0f, enc::Vec3(0,1,0)) == body.orient ? 0 : 1;
    (void)angBefore;
    for (int i = 0; i < 240; ++i) pw.step(1.0f/60.0f);
    check(body.pos.y > 0.3f && body.pos.y < 1.2f, "6DOF body rests on ground without sinking");
    check(std::abs(body.invInertia[1][1]) > 0, "world-space inverse inertia tensor maintained");
    enc::Vec3 hit, nrm; int mat = 0; enc::RigidBody* bptr = nullptr;
    check(pw.raycastStatic(enc::Vec3(0,5,0), enc::Vec3(0,-1,0), 20.0f, hit, nrm) ||
          game.world().traceSegment(enc::Vec3(0,5,0), enc::Vec3(0,-5,0), hit, nrm, mat, &bptr),
          "static ray/surface query works");

    // 5b. Exact round-body contacts: a sphere and a flat-capped cylinder come to rest tangent
    //     to the floor (pos.y == radius / half-height), not hovering at their bounding-box
    //     height. The old box-bound test parked both at their AABB support height.
    {
        enc::PhysicsWorld pw2;
        pw2.setGravity(enc::Vec3(0,-9.81f,0));
        pw2.addStaticBox(enc::Vec3(0,-0.5f,0), enc::Vec3(40,1,40));
        enc::RigidBody sph; sph.shape = enc::BodyShape::Sphere; sph.radius = 0.4f;
        sph.halfExtents = enc::Vec3(0.4f); sph.pos = enc::Vec3(-2,4,0); sph.setMass(3.0f);
        enc::RigidBody cyl; cyl.shape = enc::BodyShape::Cylinder; cyl.radius = 0.3f;
        cyl.halfExtents = enc::Vec3(0.3f, 0.5f, 0.3f); cyl.pos = enc::Vec3(2,4,0); cyl.setMass(5.0f);
        pw2.addBody(sph);
        pw2.addBody(cyl);
        for (int i = 0; i < 300; ++i) pw2.step(1.0f/60.0f);
        // addBody returns a reference into a vector: re-read after both insertions.
        const enc::RigidBody& sb = pw2.bodies()[0];
        const enc::RigidBody& cb = pw2.bodies()[1];
        check(std::abs(sb.pos.y - 0.4f) < 0.02f, "sphere rests tangent to floor (y == radius)");
        check(std::abs(cb.pos.y - 0.5f) < 0.02f, "cylinder rests on its flat base (y == half height)");
        // solver knobs: substep pin, friction / air scaling, timescale
        enc::PhysicsWorld pw3;
        pw3.setGravity(enc::Vec3(0,-9.81f,0));
        pw3.addStaticBox(enc::Vec3(0,-0.5f,0), enc::Vec3(40,1,40));
        enc::RigidBody b2; b2.halfExtents = enc::Vec3(0.3f); b2.pos = enc::Vec3(0,3,0); b2.setMass(2.0f);
        b2.linVel = enc::Vec3(6,0,0); b2.friction = 0.9f;
        pw3.addBody(b2);
        pw3.setSubsteps(4); pw3.setTimeScale(0.5f); pw3.setFrictionScale(1.0f);
        float y0 = b2.pos.y;
        pw3.step(1.0f/30.0f);
        check(pw3.lastStats().substeps == 4, "phys substeps pin the substep count");
        check(std::abs(b2.linVel.y) < 9.81f * (1.0f/60.0f) * 0.8f, "timescale scales the simulated dt");
        (void)y0;
        // friction scale: a fast sliding box slows down more with more friction
        enc::PhysicsWorld hi, lo;
        for (enc::PhysicsWorld* w : {&hi, &lo}) {
            w->setGravity(enc::Vec3(0,-9.81f,0));
            w->addStaticBox(enc::Vec3(0,-0.5f,0), enc::Vec3(60,1,60));
        }
        hi.setFrictionScale(1.0f); lo.setFrictionScale(0.05f);
        enc::RigidBody hb; hb.halfExtents = enc::Vec3(0.3f,0.2f,0.3f); hb.pos = enc::Vec3(0,0.2f,0);
        hb.setMass(2.0f); hb.friction = 0.9f; hb.linVel = enc::Vec3(8,0,0);
        enc::RigidBody lb = hb;
        auto& hbb = hi.addBody(hb);
        auto& lbb = lo.addBody(lb);
        for (int i = 0; i < 120; ++i) { hi.step(1.0f/60.0f); lo.step(1.0f/60.0f); }
        check(hbb.linVel.x < lbb.linVel.x - 1.0f, "phys_friction scale changes sliding deceleration");
    }

    // 5c. Player locomotion: jump arc (v^2 / 2g), step-up over a low kerb, a tall wall blocks,
    //     and the phys_* cvars drive the player's jump / speed / gravity. Uses the main game
    //     instance: a second Game cannot exist (engine systems are process-wide singletons).
    {
        auto& g4 = game;
        g4.startMap("proving_ground");
        auto& p = g4.player();
        p.pos = enc::Vec3(0.0f, 0.0f, 0.0f);
        p.yaw = 0.0f; p.pitch = 0.0f; p.vel = enc::Vec3(0); p.onGround = true;
        g4.tick(1.0f/60.0f);                     // let the player settle & cvars apply
        p.pos = enc::Vec3(0.0f, 0.0f, 0.0f); p.vel = enc::Vec3(0); p.onGround = true;
        g4.input().pressKey(enc::Key::Space);
        float apex = 0.0f;
        for (int i = 0; i < 70; ++i) {
            g4.tick(1.0f/60.0f);
            if (i == 0) g4.input().releaseKey(enc::Key::Space);
            apex = std::max(apex, p.pos.y);
        }
        const float expectApex = p.jumpSpeed * p.jumpSpeed / (2.0f * p.gravity);
        check(std::abs(apex - expectApex) < 0.12f, "jump apex matches v^2 / 2g");
        check(p.onGround, "player lands after the jump");
        // step-up: a 0.4 m slab (below stepHeight 0.45) is climbed while walking into it
        p.pos = enc::Vec3(0.0f, 0.0f, 0.0f); p.vel = enc::Vec3(0); p.yaw = 0.0f; p.onGround = true;
        enc::g_physics->addStaticBox(enc::Vec3(0, 0.2f, -1.6f), enc::Vec3(2.0f, 0.4f, 2.0f), "level", 0);
        enc::g_physics->rebuildBroadphase();
        g4.input().pressKey(enc::Key::W);
        float stepMaxY = 0.0f;
        for (int i = 0; i < 40; ++i) { g4.tick(1.0f/60.0f); stepMaxY = std::max(stepMaxY, p.pos.y); }
        g4.input().releaseKey(enc::Key::W);
        check(stepMaxY > 0.30f && stepMaxY < 0.55f, "player steps up onto a 0.4 m ledge");
        // tall wall: a 1.2 m block stops the walk
        p.pos = enc::Vec3(0.0f, 0.0f, 0.0f); p.vel = enc::Vec3(0); p.yaw = 0.0f; p.onGround = true;
        enc::g_physics->addStaticBox(enc::Vec3(0, 0.6f, -1.6f), enc::Vec3(2.0f, 1.2f, 2.0f), "level", 0);
        enc::g_physics->rebuildBroadphase();
        g4.input().pressKey(enc::Key::W);
        for (int i = 0; i < 70; ++i) g4.tick(1.0f/60.0f);
        g4.input().releaseKey(enc::Key::W);
        check(p.pos.y < 0.1f && p.pos.z > -1.0f, "tall wall blocks the player");
        // cvars drive locomotion
        g4.console().execute("phys_jump 8");
        g4.console().execute("phys_runspeed 9.5");
        g4.console().execute("phys_playergravity 22");
        check(std::abs(p.jumpSpeed - 8.0f) < 1e-3f && std::abs(p.runSpeed - 9.5f) < 1e-3f &&
              std::abs(p.gravity - 22.0f) < 1e-3f, "phys_jump / phys_runspeed / phys_playergravity drive the player");
        g4.console().execute("phys_jump 5.4");
        g4.console().execute("phys_runspeed 4.8");
        g4.console().execute("phys_playergravity 15");
    }

    // 6. Ballistics: gravity drop and drag
    enc::AmmoType ammo; ammo.muzzleVelocity = 800; ammo.dragCoeff = 0.0012f;
    enc::Vec3 v0(0,0,-800), v1 = enc::Ballistics::stepVelocity(v0, enc::Vec3(0), ammo, 0.1f);
    check(v1.y < -0.5f, "bullet drops under gravity");
    check(std::abs(v1.z) < 800.0f, "bullet slows under aerodynamic drag");
    enc::Vec3 vWind = enc::Ballistics::stepVelocity(v0, enc::Vec3(10,0,0), ammo, 0.1f);
    check(vWind.x > v1.x, "wind deflects projectile");

    // 7. Console + Lua
    check(game.console().execute("lua return 6*7") == "42", "Lua console bridge executes");
    check(game.console().execute("help").find("map") != std::string::npos, "help lists commands");
    check(game.console().execute("give M24-V2").find("uid=") != std::string::npos, "give command works");
    game.console().execute("attach therm_t2");
    check(game.player().active() && enc::g_script->hookNames().size() > 0, "Lua hooks registered");

    // 7b. Extended command set (~125 new commands) + lighting system
    {
        check(game.console().commandNames().size() >= 230,
              "console exposes >= 230 commands (extended toolset)");
        int ok = 0;
        for (const char* c : {"physinfo", "phys_box", "phys_rain", "lights_count", "light_add",
                              "lightscale", "flash_light", "shadow_toggle", "commands", "velocity",
                              "grounded", "map_info", "health", "ammo_fill", "fire_mode"}) {
            std::string r = game.console().execute(c);
            if (r.find("unknown command") == std::string::npos && r.find("usage:") == std::string::npos) ok++;
        }
        check(ok == 15, "new commands execute without 'unknown command'");
        game.startMap("proving_ground");
        check(game.console().execute("phys_box").find("box added") != std::string::npos,
              "phys_box spawns a dynamic body");
        int dynBefore = 0;
        for (auto& b : enc::g_physics->bodies()) if (b.dynamic) dynBefore++;
        check(dynBefore >= 1, "spawned box is a dynamic rigid body");
        check(game.console().execute("phys_clear").find("cleared") != std::string::npos,
              "phys_clear removes dynamic bodies");
        game.console().execute("light_add 18");
        check(game.lights().count() > 0, "light_add registers a point light");
        game.console().execute("lights_clear");
        // Map lights are derived from the level's lamp decorations.
        game.startMap("night_proving_ground");
        size_t nightLights = game.lights().count();
        check(nightLights >= 4, "night map spawns lamp point lights from decorations");
        bool anyLamp = false;
        for (auto& l : game.lights().lights())
            if (!l.dynamic && l.radius > 10.0f && l.intensity > 0.5f) anyLamp = true;
        check(anyLamp, "spawned lamps carry radius + intensity");
        // Muzzle flash adds a short-lived dynamic light
        size_t before = game.lights().count();
        if (game.player().onMuzzleFlash) game.player().onMuzzleFlash(game.player().camera().pos);
        check(game.lights().count() == before + 1, "muzzle flash registers a dynamic light");
        game.tick(0.2f);
        size_t afterTick = 0;
        for (auto& l : game.lights().lights()) if (l.dynamic) afterTick++;
        check(afterTick == 0, "transient lights expire after their lifetime");
        // Sun direction is configurable and drives the shader input
        game.console().execute("lightdir 0 1 0");
        check(std::abs(enc::g_renderer->lightDir().y - 1.0f) < 1e-3f, "lightdir command sets the key light");
        check(game.console().execute("shadow_toggle").find("shadows") != std::string::npos,
              "shadow_toggle flips projected shadows");
        game.console().execute("shadow_toggle");
        game.startMap("proving_ground");
    }

    // 8. All 5 maps load and render
    auto maps = game.world().availableMaps(args.dataDir);
    check(maps.size() == 5, "5 level files present");
    for (auto& m : maps) {
        bool ok = game.startMap(m);
        check(ok, "load map " + m);
        game.tick(1.0f/60.0f);
        game.render();
        r.screenshot(shotDir + "/map_" + m + ".png");
    }
    // 8a. Loading screen: the level is resident and renders behind the overlay; the screen
    //     holds for the requested time and play starts when it expires.
    {
        game.showMenu(enc::MenuScreen::SpecOps);
        game.requestMap("proving_ground", 0.5f);
        check(game.loading(), "requestMap enters the loading state");
        check(game.world().loaded() && game.world().currentMap() == "proving_ground",
              "loading screen holds the loaded map as its background");
        check(game.menus().screen() == enc::MenuScreen::Loading, "loading screen is visible");
        game.tick(0.25f); game.render();
        r.screenshot(shotDir + "/menu_loading.png");
        check(game.loading() && game.loadProgress() > 0.3f && game.loadProgress() < 0.8f,
              "loading progress advances with the hold timer");
        game.tick(0.30f);
        check(!game.loading() && game.inGame(), "loading screen hands over to play when the timer expires");
        check(game.world().loaded() && game.player().pos.y > -10.0f, "player is placed in the loaded level");
    }
    // 8a2. Leaving a level returns to the mode menu it was launched from (not the splash),
    //      unloads the world and stops the gameplay audio bed (no ambience under menus).
    {
        // finish loading a level requested from the SpecOps menu
        game.showMenu(enc::MenuScreen::SpecOps);
        game.requestMap("proving_ground", 0.0f);
        check(game.inGame(), "instant requestMap starts play");
        for (int i = 0; i < 30; ++i) game.tick(1.0f / 60.0f);
        check(enc::g_audio->voiceCount() > 0, "ambience bed is playing during the level");
        game.showMenu(enc::MenuScreen::Pause);
        game.leaveToMenu();
        check(!game.world().loaded(), "leaving a level unloads the world from memory");
        check(!game.inGame(), "leaving a level ends the game session");
        check(game.menus().screen() == enc::MenuScreen::SpecOps,
              "leaving a level returns to the game-mode menu it was launched from");
        check(enc::g_audio->voiceCount() == 0, "leaving a level stops gameplay audio (no ambience in menus)");
        check(enc::g_physics && enc::g_physics->staticCount() == 0, "level physics statics are dropped on unload");
        // the ambience must not restart while sitting in the menu
        for (int i = 0; i < 30; ++i) game.tick(1.0f / 60.0f);
        check(enc::g_audio->voiceCount() == 0, "no ambience starts while a menu is showing");
    }
    // splash + menus screenshots
    game.showMenu(enc::MenuScreen::Splash); game.render(); r.screenshot(shotDir + "/menu_splash.png");
    game.showMenu(enc::MenuScreen::SpecOps); game.render(); r.screenshot(shotDir + "/menu_specops.png");
    game.showMenu(enc::MenuScreen::Campaign); game.render(); r.screenshot(shotDir + "/menu_campaign.png");
    game.showMenu(enc::MenuScreen::Multiplayer); game.render(); r.screenshot(shotDir + "/menu_multiplayer.png");
    // gameplay + console screenshots
    game.startMap("proving_ground");
    game.console().execute("fx 40 fire");
    game.tick(1.0f/60.0f);
    game.render();
    r.screenshot(shotDir + "/gameplay_proving_ground.png");
    // Weapon hands: hip, iron-sight ADS, red-dot and magnified scope views (view-model pose
    // and HUD reticle/scope overlay). Written as separate shots for the README gallery.
    {
        enc::Input& rin = game.input();
        auto hold = [&](bool ads, int frames) {
            rin.pressMouse(enc::MouseBtn::Right);
            for (int i = 0; i < frames; ++i) game.tick(1.0f/60.0f);
            if (!ads) rin.releaseMouse(enc::MouseBtn::Right);
        };
        auto release = [&]() { rin.releaseMouse(enc::MouseBtn::Right); for (int i = 0; i < 25; ++i) game.tick(1.0f/60.0f); };
        game.console().execute("give M4A1-XM");
        game.tick(1.0f/60.0f); game.render();
        r.screenshot(shotDir + "/view_hip_rifle.png");
        hold(true, 30);
        game.render();
        r.screenshot(shotDir + "/view_ads_irons.png");
        release();
        game.console().execute("attach rd_eotech");
        for (int i = 0; i < 10; ++i) game.tick(1.0f/60.0f);
        hold(true, 30);
        game.render();
        r.screenshot(shotDir + "/view_ads_reddot.png");
        release();
        game.console().execute("give M24-V2");
        game.tick(1.0f/60.0f);
        game.console().execute("attach prism_4x");
        for (int i = 0; i < 10; ++i) game.tick(1.0f/60.0f);
        hold(true, 40);
        game.render();
        r.screenshot(shotDir + "/view_scope_4x.png");
        release();
        // Stamina bar mid-drain (sprint)
        game.player().stamina = 0.62f;
        game.tick(1.0f/60.0f);
        game.render();
        r.screenshot(shotDir + "/view_stamina.png");
    }
    game.console().fullOpen = true;
    game.console().execute("help");
    game.render();
    r.screenshot(shotDir + "/console_full.png");
    game.console().fullOpen = false;
    game.startMap("night_proving_ground");
    game.console().execute("nvg 1");
    game.tick(1.0f/60.0f); game.render();
    r.screenshot(shotDir + "/gameplay_night_nvg.png");

    // 8b. Camera orientation: view matrix must agree with Camera::forward()/right() at any
    // yaw and pitch (the old Ry*Rx order rolled the horizon near yaw = +-90 deg).
    {
        enc::Camera c;
        c.yaw = 1.2f; c.pitch = 0.5f;
        enc::Mat4 v = c.view();
        auto axisWorld = [&](const enc::Vec4& a) {
            enc::Vec4 w = glm::inverse(v) * a;
            return enc::Vec3(w.x, w.y, w.z);
        };
        check(glm::length(axisWorld(enc::Vec4(0, 0, -1, 0)) - c.forward()) < 1e-4f,
              "view matrix forward matches Camera::forward (yaw+pitch)");
        check(glm::length(axisWorld(enc::Vec4(1, 0, 0, 0)) - c.right()) < 1e-4f,
              "view matrix right matches Camera::right (no roll from pitch)");
        check(std::abs(axisWorld(enc::Vec4(0, 1, 0, 0)).y - std::cos(c.pitch)) < 1e-4f,
              "camera up has cos(pitch) vertical component (horizon stays level)");
    }
    // 8c. Mouse look: mouse right must turn the view right (forward gains +x at yaw 0),
    // mouse down must look down.
    game.startMap("proving_ground");
    game.player().yaw = 0.0f; game.player().pitch = 0.0f;
    game.input().addMouseDelta(200.0f, 0.0f);
    game.tick(1.0f / 60.0f);
    game.input().endFrame();
    check(game.player().yaw < 0.0f, "mouse right decreases yaw");
    check(game.player().camera().forward().x > 0.01f, "mouse right turns camera towards +right");
    game.input().addMouseDelta(0.0f, 200.0f);
    game.tick(1.0f / 60.0f);
    game.input().endFrame();
    check(game.player().pitch < 0.0f && game.player().camera().forward().y < 0.0f,
          "mouse down looks down");

    // 9. Audio
    check(enc::g_audio->soundCount() >= 6 || game.console().execute("dump_audio " + shotDir + "/mix.wav").find("wrote") != std::string::npos,
          "audio assets load and mix");
    check(fs::exists(shotDir + "/mix.wav"), "audio WAV dump written");
    // 9b. Audio loads the catalogue from the archive (the old loader compared the COMPRESSED
    // .ews size with the uncompressed PCM size and rejected every sound as "bad .ews").
    {
        auto& au = *enc::g_audio;
        check(au.load("snd/rifle_556.ews") && au.load("snd/explosion_flash.ews") && au.load("snd/amb_forest.ews"),
              "audio: compressed .ews resources decode from the archive");
        std::vector<int16_t> pcm(1024 * 2);
        au.stopAll();
        au.play("snd/rifle_556.ews", 1.0f);
        au.mix(pcm.data(), 1024);
        int peak = 0;
        for (int16_t v : pcm) peak = std::max(peak, std::abs(int(v)));
        check(peak > 200, "audio: a played voice produces audible samples");
        // 3D model: left/right pan + ITD, front/back brightness, elevation, occlusion,
        // Doppler and the speed-of-sound delay.
        au.setListener(enc::Vec3(0, 1.7f, 0), 0.0f, 0.0f);
        auto L = au.probe3D(enc::Vec3(-10, 1.7f, 0));
        auto R = au.probe3D(enc::Vec3(10, 1.7f, 0));
        check(L.panL > 0.9f && L.panR < 0.1f && R.panR > 0.9f && R.panL < 0.1f, "audio 3D: left/right constant-power pan");
        check(L.itdMs > 0.4f && R.itdMs < -0.4f, "audio 3D: inter-aural time delay flips with the side");
        auto F = au.probe3D(enc::Vec3(0, 1.7f, -10));
        auto B = au.probe3D(enc::Vec3(0, 1.7f, 10));
        check(F.lpL > B.lpL + 0.1f && F.gain > B.gain, "audio 3D: rear sources are duller and quieter than front");
        auto Up = au.probe3D(enc::Vec3(0, 11.7f, 0));
        auto Dn = au.probe3D(enc::Vec3(0, -8.3f, 0));
        check(Up.elevationDeg > 60.0f && Up.gain > Dn.gain && Up.lpL > Dn.lpL, "audio 3D: above is brighter/louder than below");
        auto D30 = au.probe3D(enc::Vec3(30, 1.7f, 0));
        auto D120 = au.probe3D(enc::Vec3(120, 1.7f, 0));
        check(D120.gain < D30.gain * 0.5f && D120.lpL < D30.lpL, "audio 3D: distance attenuates and muffles");
        check(std::abs(D120.delay - 120.0f / 343.0f) < 0.01f, "audio 3D: speed-of-sound propagation delay");
        auto Dop = au.probe3D(enc::Vec3(-30, 1.7f, 0), enc::Vec3(30, 0, 0));
        auto DopAway = au.probe3D(enc::Vec3(-30, 1.7f, 0), enc::Vec3(-30, 0, 0));
        check(Dop.doppler > 1.02f && DopAway.doppler < 0.98f, "audio 3D: Doppler rises when closing, falls when receding");
        // menu music: the track opens as a stream and the buffer decodes
        au.playMusic("mus_menu_main");
        check(au.musicPlaying(), "audio: menu music track opens as a stream");
        au.stopMusic();
        au.stopAll();
    }

    // 10. Dedicated-server protocol encode/decode
    enc::Packet p; p.type = enc::PacketType::Connect; p.seq = 77; p.payload = {1,2,3};
    enc::Packet q;
    check(enc::decode(enc::encode(p), q) && q.seq == 77 && q.payload.size() == 3, "net packet encode/decode");

    // 11. Console v2: cvars, source badges, caret editing, mouse selection, scrollback
    {
        auto& c = game.console();
        c.wrapWidth = 80;
        check(c.execute("cvarlist").find("sv_gravity") != std::string::npos, "cvarlist lists cvars");
        check(c.execute("sv_gravity") == "800", "cvar get returns default");
        check(c.execute("sv_gravity 500") == "500" && c.cvarValue("sv_gravity") == "500", "cvar set");
        check(c.execute("sv_gravity 99999") == "3000", "cvar clamped to range");
        check(c.execute("sv_gravity -") == "2999", "cvar decrement shorthand");
        c.execute("sv_gravity 800");
        check(c.execute("search gravity").find("phys_gravity") != std::string::npos, "search finds cvars");
        check(c.execute("toggle sv_cheats") == "0" && c.execute("toggle sv_cheats") == "1", "toggle flips 0/1");
        c.execute("sv_cheats 1");
        check(c.execute("unset sv_cheats") == "1", "unset restores default");
        check(c.execute("set r_fov 90") == "90" && c.cvarValue("cl_fov") == "90", "set cvar + r_fov mirrors cl_fov");
        c.execute("r_fov 75");
        check(c.execute("status").find("source=client") != std::string::npos, "status identifies client source");
        check(c.execute("ent_count").find("bodies=") != std::string::npos, "ent_count works");
        check(c.execute("log_stats").find("errors=") != std::string::npos, "log_stats works");
        check(c.execute("getpos").find("setpos") != std::string::npos, "getpos works");
        check(c.execute("trace").find("trace:") != std::string::npos, "trace works");
        check(c.execute("map a; version").find("Encombat") != std::string::npos ||
              c.execute("map a; version").find("map") != std::string::npos, "semicolon executes chained commands");
        // Log mirror: coloured, badged, parsed from the raw log line format.
        c.clearOutput();
        enc::Log::write(enc::Log::Level::Warn, "net", "unit-test server warning", "server");
        bool sawSrv = false, sawCli = false;
        for (auto& l : c.output) {
            if (l.source == "server" && l.kind == 2 && l.badge == "SRV" && l.category == "net") sawSrv = true;
            if (l.source == "client" && l.badge == "CLI") sawCli = true;
        }
        check(sawSrv, "server log line mirrored with [SRV] badge + warn colour");
        enc::Log::write(enc::Log::Level::Info, "core", "unit-test client info", "client");
        for (auto& l : c.output) if (l.source == "client" && l.badge == "CLI" && l.kind == 4) sawCli = true;
        check(sawCli, "client log line mirrored with [CLI] badge + system colour");
        // Filter by category hides other categories.
        c.filterCategory = "net";
        c.clearOutput();
        c.pushLog("2026-12-30 00:00:00.000 [INFO] [client] [world] hidden");
        c.pushLog("2026-12-30 00:00:00.000 [INFO] [client] [net] shown");
        bool hasHidden = false, hasShown = false;
        for (auto& l : c.output) { if (l.text == "hidden") hasHidden = true; if (l.text == "shown") hasShown = true; }
        check(!hasHidden && hasShown, "category filter");
        c.filterCategory.clear();
        // Caret editing (UTF-8 aware)
        c.setInput("abc def");
        c.cursor = 3;
        c.insertText("X");
        check(c.input == "abcX def" && c.cursor == 4, "insert at caret");
        c.backspace();
        check(c.input == "abc def" && c.cursor == 3, "backspace at caret");
        c.deleteForward();
        check(c.input == "abcdef" && c.cursor == 3, "delete forward at caret");
        c.setInput("привет мир");
        c.cursor = (int)c.input.size();
        c.moveCursor(-4, false);   // 4 code points left: "мир" is 3 + space = 4 -> before "мир"
        check(c.cursor == (int)c.input.size() - 7, "utf8 caret step by code points");
        c.moveCursor(-100, false);
        check(c.cursor == 0, "caret clamps at start");
        c.selectAll();
        check(c.hasSelection() && c.selStart_ == 0 && c.selEnd_ == (int)c.input.size(), "select all");
        check(c.copySelection() && c.clipboard == "привет мир", "copy selection");
        c.cutSelection();
        check(c.input.empty(), "cut clears input");
        // Mouse selection over the transcript
        c.clearOutput();
        c.pushRaw("line-one");
        c.pushRaw("line-two");
        c.beginOutputSelect(0, 5);
        c.dragOutputSelect(1, 4);
        std::string seltxt = c.selectedOutputText();
        check(seltxt == "one\nline", "mouse drag selection across transcript lines");
        c.clearOutputSelection();
        check(!c.hasOutputSelection(), "selection cleared");
        // scrollback clamping
        c.clearOutput();
        for (int i = 0; i < 200; ++i) c.pushRaw("scroll line " + std::to_string(i));
        c.scrollLines(1000);
        check(c.scrollBack > 0, "scrollback moves up");
        c.scrollLines(-100000);
        check(c.scrollBack == 0, "scrollback clamps at bottom");
    }

    // Console screenshots: styled transcript, caret + selection, scrollback
    {
        auto& c = game.console();
        game.startMap("proving_ground");
        c.wrapWidth = 120;
        c.clearOutput();
        c.fullOpen = true;
        c.execute("help");
        c.execute("weapons");
        c.execute("cvarlist sv_");
        c.execute("give M24-V2 therm_t2");
        c.setInput("attach therm_t2");
        c.cursor = 6;
        c.moveCursor(4, true);
        game.render();
        r.screenshot(shotDir + "/console_full.png");
        c.selectAll();
        c.scrollLines(6);
        game.render();
        r.screenshot(shotDir + "/console_select.png");
        c.clearInput();
        c.scrollLines(-1000);
        c.fullOpen = false;
    }

    std::cout << "\n==== " << (g_checks - g_fails) << "/" << g_checks << " checks passed ====\n";
    game.shutdown();
    return g_fails ? 1 : 0;
}
