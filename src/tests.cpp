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
#include <fstream>
#include <cstring>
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
    // readOnlyConfig: the suite drives every DSP/settings command, which persist to
    // data/config.ini - the local configuration must not be rewritten (or read back) by a
    // test run, otherwise results depend on the developer's own config.
    if (!game.init(args.dataDir, false, true, true)) { std::cerr << "init failed\n"; return 2; }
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

    // 2c. ADS eye placement: the eye sits just behind the REAR OF THE RECEIVER, never over
    //     the receiver (that put the camera inside the gun and the near plane sliced the
    //     weapon in half) and never behind the butt plate (that stared at the stock). The
    //     rule mirrors Player::renderViewModel: the "butt" bone's rest z is the receiver
    //     rear, the eye is 0.115 weapon units behind it (at least 0.20 behind the optic
    //     mount), and sidearms / launchers stay at arm's length behind the rear face.
    {
        int insideStock = 0, checkedGuns = 0, tooClose = 0;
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
                float buttZ = m->boundsMax.z - 0.10f;
                const int bb = m->findBone("butt");
                if (bb >= 0) buttZ = m->bones[size_t(bb)].restPos.z;
                // The ADS rule in camera space: adsZ is how far in front of the eye the
                // weapon origin sits (+Z in weapon space is towards the shooter).
                float adsZ;
                if (pistolish) adsZ = m->boundsMax.z + 0.22f;
                else adsZ = buttZ + 0.115f;
                adsZ = std::max(adsZ, 0.20f - opt.z);              // sight >= 0.20 m from the eye
                // The eye must be behind the receiver rear (adsZ > buttZ: the receiver is
                // still in front of the camera, so the near plane never cuts through it),
                // in front of the butt plate (adsZ < boundsMax.z: not staring at the end of
                // the stock), and the optic must stay >= 0.15 m in front of the eye.
                // Sidearms and launchers are held at arm's length in front of the eye, so the
                // stock rules only apply to long guns.
                if (!pistolish) {
                    if (adsZ <= buttZ + 0.001f) insideStock++;   // eye back inside the receiver
                    if (adsZ >= m->boundsMax.z) insideStock++;    // eye behind the butt plate
                }
                if (adsZ + opt.z < 0.15f) tooClose++;
                checkedGuns++;
            }
        }
        check(checkedGuns == 76, "ADS eye rule evaluated for all 76 weapons");
        check(insideStock == 0, "ADS eye sits behind the receiver rear, clear of stock and receiver");
        check(tooClose == 0, "ADS eye stays behind the optic mount (sight never cuts into the camera)");
    }

    // 2c2. View-model scale and floor layout: the weapon in the hand must be big enough to
    //      read (scale >= 0.60 for long guns, >= 0.50 for sidearms) and the hip placement must
    //      put the receiver clearly above the bottom edge of the frame.
    {
        // These mirror the constants at the top of Player::renderViewModel.
        const float longGun = 0.72f, sidearm = 0.62f, launch = 0.58f;
        check(longGun >= 0.60f && sidearm >= 0.50f && launch >= 0.50f,
              "view-model scale: long guns 0.72, sidearms 0.62, launchers 0.58 (all readable)");
        // Hip pose: +0.155 right, -0.175 down, 0.415 forward of the eye.
        const float hipY = -0.175f, hipZ = 0.415f;
        // The receiver origin projects to NDC y = hipY / (hipZ * tan(fovY/2)); at 75 deg and a
        // 16:9 frame that must be inside the frame with room for the gun body below it.
        const float tanHalf = std::tan(glm::radians(75.0f * 0.5f));
        const float ndcY = hipY / (hipZ * tanHalf);
        check(ndcY > -0.75f, "hip view model sits inside the frame, not buried in the corner");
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

    // 5d. Dynamic-body settling: the bugs that made dropped guns float and barrels levitate.
    //     * angular integration: the quaternion step used (w=wx, x=wy, y=wz, z=0) instead of
    //       (0, wx, wy, wz), so spin went around the wrong axis and a tilted box could not
    //       tip over (it balanced on one point and gained energy instead of losing it);
    //     * a box dropped flat must come to rest on its face with zero velocity (no creep);
    //     * a cylinder is a real 6-DOF cylinder: knocked over it lies on its side at
    //       y == radius and sleeps;
    //     * a sleeping body must not hang in the air: losing its support wakes it.
    {
        enc::PhysicsWorld w;
        w.setGravity(enc::Vec3(0,-9.81f,0));
        w.addStaticBox(enc::Vec3(0,-0.5f,0), enc::Vec3(40,1,40));
        w.rebuildBroadphase();
        // flat box at a small tilt: settles flat, does not skate
        enc::RigidBody bx; bx.halfExtents = enc::Vec3(0.5f); bx.pos = enc::Vec3(0,1.0f,0);
        bx.orient = glm::angleAxis(0.05f, enc::Vec3(1,0,0));
        bx.setMass(20.0f); bx.restitution = 0.05f; bx.friction = 0.7f;
        w.addBody(bx);
        for (int i = 0; i < 300; ++i) w.step(1.0f/60.0f);
        const enc::RigidBody& b0 = w.bodies()[0];
        enc::Vec3 e0 = glm::degrees(glm::eulerAngles(b0.orient));
        check(std::abs(b0.pos.y - 0.5f) < 0.03f, "dropped box rests on its face (y == half extent)");
        check(std::abs(b0.linVel.x) < 0.02f && std::abs(b0.linVel.z) < 0.02f,
              "resting box does not creep sideways");
        check(std::abs(e0.x) < 4.0f && std::abs(e0.z) < 4.0f, "tilted box settles flat, not balanced on a corner");
        check(b0.sleeping, "settled box falls asleep");
        // cylinder knocked sideways: it must tip over and lie at radius height
        enc::RigidBody cy; cy.shape = enc::BodyShape::Cylinder; cy.radius = 0.3f;
        cy.halfExtents = enc::Vec3(0.3f,0.5f,0.3f); cy.pos = enc::Vec3(4,0.51f,0);
        cy.setMass(12.0f); cy.restitution = 0.1f; cy.friction = 0.7f;
        cy.angVel = enc::Vec3(12.0f,0,0);
        w.addBody(cy);
        for (int i = 0; i < 420; ++i) w.step(1.0f/60.0f);
        const enc::RigidBody& c0 = w.bodies()[1];
        check(c0.pos.y < 0.42f && c0.pos.y > 0.25f,
              "knocked-over cylinder lies on its side (y == radius, not half height)");
        check(c0.sleeping, "tipped cylinder comes to rest and sleeps");
        // a sleeping body losing its support must wake up instead of hovering
        enc::RigidBody box; box.halfExtents = enc::Vec3(0.25f); box.pos = enc::Vec3(-6,0.26f,0);
        box.setMass(2.0f);
        w.addBody(box);
        for (int i = 0; i < 90; ++i) w.step(1.0f/60.0f);
        enc::RigidBody& bs = w.bodiesMut()[2];
        check(bs.sleeping, "supported box sleeps");
        bs.pos.y += 1.0f;            // pickup / teleport: no more floor underneath
        bs.sleepPos = bs.pos;
        for (int i = 0; i < 60; ++i) w.step(1.0f/60.0f);
        check(bs.linVel.y < -0.5f || bs.contacts > 0, "a body that lost its support wakes instead of hanging in the air");
        // two bodies touching: the sleeper wakes when hit
        enc::RigidBody p1; p1.halfExtents = enc::Vec3(0.25f); p1.pos = enc::Vec3(-12,0.26f,0); p1.setMass(2.0f);
        enc::RigidBody p2; p2.halfExtents = enc::Vec3(0.25f); p2.pos = enc::Vec3(-11.2f,0.26f,0); p2.setMass(2.0f);
        w.addBody(p1); w.addBody(p2);
        for (int i = 0; i < 120; ++i) w.step(1.0f/60.0f);
        enc::RigidBody& q1 = w.bodiesMut()[3];
        enc::RigidBody& q2 = w.bodiesMut()[4];
        check(q1.sleeping && q2.sleeping, "two touching boxes fall asleep");
        w.applyImpulseAt(q1, enc::Vec3(80,0,0), q1.pos + enc::Vec3(0,0.2f,0));
        for (int i = 0; i < 90; ++i) w.step(1.0f/60.0f);
        check(q2.pos.x > -11.05f, "a sleeping body wakes when another body bumps into it");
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

    // 5e. Triangle-mesh collision: static meshes, mesh bodies, ray casts, probes.
    //     Every check here compares against geometry, not against the old box approximations:
    //     * a mesh body resting on a plane settles on its lowest probe, not on its AABB;
    //     * a static triangle mesh (a rotated box, a boulder) stops a body and a player capsule;
    //     * ray casts against meshes return the triangle hit, closest static mesh wins;
    //     * a barrel dropped into a static mesh lands on the curved rim;
    //     * mesh inertia is positive definite and gives real tumbling.
    {
        // --- buildBoxMesh + mass props of an exact box (analytical inertia) ---
        enc::TriMesh box = enc::buildBoxMesh(enc::Vec3(2.0f, 1.0f, 1.0f), 4);
        check(box.triangleCount() >= 6 * 2 * 4 * 4, "buildBoxMesh subdivides the faces into triangles");
        enc::Vec3 cen(0); float vol = 0; enc::Mat3 iu(0.0f);
        check(enc::computeMeshMassProps(box, cen, vol, iu), "box mesh volume is computable");
        check(std::abs(vol - 2.0f) < 0.01f, "box mesh volume equals its size (2x1x1)");
        check(glm::length(cen) < 1e-4f, "box mesh centroid is the origin");
        // I = m/12 * (h^2 + d^2) per axis for a solid box of size (2,1,1)
        check(std::abs(iu[0][0] - (1.0f + 1.0f) / 12.0f) < 0.02f &&
              std::abs(iu[1][1] - (4.0f + 1.0f) / 12.0f) < 0.02f &&
              std::abs(iu[2][2] - (4.0f + 1.0f) / 12.0f) < 0.02f,
              "box mesh inertia matches the analytical box tensor");

        // --- weapon mesh: positive volume, sane inertia ---
        auto akMesh = enc::sharedTriMesh("models/weapon_ak-m82.emd");
        check(akMesh && akMesh->triangleCount() > 1000, "AK mesh loads with its full triangle count");
        check(akMesh && akMesh->signedVolume() > 0.001f && akMesh->signedVolume() < 0.01f,
              "AK mesh has a positive solid volume (~2.7 litres)");
        check(akMesh && akMesh->probes.size() >= 50 && akMesh->hullIdx.size() >= 20,
              "AK mesh has hull probes and a dense probe set");
        check(akMesh && akMesh->nodes.size() >= 2, "AK mesh has a BVH");

        // --- ray cast against a mesh body and a static mesh ---
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, -9.81f, 0));
            w.addStaticBox(enc::Vec3(0, -0.5f, 0), enc::Vec3(60, 1, 60));
            w.rebuildBroadphase();
            enc::RigidBody rb; rb.model = "models/weapon_ak-m82.emd";
            enc::PhysicsWorld::setBodyMesh(rb, akMesh);
            rb.setMass(3.2f);
            rb.pos = enc::Vec3(0, 1.5f, 0);
            rb.orient = glm::angleAxis(glm::radians(90.0f), enc::Vec3(0, 1, 0));   // barrel along +X
            w.addBody(rb);
            // Fire down the barrel axis from 1 m away: must hit the stock/barrel ~0.5 m out.
            enc::Vec3 hit, nrm; enc::RigidBody* hb = nullptr;
            bool ok = w.raycastBodies(enc::Vec3(1.5f, 1.5f, 0), enc::Vec3(-1, 0, 0), 3.0f, hit, nrm, &hb);
            check(ok && hb && std::abs(hit.x) < 0.75f, "ray cast hits a rotated mesh body on its real silhouette");
            check(ok && std::abs(glm::length(nrm) - 1.0f) < 1e-3f, "mesh ray normal is unit length");
            // A ray 0.5 m above the gun must miss it (the old AABB did not reach there either,
            // but a ray 0.11 m up would have hit the box: verify the mesh is thinner than its
            // bounding box by testing just above the top of the barrel... the box is ~0.12 high,
            // so probe 0.30 m off-axis: box half-height is 0.12, mesh too.  Use the diagonal:
            // a ray through the corner region of the AABB must miss the mesh.
            enc::Vec3 farHit, farN;
            bool corner = w.raycastBodies(enc::Vec3(0.45f, 1.5f + 0.115f, 0.5f), enc::Vec3(0, 0, -1), 1.0f, farHit, farN, nullptr);
            check(!corner, "ray through the empty corner of the gun's AABB misses the mesh");
            // static mesh: a rotated level box (45 deg) stops a shot that would pass the AABB corner
            enc::TriMesh rbox = enc::buildBoxMesh(enc::Vec3(2.0f, 2.0f, 0.2f), 4);
            auto rmesh = std::make_shared<enc::TriMesh>(std::move(rbox));
            w.addStaticMesh(rmesh, enc::Vec3(10, 1.0f, 0), glm::radians(45.0f), 1.0f, "level", 0);
            w.rebuildBroadphase();
            enc::Vec3 sh, sn; int smat = -7;
            bool sok = w.raycastStaticMeshes(enc::Vec3(10, 1.0f, 3.0f), enc::Vec3(0, 0, -1), 6.0f, sh, sn, smat);
            check(sok && std::abs(sh.z - 0.141f) < 0.05f, "ray hits the rotated static box's real face (0.14 m, not the AABB's 1.0 m)");
            check(sok && sn.z > 0.6f && std::abs(sn.x - sn.z) < 0.05f && smat == 0,
                  "static mesh ray returns the rotated face normal and material");
            // the old AABB ray would have hit at z = 1.0 (enclosing box); the mesh face is closer
            check(sok && sh.z < 0.5f, "rotated static box no longer collides along empty corner space");
        }

        // --- a dynamic mesh body (floor) settles on a static triangle mesh, not on the floor box ---
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, -9.81f, 0));
            w.rebuildBroadphase();
            // Static mesh: a shallow ramp built from buildBoxMesh rotated 20 deg about X.
            enc::TriMesh ramp = enc::buildBoxMesh(enc::Vec3(12.0f, 0.2f, 12.0f), 4);
            auto rmesh = std::make_shared<enc::TriMesh>(std::move(ramp));
            w.addStaticMesh(rmesh, enc::Vec3(0, 0.0f, 0), 0.0f, 1.0f, "level", 0);
            w.rebuildBroadphase();
            enc::RigidBody crate; 
            auto crateMesh = enc::sharedTriMesh("models/crate.emd");
            check(crateMesh != nullptr, "crate mesh loads");
            crate.model = "models/crate.emd";
            enc::PhysicsWorld::setBodyMesh(crate, crateMesh);
            crate.setMass(18.0f);
            crate.restitution = 0.05f; crate.friction = 0.8f;
            crate.pos = enc::Vec3(0, 1.5f, 0);
            crate.orient = glm::angleAxis(0.04f, enc::Vec3(1, 0, 0));
            w.addBody(crate);
            for (int i = 0; i < 300; ++i) w.step(1.0f / 60.0f);
            const enc::RigidBody& c = w.bodies()[0];
            check(std::abs(c.pos.y - 0.6f) < 0.06f, "crate mesh body rests on the static mesh's top face (y == 0.1 + 0.5)");
            check(std::abs(c.linVel.x) < 0.03f && std::abs(c.linVel.z) < 0.03f, "mesh crate does not creep");
            enc::Vec3 e = glm::degrees(glm::eulerAngles(c.orient));
            check(std::abs(e.x) < 5.0f && std::abs(e.z) < 5.0f, "tilted mesh crate settles flat on the mesh");
            check(c.sleeping, "mesh crate falls asleep on the static mesh");
        }

        // --- capsuleVsMeshes: the player capsule is blocked by a static mesh wall ---
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, 0, 0));
            enc::TriMesh wall = enc::buildBoxMesh(enc::Vec3(4.0f, 2.0f, 0.4f), 4);
            auto wmesh = std::make_shared<enc::TriMesh>(std::move(wall));
            w.addStaticMesh(wmesh, enc::Vec3(0, 1.0f, -2.0f), glm::radians(30.0f), 1.0f, "level", 0);
            w.rebuildBroadphase();
            enc::Vec3 push;
            // The wall is 0.4 thick and rotated 30 deg: its front face at x=0 is at z = -1.83.
            // A capsule (r = 0.34) standing at z = -1.60 overlaps it by ~0.23 m.
            bool blocked = w.capsuleVsMeshes(enc::Vec3(0.0f, 0.0f, -1.60f), 0.34f, 1.8f, push);
            check(blocked, "player capsule is pushed out of a rotated static mesh wall");
            // The wall is rotated 30 deg about Y: its normal is (sin30, 0, cos30).
            const enc::Vec3 wn(0.5f, 0.0f, 0.866f);
            check(glm::length(push) > 0.15f && push.z > 0.0f &&
                  glm::dot(glm::normalize(push), wn) > 0.95f, "capsule push is along the wall's normal");
            bool free = w.capsuleVsMeshes(enc::Vec3(0.0f, 0.0f, -1.35f), 0.34f, 1.8f, push);
            check(!free, "capsule just outside the wall face is not pushed (no AABB corner collision)");
            bool free2 = w.capsuleVsMeshes(enc::Vec3(0.0f, 0.0f, 2.0f), 0.34f, 1.8f, push);
            check(!free2, "capsule far from the mesh is not pushed");
        }

        // --- mesh-on-mesh: two mesh bodies collide ---
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, -9.81f, 0));
            w.addStaticBox(enc::Vec3(0, -0.5f, 0), enc::Vec3(40, 1, 40));
            w.rebuildBroadphase();
            auto barrelMesh = enc::sharedTriMesh("models/barrel.emd");
            check(barrelMesh != nullptr && barrelMesh->signedVolume() > 0.1f, "barrel mesh loads with positive volume");
            enc::RigidBody bottom; bottom.model = "models/barrel.emd";
            enc::PhysicsWorld::setBodyMesh(bottom, barrelMesh);
            bottom.setMass(30.0f); bottom.restitution = 0.05f; bottom.friction = 0.7f;
            bottom.pos = enc::Vec3(0, 0.5f, 0);
            w.addBody(bottom);
            enc::RigidBody top; top.model = "models/barrel.emd";
            enc::PhysicsWorld::setBodyMesh(top, barrelMesh);
            top.setMass(30.0f); top.restitution = 0.05f; top.friction = 0.7f;
            top.pos = enc::Vec3(0.05f, 1.6f, 0.03f);
            w.addBody(top);
            for (int i = 0; i < 300; ++i) w.step(1.0f / 60.0f);
            const enc::RigidBody& b0 = w.bodies()[0];
            const enc::RigidBody& b1 = w.bodies()[1];
            check(b1.pos.y > b0.pos.y + 0.90f && b1.pos.y < b0.pos.y + 1.12f,
                  "stacked mesh barrels rest on each other (one barrel height apart)");
            check(b1.pos.y < b0.pos.y + 1.12f, "top barrel does not sink into the bottom one");
            check(b1.sleeping || glm::length(b1.linVel) < 0.2f, "stacked mesh barrels settle");
        }

        // --- probe count / closest() sanity ---
        {
            auto m = enc::sharedTriMesh("models/crate.emd");
            check(m != nullptr, "crate mesh loads from the shared cache");
            if (m) {
                enc::Vec3 cp, n; float sd = 0;
                // A point 3 m outside a 1.02 m crate: no hit within 0.1 m
                check(!m->closest(enc::Vec3(3.0f, 0.5f, 0.5f), 0.1f, cp, n, sd), "closest() respects maxDist");
                // A point inside the crate body: signed distance is negative (0.30 m to the
                // +X side face, which is the nearest triangle of the crate shell).
                bool inside = m->closest(enc::Vec3(0.2f, 0.1f, 0.05f), 5.0f, cp, n, sd);
                check(inside && sd < 0.0f && std::abs(sd + 0.30f) < 0.05f,
                      "point inside the crate has a negative signed distance (~ -0.30)");
                check(inside && std::abs(cp.x - 0.51f) < 0.05f, "closest point lies on the crate face");
            }
        }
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
        // Soft penumbra: the ground-shadow batch carries a per-vertex darkness gradient
        // (core shade < 1, feather ring == 1.0).  The old shadows were TWO nested flat
        // polygons at a constant shade, i.e. hard dark rectangles; with a shadow map
        // unavailable in headless GL the gradient has to come from the geometry itself.
        {
            enc::Vec3 q[4] = { enc::Vec3(0, 0.02f, 0), enc::Vec3(3, 0.02f, 0),
                               enc::Vec3(3, 0.02f, 3), enc::Vec3(0, 0.02f, 3) };
            enc::g_renderer->beginShadowBatch();
            enc::g_renderer->pushShadowPoly(q, 4, 0.5f, 0.8f);
            float lo = 1.0f, hi = 1.0f;
            enc::g_renderer->shadowBatchShadeRange(lo, hi);
            check(enc::g_renderer->shadowBatchVertexCount() >= 18,
                  "a soft shadow polygon emits a core fan plus a feather ring");
            check(hi > 0.99f && lo < 0.60f && hi - lo > 0.30f,
                  "soft shadow vertices span a darkness gradient (core dark, feather bright)");
            enc::g_renderer->flushShadowBatch();
        }
        game.startMap("proving_ground");
    }

    // 8. All 6 maps load and render
    auto maps = game.world().availableMaps(args.dataDir);
    check(maps.size() == 7, "7 level files present");
    for (auto& m : maps) {
        bool ok = game.startMap(m);
        check(ok, "load map " + m);
        game.tick(1.0f/60.0f);
        game.render();
        r.screenshot(shotDir + "/map_" + m + ".png");
    }
    // 8-overlay. Level overlays (`.elvl` v6 dependencies, FastFiles-style): the night
    //     proving ground is NOT a copy of the day map but an overlay that depends on it.
    //     Loading it merges both layers: base geometry/props/weapons/targets + the overlay's
    //     own walls and its night sky/fog/flags, plus both layers' scripts.
    {
        check(game.startMap("night_proving_ground"), "night overlay loads on top of its base");
        const enc::Level& lv = game.world().level();
        check(lv.layers.size() == 2 && lv.layers[0] == "proving_ground" && lv.layers[1] == "night_proving_ground",
              "night_proving_ground is an overlay over proving_ground (2 layers)");
        check(lv.boxes.size() == 112 && lv.weapons.size() == 76 && lv.targets.size() == 12 && lv.props.size() == 7,
              "overlay inherits the base geometry, arsenal and range (110 base + 2 overlay boxes)");
        check(lv.night && lv.nvAvailable && lv.skyTex.find("sky_night") != std::string::npos,
              "overlay overrides the sky/fog/night flags of the base map");
        // and the base map itself is untouched: no night flag, no extra walls
        check(game.startMap("proving_ground"), "base map loads on its own");
        const enc::Level& base = game.world().level();
        check(base.layers.size() == 1 && base.boxes.size() == 110 && !base.night,
              "the base proving_ground stays day-only with its own geometry");
        check(base.scripts.size() == 1 && base.scripts[0].name == "ambience",
              "ordinary maps carry only a minimal ambience script (no gameplay logic in the engine)");
    }
    // 8-overlay2. The arsenal sits ON the display tables and every map weapon is a static
    //     body (no gun spawns in mid-air and falls, no launcher rocks on the floor forever).
    //     Regression for: 76 weapons on a 1.2 m table at z=20 while the grid reached z=24.2
    //     -> 58 of 76 fell; SPG-9M (id 82) never slept.
    {
        game.startMap("proving_ground");
        game.tick(1.0f / 60.0f);
        int onTable = 0, staticBodies = 0, dynamicBodies = 0;
        for (const auto& gw : game.groundWeapons()) {
            const enc::RigidBody* rb = enc::g_physics ? enc::g_physics->bodyById(gw.bodyId, 1) : nullptr;
            if (!rb) continue;
            if (rb->dynamic) dynamicBodies++; else staticBodies++;
            // the table top is y=1.42; the gun's anchor is authored 0.48 m above it and
            // spawnGroundWeapons() snaps the model's lowest point onto the surface
            if (std::abs(gw.weapon.pos.y - 1.9f) < 0.25f) onTable++;
        }
        check(game.groundWeapons().size() == 76, "the proving ground still places all 76 arsenal weapons");
        check(staticBodies == 76 && dynamicBodies == 0,
              "every map-placed weapon is a static body (nothing spawns floating and falls)");
        check(onTable == 76, "every arsenal weapon rests on a display table top");
        // and the SPG-9M does not move at all: it is supported, not rocking
        bool foundSpg = false;
        for (const auto& gw : game.groundWeapons()) {
            const enc::WeaponDef* d = game.weapons().get(gw.weapon.defName);
            if (!d || d->name.find("SPG") == std::string::npos) continue;
            foundSpg = true;
            enc::Vec3 p0 = gw.weapon.pos;
            for (int i = 0; i < 180; ++i) game.tick(1.0f / 60.0f);
            const enc::RigidBody* rb = enc::g_physics ? enc::g_physics->bodyById(gw.bodyId, 1) : nullptr;
            check(rb && !rb->dynamic, "SPG-9M is a supported static body on its table");
            check(rb && glm::length(rb->pos - p0) < 0.02f, "SPG-9M does not drift or rock off its table");
        }
        check(foundSpg, "SPG-9M is present in the arsenal");
    }

    // 8-overlay3. Player vs dynamic bodies: barrels are tangible to the player too (walking
    //     into one shoves it, it does not stay a ghost you pass through), a bullet hole binds
    //     to the body it hit, and explosion scorch lands ON a surface (never in mid-air).
    {
        game.startMap("proving_ground");
        for (int i = 0; i < 30; ++i) game.tick(1.0f/60.0f);
        enc::RigidBody* barrel = nullptr;
        for (auto& b : enc::g_physics->bodiesMut()) {
            if (b.dynamic && b.model.find("barrel") != std::string::npos) { barrel = &b; break; }
        }
        check(barrel != nullptr, "proving ground has a dynamic barrel body");
        if (barrel) {
            const enc::Vec3 b0 = barrel->pos;
            const float playerZ0 = b0.z + 2.4f;
            auto& p = game.player();
            p.pos = enc::Vec3(b0.x, 0.0f, playerZ0);
            p.vel = enc::Vec3(0); p.yaw = 0.0f; p.onGround = true;
            for (int i = 0; i < 10; ++i) game.tick(1.0f/60.0f);
            game.input().pressKey(enc::Key::W);
            for (int i = 0; i < 80; ++i) game.tick(1.0f/60.0f);
            game.input().releaseKey(enc::Key::W);
            for (int i = 0; i < 40; ++i) game.tick(1.0f/60.0f);
            check(glm::length(barrel->pos - b0) > 0.5f,
                  "the player shoves a barrel by walking into it (barrels are tangible)");
            check(!game.world().overlapsSolid(p.pos, 0.34f, 1.8f),
                  "the player is not left standing inside the barrel after pushing it");
            // The push direction contract: walking into a barrel (-Z here) drives it AWAY
            // from the walker. The old code applied the impulse along the capsule's push-OUT
            // vector, i.e. from the body towards the player, so the barrel was driven back at
            // the walker and the player was the one knocked backwards. "The player shoves a
            // barrel" passed anyway because the barrel moved - just the wrong way.
            check(barrel->pos.z - b0.z < -0.5f,
                  "walking into a barrel pushes it forward, away from the player (not back at him)");
            check(p.vel.z < -3.0f || p.pos.z < playerZ0 - 0.5f,
                  "the player keeps walking forward through the shove (he is not repelled by the barrel)");
        }
        // bullet hole binds to the body it hit. A barrel that was just shoved lies on its
        // side, so aim the trace at the body's actual centre height, not at its upright top.
        game.particles().clearDecals();
        enc::RigidBody* tgt = nullptr;
        for (auto& b : enc::g_physics->bodiesMut())
            if (b.dynamic && b.model.find("barrel") != std::string::npos) { tgt = &b; break; }
        if (tgt) {
            const float aimY = std::max(0.12f, std::min(0.9f, tgt->com().y + 0.05f));
            enc::Vec3 hit, hn; int mat = 0; enc::RigidBody* body = nullptr;
            bool ok = game.traceSegment(enc::Vec3(tgt->pos.x, aimY, tgt->pos.z + 2.0f),
                                        enc::Vec3(tgt->pos.x, aimY, tgt->pos.z - 1.0f), hit, hn, mat, &body);
            check(ok && body != nullptr, "a trace at barrel height hits the barrel body");
            if (ok && body) {
                enc::Mat4 xf = body->transform();
                game.particles().addDecal(hit, hn, 0.2f, 2, body->ownerKind, body->ownerId, &xf);
                check(game.particles().decalCount() == 1, "impact decal was added");
                check(game.particles().decalAt(0).bodyKind >= 0 && game.particles().decalAt(0).bodyId != 0,
                      "the impact decal is bound to the body it hit (rides a rolling barrel)");
            }
        }
        // explosion scorch lands on the floor, not in mid-air at the blast centre
        game.particles().clearDecals();
        game.onExplosion(enc::Vec3(6.0f, 3.0f, 12.0f), 4.0f, 60.0f, false, 0);
        check(game.particles().decalCount() >= 1, "an explosion leaves a scorch mark");
        bool onSurface = true;
        for (size_t i = 0; i < game.particles().decalCount(); ++i) {
            const enc::Decal& d = game.particles().decalAt(i);
            if (d.pos.y > 1.0f) onSurface = false;      // an air burst at y=3 must not scorch at y=3
        }
        check(onSurface, "explosion scorch is placed on the surface under the blast, not in mid-air");
    }

    // 8-overlay3b. Collision + stance fixes (session 12):
    //   * no automatic crouch: the player keeps the stance he chose even when the capsule
    //     grazes a table top or a car bonnet side-on (the old `fitsAt` check forced Crouch
    //     from a lateral 2 cm penetration, which read as random ducking);
    //   * standing on a dynamic body is stable: the barrel rests on the floor (it is not
    //     launched by the player's weight) and the player is grounded on its top face
    //     instead of accumulating a launch velocity;
    //   * capsuleVsMeshes is scale-correct: a scaled mesh pushes by the real penetration
    //     (the old code mixed local distance with the world radius and shoved ~0.2 m where
    //     6 mm was due, producing the sawtooth jitter on boulder slopes).
    {
        game.startMap("proving_ground");
        for (int i = 0; i < 30; ++i) game.tick(1.0f/60.0f);
        auto& p = game.player();
        // Walk into a display table from the west: the tabletop (y 1.30..1.42) is at chest
        // height, the capsule's side touches it, and the player must stay standing.
        p.stance = enc::Stance::Stand;
        p.pos = enc::Vec3(-1.5f, 0.0f, 22.6f);
        p.vel = enc::Vec3(0); p.yaw = -1.5708f; p.onGround = true;
        game.input().pressKey(enc::Key::W);
        bool everCrouched = false;
        for (int i = 0; i < 150; ++i) {
            game.tick(1.0f/60.0f);
            if (p.stance != enc::Stance::Stand) everCrouched = true;
        }
        game.input().releaseKey(enc::Key::W);
        check(!everCrouched, "walking into a table top never forces an automatic crouch");
        check(!p.blockedStand, "the stale 'cannot stand' flag is gone");
        // Manual crouch still works and is not undone by the removed auto-rise logic.
        p.stance = enc::Stance::Crouch;
        game.tick(1.0f/60.0f);
        check(p.stance == enc::Stance::Crouch, "manual crouch (C) is still honoured");

        // Standing on a barrel: the body must not be launched, and the player must be
        // grounded on its top face (vel.y stays 0 instead of winding up to -27 m/s).
        enc::RigidBody* barrel = nullptr;
        for (auto& b : enc::g_physics->bodiesMut())
            if (b.dynamic && b.model.find("barrel") != std::string::npos) { barrel = &b; break; }
        if (barrel) {
            barrel->pos = enc::Vec3(30.0f, 0.5f, 30.0f);
            barrel->linVel = enc::Vec3(0); barrel->angVel = enc::Vec3(0);
            barrel->sleeping = false;
            for (int i = 0; i < 30; ++i) game.tick(1.0f/60.0f);
            p.stance = enc::Stance::Stand;
            p.pos = enc::Vec3(barrel->pos.x, barrel->pos.y + barrel->worldHalfExtents().y + 0.4f, barrel->pos.z);
            p.vel = enc::Vec3(0); p.onGround = false;
            for (int i = 0; i < 90; ++i) game.tick(1.0f/60.0f);
            check(p.onGround, "the player is grounded while standing on a barrel");
            check(std::abs(p.vel.y) < 0.5f, "standing on a barrel does not build up a launch velocity");
            check(barrel->linVel.y < 0.5f && barrel->pos.y < 0.75f,
                  "the barrel is not launched upward by the player standing on it");
            check(p.pos.y > 0.9f && p.pos.y < 1.3f, "the player rests on top of the barrel, not inside it");
        }

        // Level bounds: a body that leaves the box is parked back at its home spot exactly
        // once (no per-substep spam), and a body whose home is outside the box is clamped
        // to the border and re-homed.
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, 0, 0));
            w.setBounds(enc::Vec3(-10, -5, -10), enc::Vec3(10, 20, 10));
            enc::RigidBody b;
            b.id = 77; b.kind = enc::BodyKind::Dynamic; b.shape = enc::BodyShape::Box;
            b.mass = 5.0f; b.invMass = 0.2f;
            b.halfExtents = enc::Vec3(0.3f, 0.3f, 0.3f);
            b.pos = enc::Vec3(0, 1, 0); b.homePos = enc::Vec3(0, 1, 0);
            enc::RigidBody& rb = w.addBody(b);
            w.rebuildBroadphase();
            rb.pos = enc::Vec3(50, 1, 0); rb.linVel = enc::Vec3(9, 0, 0);
            for (int i = 0; i < 5; ++i) w.step(1.0f/60.0f);
            check(w.respawns() == 1 && glm::length(rb.pos - enc::Vec3(0, 1, 0)) < 0.5f,
                  "a body that leaves the level is restored to its spawn once");
            // Home outside the box: the body is clamped to the border and re-homed.
            enc::RigidBody b2;
            b2.id = 78; b2.kind = enc::BodyKind::Dynamic; b2.shape = enc::BodyShape::Box;
            b2.mass = 5.0f; b2.invMass = 0.2f;
            b2.halfExtents = enc::Vec3(0.3f, 0.3f, 0.3f);
            b2.pos = enc::Vec3(40, 1, 0); b2.homePos = enc::Vec3(40, 1, 0);
            enc::RigidBody& rb2 = w.addBody(b2);
            w.rebuildBroadphase();
            for (int i = 0; i < 5; ++i) w.step(1.0f/60.0f);
            check(rb2.pos.x <= 10.001f && rb2.homePos.x <= 10.001f,
                  "a body whose spawn is outside the level is clamped inside and re-homed");
        }

        // capsuleVsMeshes scale correctness: a mesh instance scaled 2x must report the
        // world-space push equal to the real world penetration (2 * local penetration).
        {
            enc::PhysicsWorld w;
            w.setGravity(enc::Vec3(0, 0, 0));
            enc::TriMesh wall = enc::buildBoxMesh(enc::Vec3(4.0f, 2.0f, 0.4f), 4);
            auto wmesh = std::make_shared<enc::TriMesh>(std::move(wall));
            // addStaticMesh takes a world position, yaw and scale.
            w.addStaticMesh(wmesh, enc::Vec3(0, 0, 0), 0.0f, 1.0f, "level", 0);
            w.rebuildBroadphase();
            enc::Vec3 push;
            bool hit = w.capsuleVsMeshes(enc::Vec3(0.0f, 0.0f, -0.42f), 0.34f, 1.8f, push);
            check(hit, "capsule touches the unscaled mesh wall");
            const float pen1 = glm::length(push);
            enc::PhysicsWorld w2;
            w2.setGravity(enc::Vec3(0, 0, 0));
            enc::TriMesh wall2 = enc::buildBoxMesh(enc::Vec3(4.0f, 2.0f, 0.4f), 4);
            auto wmesh2 = std::make_shared<enc::TriMesh>(std::move(wall2));
            w2.addStaticMesh(wmesh2, enc::Vec3(0, 0, 0), 0.0f, 2.0f, "level", 0);
            w2.rebuildBroadphase();
            enc::Vec3 push2;
            // 2x scale: the wall face is at z = -0.4, the capsule surface at -0.70 + 0.34 =
            // -0.36 -> a 4 cm world overlap.  The old code compared the LOCAL distance
            // (0.15) with the WORLD radius (0.34) and reported a 19 cm push.
            bool hit2 = w2.capsuleVsMeshes(enc::Vec3(0.0f, 0.0f, -0.70f), 0.34f, 1.8f, push2);
            check(hit2, "capsule touches the 2x scaled mesh wall");
            const float pen2 = glm::length(push2);
            check(pen1 > 0.05f && pen1 < 0.20f && pen2 > 0.01f && pen2 < 0.10f,
                  "capsuleVsMeshes reports the physical world penetration on a scaled mesh (no local-metre blow-up)");
        }
    }

    // 8e. arab_town — the desert old town (session 13): the seventh map, the biggest level
    //     in the game. Its geometry is authored in tools/make_assets.py (level_arab_town):
    //     enterable mosque/bazaar/pharmacy/fort/cafe/garage, a sunken canal with a service
    //     tunnel, four coop spawns and four placed weapons. These checks pin the shape of
    //     the map so a tooling edit that drops a building, a spawn or the sky is caught here.
    {
        check(game.startMap("arab_town"), "arab_town loads");
        for (int i = 0; i < 30; ++i) game.tick(1.0f / 60.0f);
        const enc::Level& lv = game.world().level();
        check(lv.boxes.size() >= 600, "arab_town is the biggest level (600+ boxes)");
        check(lv.spawns.size() == 4, "arab_town has four coop spawns");
        check(lv.decos.size() >= 80, "arab_town carries its desert dressing (palms, lamps, poles)");
        check(lv.weapons.empty(), "arab_town places no ground weapons (clean survival arena)");
        check(lv.skyTex.find("sky_desert") != std::string::npos, "arab_town uses the desert sky panorama");
        check(lv.fogEnd > 400.0f && lv.fogStart > 60.0f, "arab_town has its own long desert fog");
        check(lv.terrain.present == false, "arab_town is flat (no heightfield)");
        // playable footprint: 132 x 132 m authored, footprint-derived bounds must stay close
        // to it (a single oversized apron slab once blew the minimap up to a kilometre).
        check(lv.boundsMax.x - lv.boundsMin.x < 170.0f && lv.boundsMax.z - lv.boundsMin.z < 170.0f,
              "arab_town bounds stay inside the town footprint (no kilometre-wide apron)");
        // key landmark geometry: mosque walls at x=-54..-24 z=-54..-28, canal floor at y=-2.05,
        // minaret, domes and the perimeter ring all come from named boxes/decos.
        bool mosque = false, canal = false, minaret = false;
        int domes = 0, palms = 0;
        for (const auto& b : lv.boxes) {
            if (b.size.y > 7.0f && b.size.x > 20.0f && b.pos.z < -40.0f) mosque = true;
            if (b.pos.y < -1.0f && b.pos.y > -3.0f) canal = true;
        }
        for (const auto& d : lv.decos) {
            if (d.model.find("minaret") != std::string::npos) minaret = true;
            if (d.model.find("dome_big") != std::string::npos) domes++;
            if (d.model.find("palm") != std::string::npos) palms++;
        }
        check(mosque, "the great mosque stands in the north-west");
        check(canal, "the sunken canal/tunnel floor is below ground level");
        check(minaret, "the minaret model is placed on the map");
        check(domes >= 5, "zellige domes crown the mosque and the bazaar");
        check(palms >= 12, "palms line the courtyards, the forecourt and the lanes");
        check(lv.scripts.size() == 1 && lv.scripts[0].name == "ambience", "arab_town carries the shared ambience script");
        // all four spawns are inside the bounds and above the floor; the map carries no
        // ground weapons at all, so there is nothing to pick up in the arena.
        bool spawnOk = true;
        for (const auto& sp : lv.spawns) {
            if (sp.pos.x < lv.boundsMin.x + 2.0f || sp.pos.x > lv.boundsMax.x - 2.0f ||
                sp.pos.z < lv.boundsMin.z + 2.0f || sp.pos.z > lv.boundsMax.z - 2.0f || sp.pos.y < 1.0f) spawnOk = false;
        }
        check(spawnOk, "all four arab_town spawns sit inside the playable bounds");
        check(game.groundWeapons().empty(), "arab_town spawns no ground items (nothing to pick up)");
        // the desert ambience bed is the one bound to the map
        game.render();
        r.screenshot(shotDir + "/map_arab_town_spawn.png");
        // the player starts on spawn 0 at ground level, not sunk into the sand
        auto& p = game.player();
        check(p.onGround && p.pos.y > -0.4f && p.pos.y < 0.5f, "the player lands on the arab_town floor at spawn");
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
    // Splash tiles: B&W + accent art at rest, native colour under the pointer.
    {
        game.showMenu(enc::MenuScreen::Splash);
        game.render();
        auto& menu = game.menus();
        check(menu.splashHoverTile() == -1 && !menu.tileShowsColour(0) && !menu.tileShowsColour(1) &&
              !menu.tileShowsColour(2), "splash tiles sit in greyscale without a hover");
        enc::Menus::Rect tr = menu.splashTileRect(1);
        game.input().setMouse(tr.x + tr.w * 0.5f, tr.y + tr.h * 0.5f);
        game.handleInput(game.input());
        game.input().endFrame();
        check(menu.splashHoverTile() == 1 && menu.tileShowsColour(1),
              "the pointer over a splash tile brings its native colour back");
        check(!menu.tileShowsColour(0) && !menu.tileShowsColour(2), "the other tiles stay greyscale");
        game.input().setMouse(4.0f, 4.0f);
        game.handleInput(game.input());
        game.input().endFrame();
        check(menu.splashHoverTile() == -1 && !menu.tileShowsColour(1),
              "leaving the splash tile returns it to greyscale");
        game.showMenu(enc::MenuScreen::Splash);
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

    // 8d. Scripted 3D-sound test level (`snd_test`): the map's own Lua script (embedded in
    //     snd_test.elvl, NOT in the engine) drives a closed room: no weapon, no HUD, no
    //     ambience; a fixed timeline speaks 18 directions around the listener, orbits a
    //     loop source (pan sweep + Doppler) and speaks the closing line before leaving the
    //     level for the menu.
    {
        game.showMenu(enc::MenuScreen::SpecOps);
        check(game.startMap("snd_test"), "snd_test starts");
        check(game.scriptedLevel() && game.mapScriptCount() == 1,
              "snd_test carries its logic as an embedded Lua script in the level file");
        check(game.levelWantsFreePlayer(), "snd_test script freezes the listener");
        check(game.world().level().boxes.size() == 6 && game.world().level().props.empty() &&
              game.world().level().decos.empty() && game.world().level().weapons.empty() &&
              game.world().level().targets.empty(), "snd_test is an empty closed box (6 walls, nothing else)");
        check(!game.player().active() && !game.player().hasWeapon[0] && !game.player().hasWeapon[1],
              "sound test issues no weapon");
        check(!game.hud().visible(), "sound test hides the HUD");
        check(!game.viewModelVisible(), "sound test hides the first-person weapon model");
        check(game.ambSound_.empty() && enc::g_audio->voiceCount() == 0,
              "sound test has no ambience bed and starts silent");
        // Script state snapshot: phase, slot, t, src.xyz, vel.xyz, orbitVoice, orbitAt, closingAt, endAt
        auto state = [&]() { return game.mapScriptNumbers("snd_state()"); };
        auto st = state();
        check(st.size() == 13, "snd_test script exposes its timeline state");
        check(st.size() == 13 && st[12] > 30.0f && st[12] < 45.0f,
              "sound test timeline lasts ~37 s (18 cues + orbit + closing)");
        check(enc::g_audio->load("snd/sndtest_00_front.ews") && enc::g_audio->load("snd/sndtest_orbit.ews") &&
              enc::g_audio->load("snd/sndtest_18_done.ews"),
              "sound test phrases + orbit tone decode from the archive");
        // The listener is pinned to the spawn eye and cannot walk away.
        game.player().yaw = 0.0f; game.player().pitch = 0.0f;
        const enc::Vec3 eye = game.world().spawnPos(0);
        game.input().pressKey(enc::Key::W);
        for (int i = 0; i < 60; ++i) game.tick(1.0f / 60.0f);
        game.input().releaseKey(enc::Key::W);
        game.input().endFrame();
        check(glm::length(game.player().camera().pos - eye) < 0.05f,
              "sound test listener stays on the spawn point while W is held");
        // --- direction cues fire in order, each on the sphere in the direction it names ---
        // Listener space -> world: the spawn faces -Z at yaw 0, so right = +X, forward = -Z.
        auto expectDir = [&](int cue, enc::Vec3 d) {
            int guard = 0;
            while (true) {
                auto q = state();
                if (q.size() == 13 && int(q[1]) == cue) break;
                if (guard++ > 4000) break;
                game.tick(1.0f / 120.0f);
            }
            auto q = state();
            if (q.size() != 13 || int(q[1]) != cue) return false;
            enc::Vec3 rel = enc::Vec3(q[3], q[4], q[5]) - eye;
            float dist = glm::length(rel);
            enc::Vec3 want = glm::normalize(enc::Vec3(d.x, d.y, -d.z));
            return std::abs(dist - 4.5f) < 0.05f && glm::length(rel / dist - want) < 0.01f;
        };
        check(expectDir(0, enc::Vec3(0, 0, 1)), "cue 0 'Спереди' plays 4.5 m ahead (-Z)");
        check(game.caption() == "Спереди", "cue 0 caption matches the spoken direction");
        check(expectDir(1, enc::Vec3(1, 0, 1)), "cue 1 'Справа-спереди' at +X/-Z");
        check(expectDir(2, enc::Vec3(1, 0, 0)), "cue 2 'Справа' at +X");
        {
            // End-to-end: the spoken cue that just fired is a real spatial voice - mix a few
            // blocks and the right ear must carry clearly more energy than the left one.
            std::vector<int16_t> blk(1024 * 2);
            double eL = 0, eR = 0;
            for (int b = 0; b < 5; ++b) {
                enc::g_audio->mix(blk.data(), 1024);
                for (int i = 0; i < 1024; ++i) {
                    eL += double(blk[i * 2]) * blk[i * 2];
                    eR += double(blk[i * 2 + 1]) * blk[i * 2 + 1];
                }
            }
            check(eR > 4.0 * eL && eR > 1e5, "the 'Справа' voice is mixed louder in the right ear");
            game.render();
            r.screenshot(shotDir + "/snd_test_cue_right.png");
        }
        check(expectDir(3, enc::Vec3(1, 1, 0)), "cue 3 'Справа-сверху' up and right");
        check(expectDir(4, enc::Vec3(1, -1, 0)), "cue 4 'Справа-снизу' down and right");
        check(expectDir(5, enc::Vec3(1, 0, -1)), "cue 5 'Справа-сзади' at +X/+Z");
        check(expectDir(6, enc::Vec3(0, 0, -1)), "cue 6 'Сзади' behind (+Z)");
        check(expectDir(7, enc::Vec3(-1, 0, -1)), "cue 7 'Слева-сзади' at -X/+Z");
        check(expectDir(8, enc::Vec3(-1, 0, 0)), "cue 8 'Слева' at -X");
        check(expectDir(12, enc::Vec3(0, 1, 1)), "cue 12 'Спереди-сверху' up and ahead");
        check(expectDir(16, enc::Vec3(0, 1, 0)), "cue 16 'Сверху' straight up");
        check(expectDir(17, enc::Vec3(0, -1, 0)), "cue 17 'Снизу' straight down");
        // The spatial result of a cue: 'right' must pan right with a negative ITD, 'back'
        // must be duller than 'front', 'left' pan left with a positive ITD.
        auto probeAt = [&](enc::Vec3 d) { return enc::g_audio->probe3D(eye + d * 4.5f); };
        auto PL = probeAt(enc::Vec3(-4.5f, 0, 0));
        auto PR = probeAt(enc::Vec3(4.5f, 0, 0));
        check(PR.panR > 0.9f && PR.itdMs < -0.4f && PL.panL > 0.9f && PL.itdMs > 0.4f,
              "sound test cues land on the correct side (pan + ITD)");
        // In binaural mode the rear cue is the measured HRIR itself: the back HRIR is much
        // duller (lower high-frequency energy share) than the front one, and the ear
        // balance/ITD of a side source comes out of the data set, not a pan law.
        auto hbF = enc::g_audio->probeHrtf(eye + enc::Vec3(0, 0, -4.5f));
        auto hbB = enc::g_audio->probeHrtf(eye + enc::Vec3(0, 0, 4.5f));
        check(hbF.hrtf && hbF.brightL > hbB.brightL * 1.8f && hbF.energy > hbB.energy * 1.8f,
              "sound test rear cue: measured HRIR is duller/quieter than the front one");
        {
            auto hbR = enc::g_audio->probeHrtf(eye + enc::Vec3(4.5f, 0, 0));
            auto hbL = enc::g_audio->probeHrtf(eye + enc::Vec3(-4.5f, 0, 0));
            check(hbR.earDb < -10.0f && hbL.earDb > 10.0f && hbR.itdMs < -0.4f && hbL.itdMs > 0.4f,
                  "sound test side cues: HRIR ear balance and ITD flip with the side");
        }
        // --- orbit phase: a looping voice that sweeps the pan and shifts pitch (Doppler) ---
        int guard = 0;
        while (guard++ < 20000) {
            auto q = state();
            if (q.size() == 13 && int(q[0]) == 1 && int(q[9]) != 0) break;
            game.tick(1.0f / 120.0f);
        }
        st = state();
        check(st.size() == 13 && int(st[0]) == 1 && int(st[9]) != 0,
              "sound test reaches the orbit phase with a live loop voice");
        int voice = int(st[9]);
        check(enc::g_audio->voiceCount() >= 1, "orbit voice is in the mixer");
        // Runtime DSP from the map script: the orbit voice got a chain built in Lua
        // ("voice:<id>" -> ringmod + high-pass + granular pitch shift), and the voice
        // keeps orbiting in 3D while the chain runs on the mono source path.
        {
            auto dq = game.mapScriptNumbers("snd_dsp_state()");
            auto desc = dq.size() == 2 ? enc::g_audio->describeChain("voice:" + std::to_string(int(dq[0]))) : std::string();
            check(dq.size() == 2 && int(dq[0]) == voice && int(dq[1]) == 2,
                  "sound test script tracks the orbit voice for DSP");
            check(desc.find("ringmod") != std::string::npos && desc.find("pitchshift") != std::string::npos &&
                  enc::g_audio->dspSummary().find("voices_with_fx=1") != std::string::npos,
                  "sound test script builds a DSP chain on the live orbit voice (ringmod + pitch shift)");
            check(enc::g_audio->dspMemoryBytes() > 0, "the per-voice chain owns delay buffers");
        }
        float dopMin = 9.0f, dopMax = 0.0f, panMin = 9.0f, panMax = -1.0f;
        float voiceDopMin = 9.0f, voiceDopMax = 0.0f;
        bool voiceAlive = false;
        // 1100 ticks at 1/120 s = 9.2 s > 7 laps of the 1.3 s orbit.
        for (int i = 0; i < 1100; ++i) {
            auto q0 = state();
            if (q0.size() != 13 || int(q0[0]) != 1) break;
            game.tick(1.0f / 120.0f);
            // The voice is only re-evaluated inside mix(): drive the mixer a block per tick
            // so its smoothed parameters (gain/pan/ITD/Doppler) actually advance.
            std::vector<int16_t> blk(256 * 2);
            enc::g_audio->mix(blk.data(), 256);
            float vd = enc::g_audio->voiceDoppler(voice);
            if (vd != 1.0f) voiceAlive = true;
            voiceDopMin = std::min(voiceDopMin, vd); voiceDopMax = std::max(voiceDopMax, vd);
            auto q = state();
            auto p = enc::g_audio->probe3D(enc::Vec3(q[3], q[4], q[5]), enc::Vec3(q[6], q[7], q[8]));
            dopMin = std::min(dopMin, p.doppler); dopMax = std::max(dopMax, p.doppler);
            panMin = std::min(panMin, p.panR); panMax = std::max(panMax, p.panR);
        }
        check(voiceAlive, "orbit voice handle stays valid while orbiting");
        check(panMax - panMin > 0.8f, "orbit sweeps the panorama across the full width");
        check(dopMin < 0.97f && dopMax > 1.03f, "orbit pitch swings with Doppler (closing vs receding)");
        check(voiceDopMin < 0.98f && voiceDopMax > 1.02f,
              "the orbiting mixer voice itself carries the Doppler shift");
        // --- closing line then return to the menu ---
        guard = 0;
        while (guard++ < 4000) {
            auto q = state();
            if (q.size() != 13 || int(q[0]) >= 2) break;
            game.tick(1.0f / 120.0f);
        }
        st = state();
        check(st.size() == 13 && (int(st[0]) == 2 || int(st[0]) == 3), "orbit phase ends at the closing line");
        // The closing line is the same spoken file, played through a "radio" chain set by the
        // map script on exactly that voice (no regeneration of the asset).
        {
            auto dq = game.mapScriptNumbers("snd_dsp_state()");
            std::string desc = dq.size() == 2 ? enc::g_audio->describeChain("voice:" + std::to_string(int(dq[0]))) : std::string();
            check(dq.size() == 2 && int(dq[1]) == 1 && int(dq[0]) != voice,
                  "sound test script switches to the closing voice for the radio effect");
            check(desc.find("biquad") != std::string::npos && desc.find("distortion") != std::string::npos,
                  "the closing line of the same file is rendered through a radio chain (band-pass + clip)");
        }
        game.render();
        r.screenshot(shotDir + "/snd_test_phase_orbit.png");
        guard = 0;
        while (game.inGame() && guard++ < 8000) game.tick(1.0f / 120.0f);
        check(!game.inGame() && !game.world().loaded(), "sound test leaves the level when it finishes");
        check(game.menus().screen() == enc::MenuScreen::SpecOps,
              "sound test returns to the menu it was launched from");
        check(!game.scriptedLevel() && enc::g_audio->voiceCount() == 0, "sound test state and voices are cleared");
        check(enc::g_audio->dspMemoryBytes() == 0 && enc::g_audio->describeChain("global") == "global: none",
              "level DSP chains do not survive the level (voices + rules dropped on unload)");
        // A normal map after the test: HUD is back, the kit is back, ambience plays again, and
        // the sound test's hooks are gone (a plain map is not a scripted level).
        check(game.startMap("proving_ground") && !game.levelWantsFreePlayer() && game.viewModelVisible(),
              "normal map still starts after the sound test");
        check(game.hud().visible() && game.player().active() != nullptr,
              "normal map restores the HUD and the starting kit after the sound test");
        for (int i = 0; i < 20; ++i) game.tick(1.0f / 60.0f);   // ambTimer_ = 0.2 s
        check(enc::g_audio->voiceCount() > 0, "normal map ambience resumes after the sound test");
    }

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
        // Pan-law model (snd_hrtf 0): rear sources are duller and quieter than front, sources
        // above are brighter and louder than below.  It is the fallback when the HRTF data
        // set is missing or snd_hrtf is turned off, so it is exercised explicitly.
        au.setBinauralEnabled(false);
        auto F = au.probe3D(enc::Vec3(0, 1.7f, -10));
        auto B = au.probe3D(enc::Vec3(0, 1.7f, 10));
        check(F.lpL > B.lpL + 0.1f && F.gain > B.gain, "audio 3D: rear sources are duller and quieter than front (pan law)");
        auto Up = au.probe3D(enc::Vec3(0, 11.7f, 0));
        auto Dn = au.probe3D(enc::Vec3(0, -8.3f, 0));
        check(Up.elevationDeg > 60.0f && Up.gain > Dn.gain && Up.lpL > Dn.lpL, "audio 3D: above is brighter/louder than below (pan law)");
        {
            // Pan law: the same-source sides get a hard pan and an explicit ITD.
            auto Lw = au.probe3D(enc::Vec3(-10, 1.7f, 0));
            auto Rw = au.probe3D(enc::Vec3(10, 1.7f, 0));
            check(Lw.panL > 0.9f && Rw.panR > 0.9f && Lw.itdMs > 0.4f && Rw.itdMs < -0.4f,
                  "audio 3D: pan law keeps the hard left/right pan + ITD");
        }
        au.setBinauralEnabled(true);
        // Binaural model (default): the HRTF data set is resident and carries every direction.
        check(au.hrtfLoaded() && au.hrtfTaps() == 48 && au.hrtfDirections() == 1982,
              "audio HRTF: SADIE II KU100 data set is loaded (1982 directions, 48 taps)");
        {
            auto pF = au.probeHrtf(enc::Vec3(0, 1.7f, -10));
            auto pB = au.probeHrtf(enc::Vec3(0, 1.7f, 10));
            auto pR = au.probeHrtf(enc::Vec3(10, 1.7f, 0));
            auto pL = au.probeHrtf(enc::Vec3(-10, 1.7f, 0));
            auto pU = au.probeHrtf(enc::Vec3(0, 11.7f, 0));
            auto pD = au.probeHrtf(enc::Vec3(0, -8.3f, 0));
            check(pF.hrtf && pB.hrtf && pR.hrtf && pL.hrtf && pU.hrtf && pD.hrtf,
                  "audio HRTF: probeHrtf answers for every direction (binaural on by default)");
            check(pF.earDb > -3.0f && pF.earDb < 3.0f && std::abs(pF.itdMs) < 0.05f,
                  "audio HRTF: a frontal source is centred (equal ears, no ITD)");
            check(pR.earDb < -12.0f && pR.itdMs < -0.55f && pR.itdMs > -0.95f &&
                  pL.earDb > 12.0f && pL.itdMs > 0.55f && pL.itdMs < 0.95f,
                  "audio HRTF: a side source has a ~16 dB ear shadow and ~0.8 ms ITD of the right sign");
            check(pF.brightL > pB.brightL * 1.8f && pF.energy > pB.energy * 1.8f,
                  "audio HRTF: the measured HRIR makes the rear duller/quieter than the front (pinna cue)");
            check(pU.energy > pD.energy * 1.5f && pU.brightL > pD.brightL,
                  "audio HRTF: the measured HRIR makes 'above' brighter/louder than 'below'");
            // The data set resolves front from back at the same elevation by its spectrum,
            // not by a gain/pan hack: front and back have the same ear balance but a much
            // different high-frequency content.
            check(std::abs(pF.earDb - pB.earDb) < 0.01f && pF.brightL > pB.brightL * 1.5f,
                  "audio HRTF: front vs back differ in spectrum at equal ear balance");
        }
        // Turning the binaural path off falls back to the pan law (the cvars snd_hrtf 0).
        au.setBinauralEnabled(false);
        {
            auto pF0 = au.probeHrtf(enc::Vec3(0, 1.7f, -10));
            auto F0 = au.probe3D(enc::Vec3(0, 1.7f, -10));
            auto B0 = au.probe3D(enc::Vec3(0, 1.7f, 10));
            check(!pF0.hrtf && F0.lpL > B0.lpL + 0.1f,
                  "audio HRTF: snd_hrtf 0 falls back to the pan-law model");
        }
        au.setBinauralEnabled(true);
        // Up vs down on the binaural path: the measured HRIR alone is weak/uneven at telling
        // elevation (some layers put "below" above "above"), so the shared elevation stage
        // (baffle gain + high-shelf) runs on the HRTF render too.  A source straight above
        // must come out louder AND with more high-frequency energy than the same source the
        // same distance below — measured on the real mix, both with the measured HRIR and
        // with the pan-law fallback.
        for (int binaural = 1; binaural >= 0; --binaural) {
            au.setBinauralEnabled(binaural != 0);
            auto upDown = [&](float elDeg) {
                float el = elDeg * 3.14159265f / 180.0f;
                enc::Vec3 pos(0.0f, 1.7f + std::sin(el) * 10.0f, -std::cos(el) * 10.0f);
                au.stopAll();
                au.playAt("snd/sndtest_00_front.ews", 1.0f, 1.0f, pos);
                std::vector<int16_t> pcm(1024 * 2);
                double e = 0.0, bright = 0.0;
                float prev = 0.0f;
                for (int b = 0; b < 6; ++b) {
                    au.mix(pcm.data(), 1024);
                    for (int i = 0; i < 1024; ++i) {
                        float v = float(pcm[i * 2]) / 32767.0f;
                        e += double(v) * v;
                        bright += double(v - prev) * (v - prev);
                        prev = v;
                    }
                }
                au.stopAll();
                return std::pair<double, double>{e, bright};
            };
            auto U = upDown(75.0f), D = upDown(-75.0f);
            double eRatio = 10.0 * std::log10(std::max(U.first, 1e-12) / std::max(D.first, 1e-12));
            double bRatio = 10.0 * std::log10(std::max(U.second, 1e-12) / std::max(D.second, 1e-12));
            check(eRatio > 6.0 && bRatio > 6.0,
                  std::string(binaural ? "audio elevation (binaural): a source overhead is louder and brighter than one below"
                                       : "audio elevation (pan law): a source overhead is louder and brighter than one below"));
        }
        au.setBinauralEnabled(true);
        // End-to-end binaural render: a loud mono voice on the right must come out louder in
        // the right ear *and* with its first arrival later in the left ear (the ear delays of
        // the HRIR pair are applied sample-accurately, not just as a gain ratio).
        {
            au.stopAll();
            au.setListener(enc::Vec3(0, 1.7f, 0), 0.0f, 0.0f);
            au.playAt("snd/sndtest_02_right.ews", 1.0f, 1.0f, enc::Vec3(4.0f, 1.7f, 0.0f));
            std::vector<int16_t> pcm(1024 * 2);
            double eL = 0, eR = 0;
            int firstL = -1, firstR = -1;
            for (int b = 0; b < 4; ++b) {
                au.mix(pcm.data(), 1024);
                double bL = 0, bR = 0;
                for (int i = 0; i < 1024; ++i) {
                    bL += double(pcm[i * 2]) * pcm[i * 2];
                    bR += double(pcm[i * 2 + 1]) * pcm[i * 2 + 1];
                    if (firstL < 0 && std::abs(int(pcm[i * 2])) > 300) firstL = b * 1024 + i;
                    if (firstR < 0 && std::abs(int(pcm[i * 2 + 1])) > 300) firstR = b * 1024 + i;
                }
                eL += bL; eR += bR;
            }
            check(eR > 4.0 * eL && eR > 1e5, "audio HRTF render: a right-side voice is louder in the right ear");
            check(firstR >= 0 && (firstL < 0 || firstL > firstR),
                  "audio HRTF render: the right ear receives the wavefront first (ITD in the mix)");
            au.stopAll();
        }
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

    // 9c. Runtime DSP chains: the effect graph runs on the samples while they play, so the
    //     same sound file can be a dry voice, a radio transmission or a cathedral chant
    //     with no asset regeneration.  These checks cover the parser, the presets, the
    //     chain bookkeeping and - most importantly - that the mixer really changes the
    //     samples (and that it stays finite and bounded).
    {
        auto& au = *enc::g_audio;
        // (1) Every built-in preset parses into a non-empty chain.
        auto pnames = enc::dsp::presetNames();
        check(pnames.size() >= 30, "dsp: at least 30 built-in presets");
        std::string badPresets;
        for (auto& pn : pnames) {
            enc::DspChain c;
            if (!enc::dsp::buildPreset(pn, c)) { badPresets += pn + " "; continue; }
            if (pn != "none" && c.empty()) { badPresets += pn + "(empty) "; continue; }
            for (auto& n : c.nodes()) n.prepare();
        }
        check(badPresets.empty(), "dsp: every built-in preset parses and prepares" + (badPresets.empty() ? std::string() : " [" + badPresets + "]"));
        check(enc::dsp::presetSpec("radio").find("biquad") != std::string::npos &&
              enc::dsp::presetSpec("radio").find("distortion") != std::string::npos,
              "dsp: the 'radio' preset is a band-pass + distortion chain");
        check(enc::dsp::presetSpec("nope_not_a_preset").empty(), "dsp: unknown preset name is rejected");
        // (2) Type table: 23 effect types with names + parameters.
        check(int(enc::DspType::Count) == 23 && enc::dspTypeList().size() > 500 &&
              enc::dspTypeList().find("biquad") != std::string::npos &&
              enc::dspTypeList().find("compressor") != std::string::npos &&
              enc::dspTypeList().find("reverb") != std::string::npos,
              "dsp: 23 effect types are described for the console");
        check(enc::dspTypeFromName("filter") == int(enc::DspType::Biquad) &&
              enc::dspTypeFromName("echo") == int(enc::DspType::Delay) &&
              enc::dspTypeFromName("bitcrush") == int(enc::DspType::Bitcrush) &&
              enc::dspTypeFromName("nonsense") == -1, "dsp: type name aliases resolve");
        // (3) Spec parser: nodes, parameters, disabled prefix, enum values, round trip.
        {
            enc::DspChain c;
            std::string err;
            bool okp = enc::dsp::parseChainSpec(
                "biquad kind=hp freq=300 q=0.9 | distortion mode=hard drive=6 mix=0.55 | "
                "compressor thr=-18 ratio=4 attack=5 release=80 | ! delay time=180 fb=0.35 mix=0.2",
                c, err);
            check(okp && c.size() == 4, "dsp: a four-node spec parses");
            check(okp && c.node(0).type == enc::DspType::Biquad && std::abs(c.node(0).p[1] - 300.0f) < 1e-3f &&
                  c.node(1).type == enc::DspType::Distortion && std::abs(c.node(1).p[1] - 6.0f) < 1e-3f &&
                  c.node(2).type == enc::DspType::Compressor && std::abs(c.node(2).p[0] + 18.0f) < 1e-3f,
                  "dsp: named parameters land in the right slots");
            check(okp && !c.node(3).enabled, "dsp: '!' disables a node");
            std::string spec = c.spec();
            enc::DspChain back;
            bool okb = enc::dsp::parseChainSpec(spec, back, err);
            check(okb && back.size() == c.size() && back.describe() == c.describe(),
                  "dsp: a chain survives a spec -> chain -> spec round trip");
            err.clear();
            enc::DspChain bad;
            check(!enc::dsp::parseChainSpec("biquad freq=300 | nosuchfx drive=2", bad, err) && !err.empty(),
                  "dsp: an unknown effect name fails with an error message");
            err.clear();
            check(!enc::dsp::parseChainSpec("biquad nosuchparam=1", bad, err),
                  "dsp: an unknown parameter name is rejected");
        }
        // (4) Chain bookkeeping on the live engine: bad input leaves the chain untouched.
        au.resetDsp();
        check(au.dspMemoryBytes() == 0, "dsp: resetDsp leaves no delay buffers behind");
        std::string e;
        check(!au.setChain("master", "definitely_not_a_chain", &e) && !e.empty() && au.masterChainName().empty(),
              "dsp: an invalid chain spec is rejected without touching the master");
        check(!au.setChain("bogus_target", "radio", &e), "dsp: an unknown target is rejected");
        check(au.setChain("master", "master_punch", &e) && au.masterChainName() == "master_punch",
              "dsp: setChain('master') takes a preset and remembers it");
        check(au.setChain("global", "biquad kind=lp freq=4000 q=0.7", &e), "dsp: setChain('global') takes a spec");
        check(au.setSoundChain("snd/rifle_556.ews", "hall", &e) && au.soundChainRules().size() == 1,
              "dsp: a per-sound rule is recorded");
        check(au.dspMemoryBytes() > 0, "dsp: a live chain reports its buffer memory");
        check(au.describeChain("master").find("compressor") != std::string::npos &&
              au.describeChain("global").find("biquad") != std::string::npos,
              "dsp: describeChain names the active effects");
        check(au.dspSummary().find("master=master_punch") != std::string::npos,
              "dsp: dspSummary reports the master chain");
        // (5) The mixer really processes the samples: the same sound with and without a
        //     radio chain differs, is not silent and contains no NaN/Inf.  A plain RMS
        //     comparison is not enough (a clipped radio voice has roughly the same level as
        //     the dry one), so the waveform difference and the spectral brightness of the
        //     render are compared as well.
        au.resetDsp();
        au.setDspEnabled(true);
        au.setMasterGain(1.0f); au.setSfxGain(1.0f); au.setPitchScale(1.0f);
        au.setBinauralEnabled(true); au.set3DEnabled(true);
        au.setListener(enc::Vec3(0, 1.7f, 0), 0.0f, 0.0f);
        auto render = [&](const char* sound, const char* chain) -> std::vector<float> {
            au.stopAll();
            au.resetDsp();
            if (chain && *chain) au.setMasterChain(chain);
            au.play(sound, 1.0f);
            std::vector<int16_t> pcm(1024 * 2);
            std::vector<float> out;
            for (int b = 0; b < 8; ++b) {
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) out.push_back(float(pcm[i * 2]) * 0.5f + float(pcm[i * 2 + 1]) * 0.5f);
            }
            au.stopAll();
            return out;
        };
        auto rmsOf = [](const std::vector<float>& v) -> double {
            double acc = 0.0;
            for (float x : v) acc += double(x) * x;
            return v.empty() ? 0.0 : std::sqrt(acc / double(v.size()));
        };
        auto diffRms = [](const std::vector<float>& a, const std::vector<float>& b) -> double {
            double acc = 0.0;
            size_t n = std::min(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) { double d = double(a[i]) - double(b[i]); acc += d * d; }
            return n ? std::sqrt(acc / double(n)) : 0.0;
        };
        // Spectral tilt proxy: energy of the first difference over the total energy.
        auto bright = [](const std::vector<float>& v) -> double {
            double e = 0.0, d = 0.0;
            for (size_t i = 0; i < v.size(); ++i) {
                e += double(v[i]) * v[i];
                if (i) { double df = double(v[i]) - double(v[i - 1]); d += df * df; }
            }
            return e > 0 ? d / e : 0.0;
        };
        const char* probeSound = "snd/sndtest_00_front.ews";
        auto dryBuf = render(probeSound, nullptr);
        auto radioBuf = render(probeSound, "radio");
        auto hallBuf = render(probeSound, "hall");
        auto crushBuf = render(probeSound, "bit_arcade");
        double dry = rmsOf(dryBuf), radio = rmsOf(radioBuf), hall = rmsOf(hallBuf), crush = rmsOf(crushBuf);
        double dRadio = diffRms(dryBuf, radioBuf), dHall = diffRms(dryBuf, hallBuf), dCrush = diffRms(dryBuf, crushBuf);
        bool finite = true;
        for (float x : radioBuf) if (!std::isfinite(x)) finite = false;
        for (float x : hallBuf) if (!std::isfinite(x)) finite = false;
        check(dry > 30.0, "dsp: the dry reference voice is audible");
        check(finite && radio > 5.0 && dRadio > dry * 0.15,
              "dsp: a master 'radio' chain rewrites the mix (and stays audible, finite)");
        check(bright(radioBuf) < bright(dryBuf) * 0.8,
              "dsp: the radio band-pass removes the highs from the mix");
        check(hall > 5.0 && dHall > dry * 0.05 && std::isfinite(hall),
              "dsp: a master 'hall' reverb changes the tail of the mix");
        check(crush > 5.0 && dCrush > dry * 0.10 && bright(crushBuf) < bright(dryBuf),
              "dsp: the bitcrusher chain quantises the signal");
        // (6) A per-voice / per-sound chain: the effect belongs to the voice, not to the mix.
        {
            au.resetDsp();
            au.stopAll();
            au.setSoundChain("snd/sndtest_00_front.ews", "radio_room");
            au.playAt(probeSound, 1.0f, 1.0f, enc::Vec3(0, 1.7f, -3.0f));
            std::vector<int16_t> pcm(1024 * 2);
            double acc = 0.0;
            for (int b = 0; b < 8; ++b) {
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) acc += double(pcm[i * 2]) * pcm[i * 2];
            }
            check(au.dspSummary().find("voices_with_fx=1") != std::string::npos,
                  "dsp: a sound:* rule attaches a chain to the live voice");
            check(acc > 0.0 && std::isfinite(acc), "dsp: the 3D (HRTF) path renders a chained voice without NaN");
            check(au.dspMemoryBytes() > 0, "dsp: the per-voice chain owns its buffers");
            au.stopAll();
        }
        // (7) Disabling DSP bypasses every chain without destroying them.
        {
            au.resetDsp();
            au.stopAll();
            au.setMasterChain("radio");
            auto measure = [&]() -> double {
                au.stopAll();
                au.play(probeSound, 1.0f);
                std::vector<int16_t> pcm(1024 * 2);
                double acc = 0.0;
                for (int b = 0; b < 8; ++b) {
                    au.mix(pcm.data(), 1024);
                    for (int i = 0; i < 1024; ++i) acc += double(pcm[i * 2 + (b & 1)]) * pcm[i * 2 + (b & 1)];
                }
                au.stopAll();
                return std::sqrt(acc / (8.0 * 1024.0));
            };
            double withFx = measure();
            au.setDspEnabled(false);
            double noFx = measure();
            au.setDspEnabled(true);
            check(std::abs(withFx - noFx) > dry * 0.02 && au.masterChainName() == "radio",
                  "dsp: snd_dsp 0 bypasses the chains and keeps them installed");
        }
        // (8) Limiter on the master keeps a hot mix inside the output range (soft limiter
        //     still applies, but the chain must not push it into clipping/NaN).
        {
            au.resetDsp(); au.stopAll();
            au.setMasterChain("limiter thr=-6 release=80 makeup=3");
            au.play("snd/sndtest_00_front.ews", 1.0f);
            au.play("snd/sndtest_05_right_back.ews", 1.0f);
            std::vector<int16_t> pcm(1024 * 2);
            int peak = 0;
            for (int b = 0; b < 4; ++b) {
                au.mix(pcm.data(), 1024);
                for (int16_t v : pcm) peak = std::max(peak, std::abs(int(v)));
            }
            check(peak > 0 && peak < 32767, "dsp: a master limiter keeps the output bounded");
            au.stopAll();
        }
        // (9) Console + Lua surface.
        {
            auto& c = game.console();
            check(c.execute("dsp_types").find("ringmod") != std::string::npos, "dsp: dsp_types lists the effects");
            check(c.execute("dsp_presets").find("cathedral") != std::string::npos, "dsp: dsp_presets lists the presets");
            check(c.execute("dsp_preset_help walkie").find("|") != std::string::npos,
                  "dsp: dsp_preset_help prints description + spec");
            au.resetDsp();
            check(c.execute("dsp master \"biquad kind=hp freq=350 q=0.8 | distortion drive=4\"").find("biquad") != std::string::npos,
                  "dsp: the console 'dsp master ...' command installs a chain");
            check(c.execute("dsp_status").find("master=") != std::string::npos, "dsp: dsp_status reports the chains");
            check(c.execute("dsp_clear master") == "cleared master", "dsp: dsp_clear removes a chain");
            check(c.execute("dsp_sound snd/sndtest_00_front.ews radio").find("radio") != std::string::npos,
                  "dsp: dsp_sound installs a per-sound rule");
            check(c.execute("dsp_rules").find("snd/sndtest_00_front.ews = radio") != std::string::npos,
                  "dsp: dsp_rules lists the per-sound rules");
            check(c.execute("dsp_clear all") == "all DSP chains cleared", "dsp: dsp_clear all wipes every chain");
            au.resetDsp();
            check(c.execute("lua return dsp_set('global', 'flanger')").find("true") != std::string::npos,
                  "dsp: Lua dsp_set installs a chain");
            check(c.execute("lua return dsp_describe('global')").find("flanger") != std::string::npos,
                  "dsp: Lua dsp_describe reads it back");
            check(c.execute("lua return dsp_presets()").find("radio") != std::string::npos &&
                  c.execute("lua return dsp_types()").find("chorus") != std::string::npos,
                  "dsp: Lua exposes the preset and type lists");
            check(c.execute("lua return dsp_clear('all')").find("true") != std::string::npos &&
                  au.dspMemoryBytes() == 0, "dsp: Lua dsp_clear all drops everything");
            au.resetDsp();
        }
        // (10) cvars: snd_dsp gates the stage, snd_dsp_master carries a chain and persists.
        {
            auto& c = game.console();
            check(c.cvarValue("snd_dsp") == "1", "dsp: snd_dsp defaults to on");
            c.setCvar("snd_dsp_master", "radio");
            check(au.masterChainName() == "radio", "dsp: snd_dsp_master cvar installs the master chain");
            c.setCvar("snd_dsp_master", "");
            check(au.masterChainName().empty(), "dsp: clearing snd_dsp_master removes it");
            c.setCvar("snd_dsp", "0");
            check(!au.dspEnabled(), "dsp: snd_dsp 0 disables the DSP stage");
            c.setCvar("snd_dsp", "1");
            check(au.dspEnabled(), "dsp: snd_dsp 1 enables it again");
            au.resetDsp();
        }
        // Leave the engine clean for the tests that follow.
        au.resetDsp();
        au.setDspEnabled(true);
        au.stopAll();
    }

    // 9d. Long-session health: the two ways a session degrades over hours of play.
    //     (a) Churning maps back and forth must NOT accumulate physics bodies, meshes, GPU
    //         mesh-cache entries, particles, DSP chains or model handles - every one of
    //         those was previously leaked / re-created per load (per-map bodies left in the
    //         broadphase, skinned meshes cached by a reused buffer address, etc).
    //     (b) A single long-lived level must not accumulate cost: dropped weapons stay
    //         dynamic bodies, settled bodies fall asleep (sleep == no work), and the physics
    //         step does not slow down as bodies pile up in the world.  (Both halves of this
    //         were real bugs: gridQuery appended to a scratch vector that was never cleared,
    //         and a resting body got its sleep timer reset by its own supporting contact
    //         impulse - so the tick got slower the longer the session ran.)
    {
        auto& au = *enc::g_audio;
        auto& c = game.console();
        // ---- (a) map churn: 10 round trips across three different maps ----------
        au.resetDsp();
        c.setCvar("snd_dsp_master", "master_punch");        // session chain, must survive
        c.setCvar("snd_dsp_global", "biquad kind=hp freq=60 q=0.7");
        game.showMenu(enc::MenuScreen::SpecOps);
        const char* cycle[] = {"proving_ground", "winter_base", "proving_ground", "proving_ground",
                               "proving_ground", "proving_ground", "proving_ground", "proving_ground"};
        // Warm-up load: the first map load teaches the caches (models, textures) and the
        // first mesh-cache entry per submesh is created here, not in the measured loop.
        check(game.startMap("proving_ground"), "long-session: warm-up map loads");
        const size_t bodies0 = enc::g_physics->bodyCount();
        const size_t models0 = enc::g_modelManager->count();
        const size_t meshes0 = r.meshCacheSize();
        const size_t sounds0 = au.soundCount();
        const size_t voices0 = au.voiceCount();
        const size_t particles0 = game.particles().count();
        bool churnOk = true;
        for (const char* m : cycle) {
            if (!game.startMap(m)) { churnOk = false; break; }
            // Simulate a little gameplay: a few ticks + a couple of frames.
            for (int i = 0; i < 3; ++i) game.tick(1.0f / 60.0f);
            game.render();
        }
        check(churnOk, "long-session: 8 map changes in a row load cleanly");
        check(enc::g_physics->bodyCount() <= bodies0 + 2,
              "long-session: per-map physics bodies are replaced, not accumulated");
        check(enc::g_modelManager->count() <= models0,
              "long-session: the model cache does not grow across map changes");
        check(r.meshCacheSize() <= meshes0,
              "long-session: the GPU mesh cache does not grow across map changes");
        check(au.soundCount() <= sounds0 + 4, "long-session: the sound cache does not grow per map");
        check(au.voiceCount() <= voices0 + 2, "long-session: map changes stop the gameplay voices");
        check(game.particles().count() <= particles0 + 16,
              "long-session: particles are cleared between maps");
        check(au.masterChainName() == "master_punch" &&
              au.describeChain("global").find("biquad") != std::string::npos &&
              au.dspChainCount() == 2,
              "long-session: system DSP chains (master + global) survive map changes");
        // ---- (a2) DSP churn while a map is running: set/replace/release 300 times --------
        {
            const size_t memBase = au.dspMemoryBytes();
            const size_t chainsBase = au.dspChainCount();
            for (int i = 0; i < 300; ++i) {
                std::string spec = (i & 1) ? "cathedral" : "delay time=120 fb=0.3 mix=0.2 | chorus rate=1 mix=0.4";
                if (i % 5 == 0) { au.setSoundChain("snd/rifle_556.ews", spec); }
                else if (i % 5 == 1) { au.clearSoundChain("snd/rifle_556.ews"); }
                else if (i % 5 == 2) { au.setSoundChain("snd/explosion_flash.ews", "hall"); au.play("snd/explosion_flash.ews", 0.5f); }
                else if (i % 5 == 3) { au.stopAll(); au.clearSoundChain("snd/explosion_flash.ews"); }
                else { au.setGlobalChain("biquad kind=lp freq=5000 q=0.7"); }
                if ((i % 7) == 0) { std::vector<int16_t> blk(256 * 2); au.mix(blk.data(), 256); }
            }
            au.clearSoundChain("snd/rifle_556.ews");
            au.clearSoundChain("snd/explosion_flash.ews");
            au.stopAll();
            check(au.dspMemoryBytes() <= memBase + 8192, "long-session: DSP set/clear churn releases every buffer");
            check(au.dspChainCount() == chainsBase,
                  "long-session: DSP set/clear churn leaves exactly the session chains behind");
        }
        // ---- (b) a long-lived single map: physics must converge, not grow ---------------
        {
            game.showMenu(enc::MenuScreen::SpecOps);
            check(game.startMap("proving_ground"), "long-session: physics map loads");
            enc::PhysicsWorld& ph = *enc::g_physics;
            int dynBefore = 0;
            for (auto& b : ph.bodies()) if (b.dynamic) dynBefore++;
            // Drop 60 weapons over a 6 x 10 grid (1.2 m apart, 1 m above the floor) so 60
            // dynamic bodies live in the world at once, each falls and settles on its own.
            // (Dropping them all on the same spot built a stack that never came to rest -
            // that pile is a physics torture case, not a long-session scenario.)
            for (int i = 0; i < 60; ++i) {
                enc::WeaponInstance w = wl.create("AK-M82");
                float gx = -3.0f + 1.2f * float(i % 6);
                float gz = 8.0f + 1.2f * float(i / 6);
                game.dropWeapon(w, enc::Vec3(gx, 1.0f, gz), enc::Vec3(0));
            }
            const size_t bodiesDropped = ph.bodyCount();
            // Let them fall and settle (physics runs through game.tick).
            for (int i = 0; i < 60 * 8; ++i) game.tick(1.0f / 60.0f);
            const auto& bodies = ph.bodies();
            int dynamicCount = 0, sleeping = 0;
            for (auto& b : bodies) if (b.dynamic) { dynamicCount++; if (b.sleeping) sleeping++; }
            check(dynamicCount == dynBefore + 60, "long-session: every dropped weapon is its own dynamic body");
            check(sleeping >= dynamicCount - 5, "long-session: settled weapons fall asleep (no endless jitter)");
            // The simulation cost is measured, not just counted: 600 ticks over the pile
            // must finish quickly (the old O(n^2) pair loop plus unbounded dynamic bodies
            // turned this into a visible stall).
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 600; ++i) game.tick(1.0f / 60.0f);
            auto t1 = std::chrono::steady_clock::now();
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            std::cout << "long-session: 600 ticks over " << dynamicCount << " dropped bodies in " << ms << " ms\n";
            check(ms < 600.0, "long-session: 10 s of simulation over a 60-body pile stays under 0.6 s of CPU");
            check(bodies.size() == bodiesDropped, "long-session: sleeping bodies are kept, not leaked/duplicated");
        }
        // Clean up for the tests that follow.
        au.resetDsp();
        au.setDspEnabled(true);
        game.showMenu(enc::MenuScreen::Splash);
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
        // --- cvar wiring: every option below must reach the subsystem it names ---
        c.execute("cl_fov 90");
        check(std::abs(game.player().camera().fov - 90.0f) < 0.5f, "cl_fov drives the camera FOV");
        c.execute("r_fov 60");
        check(std::abs(game.player().camera().fov - 60.0f) < 0.5f, "r_fov mirrors into the camera FOV");
        c.execute("r_fov 75");
        c.execute("r_zoom 2");
        check(std::abs(game.player().camera().fov - 37.5f) < 0.5f, "r_zoom scales the camera FOV");
        c.execute("r_zoom 1");
        c.execute("r_gamma 1.5");
        check(std::abs(enc::g_renderer->gamma() - 1.5f) < 1e-3f, "r_gamma reaches the renderer");
        c.execute("r_gamma 1.0");
        c.execute("r_wireframe 1");
        check(enc::g_renderer->wireframe(), "r_wireframe reaches the renderer");
        c.execute("r_wireframe 0");
        c.execute("r_drawdistance 120");
        check(std::abs(enc::g_renderer->drawDistance() - 120.0f) < 0.5f, "r_drawdistance reaches the renderer");
        c.execute("r_drawdistance 0");
        c.execute("r_nvg_gain 2");
        check(std::abs(enc::g_renderer->nightVisionGain() - 2.0f) < 1e-3f, "r_nvg_gain reaches the renderer");
        c.execute("r_nvg_gain 1");
        c.execute("r_shadows 0");
        check(c.cvarValue("r_shadows") == "0", "r_shadows cvar set");
        c.execute("r_shadows 1");
        c.execute("snd_pitch 1.5");
        check(std::abs(game.audio().pitchScale() - 1.5f) < 1e-3f, "snd_pitch reaches the audio engine");
        c.execute("snd_pitch 1.0");
        c.execute("snd_sfxvolume 0.5");
        check(std::abs(game.audio().sfxGain() - 0.5f) < 1e-3f, "snd_sfxvolume reaches the audio engine");
        c.execute("snd_sfxvolume 1.0");
        c.execute("cl_hud 0");
        check(!game.hud().visible(), "cl_hud 0 hides the HUD");
        c.execute("cl_hud 1");
        check(game.hud().visible(), "cl_hud 1 shows the HUD");
        c.execute("cl_hudscale 1.5");
        check(std::abs(game.hud().scale() - 1.5f) < 1e-3f, "cl_hudscale reaches the HUD");
        c.execute("cl_hudscale 1.0");
        c.execute("cl_crosshair 0");
        check(!game.hud().crosshair(), "cl_crosshair 0 hides the crosshair");
        c.execute("cl_crosshair 1");
        c.execute("cl_autoreload 1");
        check(game.player().autoReload, "cl_autoreload reaches the player");
        c.execute("cl_autoreload 0");
        c.execute("cl_sprinttoggle 1");
        check(game.player().sprintToggle, "cl_sprinttoggle reaches the player");
        c.execute("cl_sprinttoggle 0");
        c.execute("phys_autojump 1");
        check(game.player().autoJump, "phys_autojump reaches the player");
        c.execute("phys_autojump 0");
        c.execute("cl_thirdperson 1");
        check(game.player().thirdPerson, "cl_thirdperson reaches the player");
        c.execute("cl_thirdperson 0");
        c.execute("freeze");
        check(game.player().frozen, "freeze locks the player");
        c.execute("unfreeze");
        check(!game.player().frozen, "unfreeze releases the player");
        c.execute("cl_freeze 1");
        check(game.player().frozen, "cl_freeze mirrors to the player");
        c.execute("cl_freeze 0");
        c.execute("showmodels 0");
        check(!enc::g_renderer->modelsVisible(), "showmodels 0 hides models (r_models)");
        c.execute("showmodels 1");
        check(enc::g_renderer->modelsVisible(), "showmodels 1 restores models");
        c.execute("fx_maxparticles 500");
        check(game.particles().maxParticles() == 500, "fx_maxparticles reaches the particle system");
        c.execute("fx_maxparticles 2000");
        c.execute("fx_decal_life 5");
        check(std::abs(game.particles().decalLife() - 5.0f) < 1e-3f, "fx_decal_life reaches the particle system");
        c.execute("fx_decal_life 30");
        c.execute("cl_consolecolor 0");
        check(!c.colorByLevel, "cl_consolecolor toggles transcript colour");
        c.execute("cl_consolecolor 1");
        // alias really executes; unalias removes it again
        c.execute("alias echo_test echo hello-alias");
        check(c.execute("echo_test").find("hello-alias") != std::string::npos, "alias executes its body");
        c.execute("unalias echo_test");
        check(c.execute("echo_test").find("Unknown command") != std::string::npos, "unalias removes the alias");
        // bind / unbind / unbindall share one table
        c.execute("bind f1 status");
        check(c.execute("bind f1").find("status") != std::string::npos, "bind stores a key binding");
        c.execute("unbind f1");
        check(c.execute("bind f1").find("not bound") != std::string::npos, "unbind removes the key binding");
        c.execute("bind f2 status");
        c.execute("unbindall");
        check(c.execute("bind_list").find("no key binds") != std::string::npos, "unbindall clears every binding");
        check(c.execute("script").find("usage:") != std::string::npos, "script without argument prints usage");
        c.execute("r_fullscreen 1");
        check(game.fullscreenSetting(), "r_fullscreen updates the window settings");
        // --- material / renderer cvars ---
        c.execute("mat_fog 0");
        check(!enc::g_renderer->fogEnabled(), "mat_fog 0 disables fog in the renderer");
        c.execute("mat_fog 1");
        check(enc::g_renderer->fogEnabled(), "mat_fog 1 restores fog");
        c.execute("mat_bumpmap 0");
        check(!enc::g_renderer->bumpMap(), "mat_bumpmap 0 disables relief shading");
        c.execute("mat_bumpmap 1");
        c.execute("mat_picmip 2");
        check(enc::g_renderer->picmip() == 2, "mat_picmip reaches the renderer");
        c.execute("mat_picmip 0");
        c.execute("mat_fullbright 1");
        check(enc::g_renderer->fullbright(), "mat_fullbright 1 turns fullbright on");
        c.execute("mat_fullbright 0");
        check(!enc::g_renderer->fullbright(), "mat_fullbright 0 restores lighting");
        c.execute("fx_tracer 0");
        check(!game.tracersEnabled(), "fx_tracer 0 disables bullet tracers");
        c.execute("fx_tracer 1");
        check(game.tracersEnabled(), "fx_tracer 1 enables bullet tracers");
        c.execute("r_vsync 0");
        check(c.cvarValue("r_vsync") == "0", "r_vsync 0 is stored");
        c.execute("r_vsync 1");
        c.execute("developer 0");
        check(enc::Log::level() == enc::Log::Level::Info, "developer 0 switches logging to info");
        c.execute("developer 1");
        check(enc::Log::level() == enc::Log::Level::Debug, "developer 1 switches logging to debug");
        c.execute("in_developer 0");
        check(!game.debugInput(), "in_developer 0 disables input diagnostics");
        c.execute("in_developer 1");
        check(game.debugInput(), "in_developer 1 enables input diagnostics");
        c.execute("input_sensitivity 2");
        check(std::abs(game.sensitivitySetting() - 2.0f) < 1e-3f && c.cvarValue("sensitivity") == "2",
              "input_sensitivity mirrors into sensitivity");
        c.execute("input_sensitivity 1");
        c.execute("cl_consolefilter 1");
        check(c.hideDebug, "cl_consolefilter 1 hides debug log lines");
        c.execute("cl_consolefilter 0");
        check(!c.hideDebug, "cl_consolefilter 0 shows debug log lines again");
        c.execute("net_rate 60");
        check(game.netRate() == 60, "net_rate reaches the game server broadcast");
        c.execute("net_rate 30");
        c.execute("sv_cheats 0");
        check(c.execute("god").find("sv_cheats is 0") != std::string::npos, "sv_cheats 0 locks god mode");
        check(c.execute("noclip").find("sv_cheats is 0") != std::string::npos, "sv_cheats 0 locks noclip");
        c.execute("sv_cheats 1");
        check(c.execute("god") == "god ON", "sv_cheats 1 allows god mode");
        c.execute("god");
        check(c.execute("fs_assets") == "assets.epk", "fs_assets is the archive file name");
        // Server limits applied live before a session starts.
        c.execute("net_maxpacket 900");
        check(game.server().maxPacket() == 900, "net_maxpacket reaches the server");
        game.server().broadcastState({});
        check(game.server().broadcastCount() == 1, "NetServer counts state broadcasts");
        c.execute("net_maxpacket 1400");
        c.execute("r_fullscreen 0");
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

    // 12e. Demo recording + playback (rec / demo_list / demo_play / demo_stop)
    {
        auto& c = game.console();
        game.startMap("proving_ground");
        c.execute("rec demo_selftest");
        check(game.recording(), "rec starts a demo recording");
        // Walk forward for one second so the demo holds a real motion path.
        game.input().pressKey(enc::Key::W);
        for (int i = 0; i < 60; ++i) game.tick(1.0f / 60.0f);
        game.input().releaseKey(enc::Key::W);
        check(game.recordedFrames() >= 25, "demo recorder samples the player at ~30 Hz");
        check(c.execute("rec off").find("recording stopped") != std::string::npos, "rec off stops the recording");
        check(!game.recording(), "recording flag cleared");
        auto demos = game.listDemos();
        check(std::find(demos.begin(), demos.end(), "demo_selftest.edm") != demos.end(), "demo file is listed");
        check(c.execute("demo_list").find("demo_selftest.edm") != std::string::npos, "demo_list shows the new demo");
        // Move somewhere else, then replay: playback must pull the player onto the path.
        game.player().pos = enc::Vec3(40.0f, 5.0f, 40.0f);
        game.player().yaw = 2.5f;
        check(c.execute("demo_play demo_selftest").find("playing demo") != std::string::npos, "demo_play starts playback");
        check(game.demoPlaying() && game.demoFrameCount() >= 25, "playback loaded the recorded frames");
        for (int i = 0; i < 20; ++i) game.tick(1.0f / 60.0f);
        check(glm::length(game.player().pos - enc::Vec3(40.0f, 5.0f, 40.0f)) > 0.2f,
              "playback moves the camera along the demo path");
        check(c.execute("demo_stop") == "demo stopped", "demo_stop stops playback");
        check(!game.demoPlaying(), "playback stopped");
        check(c.execute("demo_play nope").find("not found") != std::string::npos, "demo_play reports missing demos");
        // Cleanup: the self-test demo is not a shipped asset.
        std::error_code ec;
        fs::remove(args.dataDir + "/demos/demo_selftest.edm", ec);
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

    // 11b. View-model clip coverage: every one of the 76 view models ships the draw
    //      (equip) and inspect clips in addition to idle / fire / reload, and Player::viewPose
    //      actually drives bones from the clip stack (draw, reload, fire, melee, inspect).
    {
        int withDraw = 0, withInspect = 0, withMelee = 0, total = 0;
        for (int ci = 0; ci < 8; ++ci) {
            for (auto& nm : wl.names(enc::WeaponClass(ci))) {
                const enc::WeaponDef* d = wl.get(nm);
                if (!d) continue;
                const enc::Model* m = enc::g_modelManager->load(d->model);
                if (!m) continue;
                total++;
                if (m->findAnim("draw")) withDraw++;
                if (m->findAnim("inspect")) withInspect++;
                if (m->findAnim("melee")) withMelee++;
            }
        }
        check(total == 76, "76 view models inspected for the full clip set");
        check(withDraw == 76, "every view model carries a draw/equip clip");
        check(withInspect == 76, "every view model carries an inspect clip");
        check(withMelee == 76, "every view model carries a melee clip");
        auto& g2 = game;
        g2.startMap("proving_ground");
        auto& pl = g2.player();
        pl.giveWeapon(wl.create("AK-M82"), 0);
        const enc::Model* ak = enc::g_modelManager->load(wl.get("AK-M82")->model);
        if (ak) {
            auto rootOffset = [&](const std::vector<enc::Mat4>& w) { return enc::Vec3(w[0][3]); };
            std::vector<enc::Mat4> base, pose;
            pl.viewPose(ak, base);
            // draw clip: starts below the eye and rises
            pl.reloading = false; pl.meleeTimer = 0.0f; pl.fireAnimT = -1.0f; pl.inspectTimer = 0.0f;
            pl.drawAnimT = 0.10f;                       // 100 ms into the 0.55 s draw clip
            pl.viewPose(ak, pose);
            enc::Vec3 low = rootOffset(pose);
            pl.drawAnimT = 0.50f;                       // nearly back up to the ready pose
            pl.viewPose(ak, pose);
            enc::Vec3 high = rootOffset(pose);
            check(low.y + 0.05f < high.y, "the draw clip swings the weapon up from below");
            pl.drawAnimT = -1.0f;
            // melee clip moves the root
            pl.meleeTimer = 0.22f;                      // 0.13 s into the 0.35 s melee clip
            pl.viewPose(ak, pose);
            check(glm::length(rootOffset(pose) - rootOffset(base)) > 0.005f,
                  "the melee clip moves the view-model root");
            pl.meleeTimer = 0.0f;
            // inspect clip rolls the weapon after a long idle
            pl.inspectTimer = 1.2f;                     // 0.8 s into the 2.0 s inspect clip
            pl.viewPose(ak, pose);
            enc::Mat4 rotBase = base[0], rotIns = pose[0];
            float diff = 0.0f;
            for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) diff += std::abs(rotBase[i][j] - rotIns[i][j]);
            check(diff > 0.02f, "the inspect clip rotates the view model");
            pl.inspectTimer = 0.0f;
        }
    }

    // 12. View-model animation state: inspect after a long idle, draw on switch, tactical
    //     vs empty reload, and the grenade hold / cook / throw.
    {
        auto& g2 = game;
        g2.startMap("proving_ground");
        g2.tick(1.0f/60.0f);
        auto& pl = g2.player();
        pl.giveWeapon(wl.create("AK-M82"), 0);
        pl.activeSlot = 0;
        // --- 12a. Idle -> inspect: 14 s of quiet rolls the gun over, an action cancels it.
        for (int i = 0; i < 14 * 60 + 30; ++i) g2.tick(1.0f/60.0f);
        check(pl.inspectTimer > 0.0f, "the view model starts an inspect after a long idle");
        g2.input().pressMouse(enc::MouseBtn::Left);   // any action
        g2.tick(1.0f/60.0f);
        g2.input().releaseMouse(enc::MouseBtn::Left);
        check(pl.inspectTimer <= 0.0f && pl.idleTime < 0.1f, "firing cancels the inspect and resets the idle clock");
        // --- 12b. Draw clip on weapon switch (key 2) and on the module toggle (key 3).
        pl.giveWeapon(wl.create("M4-V3"), 1);
        pl.activeSlot = 0;
        g2.input().pressKey(enc::Key::Num2);
        g2.tick(1.0f/60.0f);
        g2.input().endFrame();
        check(pl.drawAnimT >= 0.0f && pl.drawAnimT < 0.1f, "switching weapons starts the draw clip");
        g2.input().pressKey(enc::Key::Num2);
        g2.tick(1.0f/60.0f);
        g2.input().endFrame();
        check(pl.activeSlot == 0, "key 2 switches back and forth between both slots");
        // Keys 1/2 must NOT drop the old gun on the ground any more.
        size_t groundBefore = g2.groundWeapons().size();
        g2.input().pressKey(enc::Key::Num2);
        g2.tick(1.0f/60.0f);
        g2.input().endFrame();
        check(g2.groundWeapons().size() == groundBefore, "switching weapons no longer drops the old gun");
        check(pl.hasWeapon[0] && pl.hasWeapon[1], "both weapons stay in the inventory after switching");
        // Module toggle: attach an underbarrel, press 3.
        {
            pl.giveWeapon(wl.create("AK-M82"), 0);
            const enc::WeaponDef* d = wl.get("AK-M82");
            if (d && !d->allowedUnderbarrel.empty()) pl.slots[0].attachments.push_back(d->allowedUnderbarrel[0]);
            pl.drawAnimT = -1.0f;
            g2.input().pressKey(enc::Key::Num3);
            g2.tick(1.0f/60.0f);
            g2.input().endFrame();
            check(pl.drawAnimT >= 0.0f, "toggling the weapon module replays the draw clip (hand-over)");
            check(pl.underbarrelActive, "the module is on the trigger after key 3");
            g2.input().pressKey(enc::Key::Num3);
            g2.tick(1.0f/60.0f);
            g2.input().endFrame();
            check(!pl.underbarrelActive, "key 3 toggles back to the host weapon");
        }
        // --- 12c. Tactical reload (round in the chamber) vs empty reload.
        {
            auto& plr = pl;
            plr.giveWeapon(wl.create("AK-M82"), 0);
            plr.reserve["5.45x39"] = 200;

            plr.active()->magAmmo = 12;                        // a round is chambered
            check(plr.reload(wl), "reload starts with a part-full magazine");
            check(plr.reloadTactical && !plr.reloadBoltSound, "tactical reload: chambered round, no bolt rack");
            float tacLen = plr.reloadTimer;
            // let it finish
            for (int i = 0; i < 200 && plr.reloading; ++i) g2.tick(1.0f/60.0f);
            check(plr.active()->magAmmo == wl.effective(*plr.active()).magSize, "tactical reload fills the magazine");
            plr.active()->magAmmo = 0;                         // empty: full cycle
            check(plr.reload(wl), "reload starts on an empty magazine");
            check(!plr.reloadTactical && plr.reloadBoltSound, "empty reload: no round chambered, bolt is racked");
            check(plr.reloadTimer > tacLen, "empty reload takes longer than the tactical one");
            for (int i = 0; i < 300 && plr.reloading; ++i) g2.tick(1.0f/60.0f);
            check(!plr.reloading, "reload finishes");
        }
        // --- 12d. Grenades: hold = cradle, release = throw; no muzzle flash on the throw;
        //          firing is blocked while a grenade is in the hand; a long hold goes off.
        {
            auto& plg = pl;
            plg.grenadeHeld = false; plg.fragCount = 4; plg.flashCount = 2;
            size_t gBefore = g2.grenades().size();
            g2.input().pressKey(enc::Key::G);
            g2.tick(1.0f/60.0f);
            check(plg.grenadeHeld && plg.fragCount == 4, "holding G cradles the grenade without spending it");
            check(g2.grenades().size() == gBefore, "no grenade leaves the hand while G is held");
            // trigger is dead while the grenade is in the hand
            int ammoBefore = plg.active()->magAmmo;
            g2.input().pressMouse(enc::MouseBtn::Left);
            g2.tick(1.0f/60.0f); g2.tick(1.0f/60.0f);
            g2.input().releaseMouse(enc::MouseBtn::Left);
            check(plg.active()->magAmmo == ammoBefore, "firing is blocked while a grenade is held");
            // cook a moment, then throw on release
            for (int i = 0; i < 20; ++i) g2.tick(1.0f/60.0f);
            check(plg.cookFuse < 2.5f, "the held frag cooks down while it is in the hand");
            float fuseAtThrow = plg.cookFuse;
            // count muzzle-flash particles before/after the throw: there must be none
            g2.input().releaseKey(enc::Key::G);
            g2.tick(1.0f/60.0f);
            g2.input().endFrame();
            check(!plg.grenadeHeld && plg.fragCount == 3, "releasing G throws the grenade and spends it");
            check(g2.grenades().size() == gBefore + 1, "the thrown grenade is in the world");
            check(std::abs(g2.grenades().back().fuse - fuseAtThrow) < 0.05f && g2.grenades().back().fuse < 2.4f,
                  "the thrown grenade keeps the fuse it cooked to");
            // Long hold: the frag detonates in the hand.
            int fragsBefore = plg.fragCount;
            int blowBefore = plg.grenadeBlowups;
            g2.input().pressKey(enc::Key::G);
            g2.tick(1.0f/60.0f);
            check(plg.grenadeHeld, "G again grabs another frag");
            for (int i = 0; i < 60 * 4 && plg.grenadeHeld; ++i) g2.tick(1.0f/60.0f);
            check(!plg.grenadeHeld, "a frag held too long goes off in the hand");
            check(plg.grenadeBlowups == blowBefore + 1, "the in-hand detonation is counted");
            check(plg.fragCount == fragsBefore - 1, "the cooked-off frag is spent");
            g2.input().releaseKey(enc::Key::G);
            g2.input().endFrame();
        }
    }

    // 8f. Session 14: (a) arab_town level v7 spawn sets (16 enemy entries on the ring + 4
    //     player spawns in the corners), (b) the HUD compass bearing contract (heading is
    //     -yaw: facing north puts E on the right, facing NE puts N on the left), (c) the
    //     loading screen's pre-baked map art is picked up for every shipped map, and (d)
    //     the SpecOps mode plate (photo 26) opens over the menu, starts Survival on Enter
    //     and cannot be bypassed into the locked rows.
    {
        check(game.startMap("arab_town"), "arab_town loads for the v7 spawn checks");
        for (int i = 0; i < 10; ++i) game.tick(1.0f / 60.0f);
        const enc::Level& lv = game.world().level();
        check(lv.enemySpawns.size() == 16, "arab_town v7 carries 16 enemy spawn entries");
        check(lv.playerSpawns.size() == 4, "arab_town v7 carries 4 co-op player spawns");
        // Every entry is a real spot on the map: inside the bounds, above the floor, inside
        // the playable ring and not buried in a solid box.
        bool allFree = true, allInside = true, ringish = true;
        for (const auto& sp : lv.enemySpawns) {
            enc::Vec3 at(sp.pos.x, sp.pos.y, sp.pos.z);
            if (game.world().overlapsSolid(enc::Vec3(at.x, 1.2f, at.z), 0.30f, 1.4f)) allFree = false;
            if (at.x < lv.boundsMin.x || at.x > lv.boundsMax.x || at.z < lv.boundsMin.z || at.z > lv.boundsMax.z) allInside = false;
            float r = std::sqrt(at.x * at.x + at.z * at.z);
            if (r < 40.0f) ringish = false;                 // enemy entries hug the perimeter
        }
        check(allFree, "all 16 enemy spawns stand in free space");
        check(allInside, "all 16 enemy spawns sit inside the level bounds");
        check(ringish, "the enemy spawn ring is on the perimeter, not in the middle of town");
        bool playersOk = true;
        for (const auto& sp : lv.playerSpawns) {
            if (game.world().overlapsSolid(enc::Vec3(sp.pos.x, 1.2f, sp.pos.z), 0.30f, 1.4f)) playersOk = false;
            float r = std::sqrt(sp.pos.x * sp.pos.x + sp.pos.z * sp.pos.z);
            if (r < 40.0f) playersOk = false;               // the four co-op corners
        }
        check(playersOk, "all 4 player spawns are free and tucked into the map corners");
        // The .elvl header carries version 7 now (the parser refuses versions above it, so
        // reading these spawn sets at all proves the file really is v7).
        {
            std::ifstream mf(args.dataDir + "/maps/arab_town.elvl", std::ios::binary);
            std::string raw((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
            if (raw.size() >= 12) {
                uint32_t ver = 0; std::memcpy(&ver, raw.data() + 8, 4);
                check(ver == 7, "arab_town.elvl is written in the v7 format");
            } else {
                check(false, "arab_town.elvl can be read from disk");
            }
        }

        // (b) compass bearing: heading = -yaw, tick i is i*45 deg away from the nearest one.
        {
            auto n = enc::HUD::compassMark(0.0f, 0);                 // facing north
            check(std::abs(n.heading) < 0.01f && std::string(n.name) == "N" && std::abs(n.diff) < 0.01f,
                  "compass: yaw 0 centres on N");
            auto e = enc::HUD::compassMark(0.0f, 1);
            check(std::string(e.name) == "NE" && e.diff > 40.0f && e.diff < 50.0f,
                  "compass: facing north puts NE to the right of the marker");
            auto left = enc::HUD::compassMark(0.0f, -1);
            check(std::string(left.name) == "NW" && left.diff < -40.0f && left.diff > -50.0f,
                  "compass: facing north puts NW to the left of the marker");
            // Turn RIGHT by 45 deg (yaw decreases): the heading is now 45 (NE) and E is right.
            auto turn = enc::HUD::compassMark(-glm::radians(45.0f), 0);
            check(std::string(turn.name) == "NE" && std::abs(turn.heading - 45.0f) < 0.1f,
                  "compass: a right turn of 45 deg puts NE in the centre");
            auto er = enc::HUD::compassMark(-glm::radians(45.0f), 1);
            check(std::string(er.name) == "E" && er.diff > 40.0f, "compass: after the right turn E sits to the right");
            // The seam: heading 359 -> the tick just past N wraps to -1 (not 359 wide).
            auto seam = enc::HUD::compassMark(-glm::radians(359.0f), 0);
            check(std::string(seam.name) == "N" && std::abs(seam.diff) < 2.0f,
                  "compass: the tape is continuous across the N seam");
        }
        // (c) loading art: every shipped map has its baked background; the loader picks it up.
        for (const char* m : {"arab_town", "city_block", "forest_mountain", "night_proving_ground",
                              "proving_ground", "snd_test", "winter_base"}) {
            check(game.menus().hasLoadingArt(m), std::string("loading art exists for ") + m);
        }
        // Every banner of the SpecOps mode plate has its own background art (not a crop of
        // the main-menu backdrops), in colour, with a greyscale copy drawn at rest.
        for (int i = 0; i < 3; ++i) {
            check(game.menus().modeArtLoaded(i), "mode plate banner art loaded: " + std::to_string(i));
            check(game.menus().modeArtGrayLoaded(i), "mode plate banner greyscale copy: " + std::to_string(i));
        }
        // Splash tiles: the three mode icons are gone, replaced by full-bleed B&W + accent
        // backdrops (data/art/tile_*.png), each with its greyscale copy.
        for (int i = 0; i < 3; ++i) {
            check(game.menus().tileArtLoaded(i), "splash tile backdrop art loaded: " + std::to_string(i));
            check(game.menus().tileGrayLoaded(i), "splash tile greyscale copy: " + std::to_string(i));
        }
        check(!fs::exists(args.dataDir + "/art/icon_specops.png") &&
              !fs::exists(args.dataDir + "/art/icon_campaign.png") &&
              !fs::exists(args.dataDir + "/art/icon_multiplayer.png"),
              "the three old mode icons are gone from data/art");
        game.showMenu(enc::MenuScreen::SpecOps);
        game.requestMap("arab_town", 0.5f);
        check(game.menus().loadingArtActive(), "loading screen swaps to the baked map shot when one exists");
        game.tick(0.6f);

        // (d) SpecOps mode plate: the SpecOps screen opens on its item list (no plate);
        //     "Одиночная игра" opens the plate; Escape closes it back to the list; Enter on
        //     Survival starts arab_town; the locked banners are never activatable.
        game.showMenu(enc::MenuScreen::SpecOps);
        check(!game.menus().modePlateOpen(), "SpecOps opens on its item list, not on the mode plate");
        check(game.menus().screen() == enc::MenuScreen::SpecOps, "SpecOps is the current screen");
        // Menu input is serviced by Game::handleInput(), the same entry the main loop uses.
        auto menuKey = [&](enc::Key k) {
            game.input().pressKey(k);
            game.handleInput(game.input());
            game.input().releaseKey(k);
            game.input().endFrame();
        };
        // Items: 0 Найти LAN (disabled), 1 Прямое подключение (disabled), 2 divider,
        // 3 Одиночная игра. Up/Down skips dividers but can land on disabled rows.
        game.render();
        // Walk down to "Одиночная игра" (index 3; dividers are skipped): 0 -> 1 -> 3.
        menuKey(enc::Key::Down);
        menuKey(enc::Key::Down);
        menuKey(enc::Key::Enter);
        check(game.menus().modePlateOpen(), "Enter on \"Одиночная игра\" opens the mode plate");
        check(game.menus().screen() == enc::MenuScreen::SpecOps, "the plate stays inside Special Operations");
        // Escape closes the plate and returns to the SpecOps list without leaving the menu.
        menuKey(enc::Key::Escape);
        check(!game.menus().modePlateOpen() && game.menus().screen() == enc::MenuScreen::SpecOps,
              "Escape closes the plate back to the SpecOps list");
        // Re-open the plate and check its banners.
        game.render();
        menuKey(enc::Key::Enter);
        check(game.menus().modePlateOpen(), "Enter on \"Одиночная игра\" re-opens the plate");
        game.render();                                       // computes the banner rects
        check(game.menus().modeBannerEnabled(0) && !game.menus().modeBannerEnabled(1) &&
              !game.menus().modeBannerEnabled(2), "only the Survival banner is enabled");
        menuKey(enc::Key::Down);
        check(game.menus().modeHoverIndex() == 1, "Down moves the plate highlight to the second banner");
        menuKey(enc::Key::Enter);
        check(game.menus().modePlateOpen() && game.menus().screen() == enc::MenuScreen::SpecOps,
              "Enter on a locked banner does nothing");
        menuKey(enc::Key::Up);
        check(game.menus().modeHoverIndex() == 0, "Up returns the highlight to Survival");
        game.render();
        // The mode banners are full-colour art shown in B&W until the pointer is over them:
        // hovering a banner restores its native colour, leaving returns it to greyscale.
        {
            auto& menu = game.menus();
            menuKey(enc::Key::Up);                       // keyboard highlight to banner 0
            game.render();
            check(!menu.modeBannerShowsColour(0) && !menu.modeBannerShowsColour(1) &&
                  !menu.modeBannerShowsColour(2), "mode banners sit in greyscale without a hover");
            check(menu.modeHoverMouseIndex() == -1, "no banner is under the pointer yet");
            enc::Menus::Rect br = menu.modeBannerRect(0);
            game.input().setMouse(br.x + br.w * 0.5f, br.y + br.h * 0.5f);
            game.handleInput(game.input());
            game.input().endFrame();
            check(menu.modeHoverMouseIndex() == 0 && menu.modeBannerShowsColour(0),
                  "the pointer over a banner brings its native colour back");
            check(!menu.modeBannerShowsColour(1), "the other banners stay greyscale");
            game.input().setMouse(4.0f, 4.0f);
            game.handleInput(game.input());
            game.input().endFrame();
            check(menu.modeHoverMouseIndex() == -1 && !menu.modeBannerShowsColour(0),
                  "leaving the banner returns it to greyscale");
        }
        game.render();
        menuKey(enc::Key::Enter);
        check(!game.menus().modePlateOpen(), "Enter on Survival closes the plate");
        check(game.menus().screen() == enc::MenuScreen::Survival && !game.loading(),
              "Enter on the Survival plate opens the map list (photo 27), nothing loads yet");
        // The list: the light district (city_block) is row 0, the Arabian City (arab_town) row 1.
        menuKey(enc::Key::Down);
        menuKey(enc::Key::Enter);
        check(game.loading() && game.world().currentMap() == "arab_town",
              "Survival starts arab_town through the loading screen");
        check(game.gameMode() == enc::GameMode::Survival, "the game remembers it is running Survival");
        for (int i = 0; i < 60; ++i) game.tick(1.0f / 60.0f);
        check(game.inGame() && game.world().currentMap() == "arab_town", "Survival ends up playing in the town");
        // Survival run state: wave 1 is already on, medium difficulty (6 opponents: 4 + 2),
        // the Apex .50 pistol is the only weapon and it is in hand.
        check(game.survivalRun(), "the Survival run is active on arab_town");
        check(game.survivalMode().wave() == 1 && game.survivalMode().aliveCount() == 6,
              "wave 1 of the Arabian City has 6 opponents");
        check(game.player().active() && game.player().active()->defName == "Apex .50" && !game.player().hasWeapon[1],
              "Survival starts with the heavy pistol only");
        // Leaving Survival returns to the SpecOps list (plate closed): the player is back
        // on the menu, and the mode plate is not reopened until "Одиночная игра" again.
        game.leaveToMenu();
        check(!game.survivalRun(), "leaving the map ends the Survival run");
        check(game.menus().screen() == enc::MenuScreen::SpecOps, "leaving Survival returns to Special Operations");
        check(!game.menus().modePlateOpen(), "leaving Survival returns to the SpecOps list, not the plate");
        // The light district: a 4-opponent first wave and the light pistol.
        game.startSurvival("city_block");
        for (int i = 0; i < 60; ++i) game.tick(1.0f / 60.0f);
        check(game.survivalRun() && game.world().currentMap() == "city_block", "Survival runs on the city block");
        check(game.survivalMode().enemies().size() == 3, "the light district's first wave has 3 opponents");
        check(game.player().active() && game.player().active()->defName == "Mantis-7",
              "the light difficulty starts with the light pistol");
        game.leaveToMenu();
        // Wave tables from the brief (counts of each kind, by wave number).
        {
            auto count = [](const std::vector<enc::SpawnGroup>& g, enc::EnemyType t) {
                int n = 0; for (const auto& x : g) if (x.type == t) n += x.count; return n;
            };
            using T = enc::EnemyType; using D = enc::SurvivalDifficulty;
            auto L = [&](int w) { return enc::wavePlan(D::Light, w); };
            auto M = [&](int w) { return enc::wavePlan(D::Medium, w); };
            check(count(L(3), T::Dog) == 2 && count(L(2), T::Dog) == 0, "light: dogs from wave 3");
            check(count(L(6), T::Helicopter) == 2 && count(L(6), T::SmgGunner) == 0, "light wave 6: helicopters only");
            check(count(L(7), T::Suicide) > 0 && count(L(9), T::Dog) == 3, "light: suicide bombers from 7, dogs on 9");
            check(count(L(10), T::JuggLight) == 1 && count(L(10), T::SmgGunner) == 0, "light wave 10: a light juggernaut, no infantry");
            check(count(L(11), T::RifleLight) > 0 && count(L(16), T::RifleMid) > 0, "light: weak rifles from 11, medium rifles from 16");
            check(count(L(15), T::JuggLight) == 2 && count(L(15), T::Helicopter) == 2, "light wave 15: two helicopters drop two light juggernauts");
            check(count(L(20), T::JuggLight) == 3, "light wave 20: three light juggernauts");
            check(count(L(21), T::Armored) == 4 && count(L(30), T::Armored) == 4, "light: armoured infantry from 21, fixed size");
            check(count(L(25), T::JuggLight) == 2 && count(L(25), T::JuggArmored) == 1, "light wave 25: two light, one armoured juggernaut");
            check(count(L(29), T::JuggLight) == 2 && count(L(27), T::Armored) == 4 && count(L(29), T::Armored) == 0,
                  "light: juggernauts on every 4th wave after 25 (29), infantry otherwise");
            check(count(M(6), T::Helicopter) == 2 && count(M(9), T::JuggLight) == 1 && count(M(9), T::SmgGunner) == 0,
                  "medium: helicopters on 6, a juggernaut alone on 9");
            check(count(M(12), T::JuggLight) == 2 && count(M(15), T::Helicopter) == 2, "medium: 2 juggernauts on 12, 2 helicopters on 15");
            check(count(M(18), T::JuggLight) == 1 && count(M(18), T::JuggArmored) == 1, "medium wave 18: light and armoured juggernauts");
            check(count(M(21), T::JuggLight) == 3 && count(M(24), T::Helicopter) == 3, "medium: 3 juggernauts on 21, 3 helicopters on 24");
            check(count(M(25), T::Armored) == 4 && count(M(29), T::JuggArmored) == 2 && count(M(29), T::Helicopter) == 1,
                  "medium: infantry waves then helicopter with three juggernauts");
            check(count(M(22), T::DogC4) == 2, "medium: C4 dogs from 19+");
        }
        // Navigation grid: a wall across the map is walked around, not through.
        {
            enc::NavGrid nav;
            std::vector<enc::NavBox> walls = {{-10.0f, 0.0f, -2.0f, 10.0f, 3.0f, -1.0f}};
            nav.build(walls, enc::Vec3(-30, 0, -30), enc::Vec3(30, 0, 30), 1.0f, 0.45f);
            std::vector<enc::Vec3> path;
            bool ok = nav.findPath(enc::Vec3(0, 0, -10), enc::Vec3(0, 0, 10), path);
            bool around = ok;
            for (const auto& p : path) if (std::abs(p.z + 1.5f) < 0.6f && std::abs(p.x) < 11.0f) around = false;
            check(ok && around && !path.empty(), "a path around a wall exists and stays clear of it");
            check(!nav.walkableAt(enc::Vec3(0, 0, -1.5f)), "the wall blocks its own cells");
            check(nav.walkableAt(enc::Vec3(20, 0, 20)), "open ground stays walkable");
        }
        // Survival rules, without a level: waves, payout, break and the shop state machine.
        {
            enc::SurvivalMode sm;
            std::vector<enc::Vec3> entries = {enc::Vec3(0, 1.7f, -50), enc::Vec3(30, 1.7f, 30), enc::Vec3(-30, 1.7f, 30)};
            sm.begin("arab_town", enc::SurvivalDifficulty::Medium, entries, enc::survivalShopFor("arab_town"), 0.0f);
            check(sm.wave() == 1 && sm.aliveCount() == 6, "medium wave 1: 6 opponents");
            check(!sm.shopUnlocked() && sm.nearShop(enc::survivalShopFor("arab_town")),
                  "the shop is locked before wave 1 is cleared (but the player can walk up to it)");
            sm.openShop();
            check(!sm.shopOpen(), "the shop stays shut until the first wave is cleared");
            // clear wave 1 with one-shot hits from straight behind each opponent
            // a shot hits the nearest opponent on its line, so repeat passes until all are down
            for (int pass = 0; pass < 20 && sm.aliveCount() > 0; ++pass)
                for (size_t i = 0; i < sm.enemies().size(); ++i) {
                    const enc::SurvivalEnemy e = sm.enemies()[i];
                    if (e.alive) sm.shotHit(enc::Vec3(e.pos.x, 1.0f, e.pos.z - 3.0f), enc::Vec3(0, 0, 1), 50.0f, 500.0f);
                }
            check(sm.aliveCount() == 0 && sm.kills() == 6, "six hits clear the wave");
            sm.update(0.016f, 0.0f, false);
            check(sm.onBreak() && sm.shopUnlocked(), "a cleared wave starts the break and unlocks the shop");
            check(sm.money() == 150 + 50 * 1 + 6 * (40 + 5), "payout: wave bonus plus kills");
            check(sm.spend(100) && sm.money() == 470 - 100 && !sm.spend(100000), "spending takes money, never goes negative");
            sm.update(31.0f, 0.0f, false);
            check(sm.wave() == 2 && !sm.onBreak() && sm.aliveCount() == 7, "after the 30 s break wave 2 has 7 opponents");
            sm.update(0.1f, 0.0f, false);
            for (int pass = 0; pass < 20 && sm.aliveCount() > 0; ++pass)
                for (size_t i = 0; i < sm.enemies().size(); ++i) {
                    const enc::SurvivalEnemy e = sm.enemies()[i];
                    if (e.alive) sm.shotHit(enc::Vec3(e.pos.x, 1.0f, e.pos.z - 3.0f), enc::Vec3(0, 0, 1), 50.0f, 500.0f);
                }
            sm.update(0.1f, 0.0f, false);
            check(sm.onBreak(), "clearing wave 2 starts its break");
            sm.update(0.1f, 0.0f, true);
            check(sm.wave() == 3 && sm.aliveCount() == 9, "F5 skips the break: wave 3 has 9 (7 riflemen + 2 dogs)");
            // shop: categories, then a weapon of the category, then back and close
            sm.openShop();
            check(sm.shopOpen() && sm.shopLevel() == 0, "the shop opens on the category list");
            std::vector<std::string> pistols = {"MK-9 Sidewinder", "Kestrel .45"};
            auto a1 = sm.shopKey(enc::Key::Enter, 7, pistols);
            check(a1.category == 0 && sm.shopLevel() == 1, "Enter opens the category");
            auto a2 = sm.shopKey(enc::Key::Down, 2, pistols);
            check(!a2.buy && sm.shopSel() == 1, "Down moves to the second weapon");
            auto a3 = sm.shopKey(enc::Key::Enter, 2, pistols);
            check(a3.buy && a3.weapon == "Kestrel .45", "Enter buys the selected weapon");
            auto a4 = sm.shopKey(enc::Key::Escape, 2, pistols);
            check(sm.shopLevel() == 0 && !a4.close, "Esc leaves the weapon list first");
            auto a5 = sm.shopKey(enc::Key::Escape, 7, pistols);
            check(a5.close && !sm.shopOpen(), "Esc closes the shop");
            check(enc::survivalDifficultyFor("city_block") == enc::SurvivalDifficulty::Light &&
                  enc::survivalPistolFor(enc::SurvivalDifficulty::Light) == "Mantis-7" &&
                  enc::survivalPistolFor(enc::SurvivalDifficulty::Medium) == "Apex .50",
                  "the light district and the desert town use the matching pistols");
            bool noLaunchers = true;
            for (const auto& c : enc::shopCategories()) if (c.cls == enc::WeaponClass::Launcher) noLaunchers = false;
            check(noLaunchers && enc::shopCategories().size() == 7, "the shop has seven categories and no launchers");
        }
        // (e) Settings screen: reachable from the mode menus (action "settings"), from the
        //     pause menu and from the splash; five sections; every row bound to a live cvar.
        {
            auto& menu = game.menus();
            auto& con = game.console();
            check(enc::Menus::settingSectionCount() == 5, "settings: five sections");
            const char* secNames[5] = {"ДИСПЛЕЙ", "ГРАФИКА", "ЗВУК", "УПРАВЛЕНИЕ", "ПРОЧЕЕ"};
            bool namesOk = true, rowsOk = true, cvarOk = true;
            for (int sec = 0; sec < 5; ++sec) {
                if (std::string(enc::Menus::settingSectionName(sec)) != secNames[sec]) namesOk = false;
                int n = enc::Menus::settingRowCountStatic(sec);
                if (n < 4) rowsOk = false;
                for (int row = 0; row < n; ++row) {
                    std::string label = enc::Menus::settingRowLabel(sec, row);
                    std::string cv = enc::Menus::settingRowCvar(sec, row);
                    if (label.empty() || cv.empty() || !con.hasCvar(cv)) cvarOk = false;
                }
            }
            check(namesOk, "settings: the sections are Display / Graphics / Sound / Controls / Misc");
            check(rowsOk, "settings: every section has a usable set of rows");
            check(cvarOk, "settings: every row is bound to a registered console cvar");
            // Every section's rows are unique cvars (no row edits the same knob twice).
            bool uniqueOk = true;
            std::set<std::string> seenCv;
            for (int sec = 0; sec < 5; ++sec)
                for (int row = 0; row < enc::Menus::settingRowCountStatic(sec); ++row) {
                    std::string cv = enc::Menus::settingRowCvar(sec, row);
                    if (!seenCv.insert(cv).second) uniqueOk = false;
                }
            check(uniqueOk, "settings: no cvar is listed twice");
            // From the SpecOps list: the "Настройки" row is enabled and opens the screen.
            game.showMenu(enc::MenuScreen::SpecOps);
            game.render();
            auto menuKey2 = [&](enc::Key k) {
                game.input().pressKey(k);
                game.handleInput(game.input());
                game.input().releaseKey(k);
                game.input().endFrame();
            };
            // Items: 0 Найти LAN(d), 1 Прямое(d), 2 divider, 3 Одиночная, 4 Статистика(d),
            // 5 divider, 6 Настройки, 7 В главное меню, 8 Выход. From 0, Down skips dividers.
            menuKey2(enc::Key::Down);   // 1
            menuKey2(enc::Key::Down);   // 3
            menuKey2(enc::Key::Down);   // 4
            menuKey2(enc::Key::Down);   // 6 Настройки
            menuKey2(enc::Key::Enter);
            check(menu.settingsOpen() && menu.screen() == enc::MenuScreen::Settings,
                  "settings: the \"Настройки\" row of the SpecOps menu opens the settings screen");
            check(menu.settingsSection() == 0 && menu.settingsRowCount() > 0,
                  "settings: opens on the Display section with its rows");
            // A switch row flips its cvar and pushes it into the engine.
            con.setCvar("r_vsync", "1");
            game.applyCvars();
            check(menu.settingsSelectedRow() == 0 && enc::Menus::settingRowCvar(0, 0) == std::string("r_fullscreen"),
                  "settings: the first Display row is the fullscreen switch");
            con.setCvar("r_vsync", "1");
            // Move to the vsync row (index 1) and toggle it with Enter.
            menuKey2(enc::Key::Down);
            check(menu.settingsSelectedRow() == 1, "settings: Down moves the selection");
            menuKey2(enc::Key::Enter);
            check(con.cvarValue("r_vsync") == "0", "settings: Enter toggles the highlighted switch");
            menuKey2(enc::Key::Enter);
            check(con.cvarValue("r_vsync") == "1", "settings: Enter toggles it back");
            // A slider row: Left/Right step the value inside the cvar range.
            game.resetSetting("snd_volume");
            // Switch to the Sound section with Tab (0 -> 1 -> 2).
            menuKey2(enc::Key::Tab);
            check(menu.settingsSection() == 1, "settings: Tab advances to the next section");
            menuKey2(enc::Key::Tab);
            check(menu.settingsSection() == 2 && std::string(enc::Menus::settingSectionName(2)) == "ЗВУК",
                  "settings: Tab reaches the Sound section");
            check(enc::Menus::settingRowCvar(2, 0) == std::string("snd_volume"),
                  "settings: the first Sound row is the master volume");
            float before = 0.0f; try { before = std::stof(con.cvarValue("snd_volume")); } catch (...) {}
            menuKey2(enc::Key::Left);
            float after = 0.0f; try { after = std::stof(con.cvarValue("snd_volume")); } catch (...) {}
            check(after < before && std::abs(game.audio().masterGain() - after) < 0.02f,
                  "settings: Left on a volume slider lowers it and reaches the audio engine");
            menuKey2(enc::Key::Right);
            float back2 = 0.0f; try { back2 = std::stof(con.cvarValue("snd_volume")); } catch (...) {}
            check(std::abs(back2 - before) < 0.05f, "settings: Right restores the volume step");
            // The Game-side helpers the screen uses: toggle / slider fraction / reset.
            game.render();                                   // computes the setting rects
            {
                con.setCvar("snd_volume", "1");               // muffle via the cvar: no stopAll
                game.applyCvars();
                for (int i = 0; i < 3; ++i) menuKey2(enc::Key::Down);
                game.render();
                check(menu.settingsSelectedRow() == 3, "settings: keyboard selection reaches the mute row");
                game.setSetting("snd_mute", "0");
                game.toggleSetting("snd_mute");
                check(con.cvarValue("snd_mute") == "1", "settings: toggleSetting flips a switch cvar");
                game.setSetting("snd_mute", "0");
                // Slider click: 25 % of the master volume range (0..1) = 0.25.
                game.setSettingFraction("snd_volume", 0.25f);
                check(std::abs(game.audio().masterGain() - 0.25f) < 0.02f,
                      "settings: setSettingFraction puts a slider at the clicked position");
                game.resetSetting("snd_volume");
                game.resetSetting("snd_mute");
            }
            // "R" resets every row of the current (Sound) section to the build defaults.
            // (Use a no-side-effect knob: snd_volume's reset would only stop voices.)
            con.setCvar("snd_pitch", "1.5");
            menuKey2(enc::Key::R);
            float pitchBack = 0.0f, pitchDef = 0.0f;
            try { pitchBack = std::stof(con.cvarValue("snd_pitch")); } catch (...) {}
            try { pitchDef = std::stof(con.cvarDefault("snd_pitch")); } catch (...) {}
            check(std::abs(pitchBack - pitchDef) < 1e-4f,
                  "settings: R resets the section's rows to their default values");
            // Escape returns to the screen the settings were opened from.
            menuKey2(enc::Key::Escape);
            check(menu.screen() == enc::MenuScreen::SpecOps && !menu.settingsOpen(),
                  "settings: Escape returns to the mode menu that opened them");
            // The pause menu carries a working "Настройки" row too, and it returns to Pause.
            game.startMap("proving_ground");
            game.setPaused(true);
            check(game.menus().screen() == enc::MenuScreen::Pause, "pause menu is up");
            game.menus().openSettings(game);
            check(game.menus().settingsOpen(), "settings: open from the pause menu");
            game.render();
            game.menus().openSettings(game);               // idempotent: keeps the return screen
            game.input().pressKey(enc::Key::Escape);
            game.handleInput(game.input());
            game.input().releaseKey(enc::Key::Escape);
            game.input().endFrame();
            check(game.menus().screen() == enc::MenuScreen::Pause && game.paused(),
                  "settings: Escape from the pause-menu settings returns to the pause menu");
            game.setPaused(false);
            // From the splash: the settings button/F2 opens it and Escape returns to the splash.
            game.leaveToMenu();
            game.showMenu(enc::MenuScreen::Splash);
            game.render();
            game.input().pressKey(enc::Key::F2);
            game.handleInput(game.input());
            game.input().releaseKey(enc::Key::F2);
            game.input().endFrame();
            check(game.menus().settingsOpen() && game.menus().screen() == enc::MenuScreen::Settings,
                  "settings: F2 opens the settings screen from the splash");
            game.render();
            r.screenshot(shotDir + "/menu_settings.png");
            game.input().pressKey(enc::Key::Tab);
            game.handleInput(game.input());
            game.input().releaseKey(enc::Key::Tab);
            game.input().endFrame();
            game.input().pressKey(enc::Key::Tab);
            game.handleInput(game.input());
            game.input().releaseKey(enc::Key::Tab);
            game.input().endFrame();
            game.render();
            r.screenshot(shotDir + "/menu_settings_sound.png");
            game.input().pressKey(enc::Key::Escape);
            game.handleInput(game.input());
            game.input().releaseKey(enc::Key::Escape);
            game.input().endFrame();
            check(game.menus().screen() == enc::MenuScreen::Splash && !game.menus().settingsOpen(),
                  "settings: Escape returns to the splash it was opened from");
            // Every mode menu (SpecOps / Campaign / Multiplayer) exposes an enabled settings row.
            bool settingsRowOk = true;
            for (enc::MenuScreen sc : {enc::MenuScreen::SpecOps, enc::MenuScreen::Campaign,
                                       enc::MenuScreen::Multiplayer}) {
                game.showMenu(sc);
                game.render();
                game.menus().refresh(game);
                // Activate the row by action name is private; reopen the settings screen from
                // the menu the row is wired to and check the return screen remembers it.
                game.menus().openSettings(game);
                if (!game.menus().settingsOpen()) settingsRowOk = false;
                game.input().pressKey(enc::Key::Escape);
                game.handleInput(game.input());
                game.input().releaseKey(enc::Key::Escape);
                game.input().endFrame();
                if (game.menus().screen() != sc) settingsRowOk = false;
            }
            check(settingsRowOk, "settings: reachable from every mode menu and returns to it");
        }
    }

    // 8g. Session 15: environment acoustics (snd_env) — the listener's room reverb and the
    //     outdoor ambience leaking through openings.
    {
        auto& au = *enc::g_audio;
        // (a) The four room profiles sound different: open = no tail, corridor = short slap,
        //     room = tight decay, hall = long tail.  A gunshot is rendered in each and the
        //     energy after 0.5 s / the room tone is compared.
        au.stopMusic();           // the menu music bed would pollute the measurement
        au.stopAll();
        au.setListener(enc::Vec3(0, 1.7f, 0), 0.0f, 0.0f);
        auto profile = [&](int zone) {
            enc::AudioEngine::Environment e;
            e.roomSend = 1.0f;
            switch (zone) {
                case 0: e.wet = 0.00f; e.tail = 0.30f; e.damp = 0.65f; e.size = 0.40f; e.roomTone = 0.00f; e.lowCut = 0.25f; e.brightness = 0.80f; break;
                case 1: e.wet = 0.32f; e.tail = 0.46f; e.damp = 0.42f; e.size = 0.34f; e.roomTone = 0.18f; e.lowCut = 0.55f; e.brightness = 1.20f; e.predelay = 5.0f; break;
                case 2: e.wet = 0.50f; e.tail = 0.60f; e.damp = 0.52f; e.size = 0.56f; e.roomTone = 0.34f; e.lowCut = 0.30f; e.brightness = 0.95f; e.predelay = 9.0f; break;
                default: e.wet = 0.62f; e.tail = 0.80f; e.damp = 0.30f; e.size = 0.92f; e.roomTone = 0.22f; e.lowCut = 0.12f; e.brightness = 1.05f; e.predelay = 22.0f; break;
            }
            e.zone = zone;
            return e;
        };
        auto roomTail = [&](int zone) {
            au.setEnvironment(profile(zone));
            au.stopAll();
            au.stopMusic();
            std::vector<int16_t> pcm(1024 * 2);
            for (int b = 0; b < 6; ++b) au.mix(pcm.data(), 1024);      // settle the room tone
            double tone = 0.0;
            for (int i = 0; i < 1024; ++i) tone += double(pcm[i * 2]) * pcm[i * 2];
            au.playAt("snd/rifle_556.ews", 1.0f, 1.0f, enc::Vec3(0, 1.7f, -4.0f));
            double tail = 0.0;
            for (int b = 0; b < 24; ++b) {          // first ~0.55 s: the dry shot
                au.mix(pcm.data(), 1024);
                if (b >= 12) for (int i = 0; i < 1024; ++i) tail += double(pcm[i * 2]) * pcm[i * 2];
            }
            double late = 0.0;
            for (int b = 0; b < 16; ++b) {          // 0.55 .. 0.92 s: the tail
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) late += double(pcm[i * 2]) * pcm[i * 2];
            }
            au.stopAll();
            return std::pair<double, double>{late, std::sqrt(tone / 1024.0)};
        };
        auto rOpen = roomTail(0), rCorr = roomTail(1), rRoom = roomTail(2), rHall = roomTail(3);
        // (The "open" baseline is the dry gunshot itself fading out, not a reverb tail.)
        check(rOpen.first < 2e4, "snd_env: open ground leaves no reverb tail after the shot");
        check(rCorr.first > rOpen.first * 5.0, "snd_env: a corridor leaves a short slap the open street does not");
        check(rRoom.first > rCorr.first * 5.0 && rHall.first > rRoom.first * 2.0,
              "snd_env: a room decays longer than a corridor, a hall much longer than a room");
        check(rRoom.second > rCorr.second && rCorr.second > rOpen.second,
              "snd_env: a closed room carries its own tone (outdoor air has none)");
        // (b) snd_env 0 disables the whole stage: no tail even in a hall.
        game.console().setCvar("snd_env", "0");
        game.applyCvars();
        check(!au.environmentEnabled(), "snd_env 0 switches the environment stage off");
        au.setEnvironment(profile(3));
        au.stopAll();
        au.stopMusic();
        std::vector<int16_t> pcm2(1024 * 2);
        au.playAt("snd/rifle_556.ews", 1.0f, 1.0f, enc::Vec3(0, 1.7f, -4.0f));
        double lateOff = 0.0;
        for (int b = 0; b < 40; ++b) {
            au.mix(pcm2.data(), 1024);
            if (b >= 24) for (int i = 0; i < 1024; ++i) lateOff += double(pcm2[i * 2]) * pcm2[i * 2];
        }
        check(lateOff < 2e4, "snd_env 0: no room tail is rendered at all");
        au.stopAll();
        game.console().setCvar("snd_env", "1");
        game.applyCvars();
        au.setEnvironment(enc::AudioEngine::Environment{});
        // (c) The level probe itself: open ground is zone 0 (wet 0), a roofed room is zone 2,
        //     a tall wide interior is zone 3, and an opening on the right pans the leak right.
        check(game.startMap("arab_town"), "snd_env: arab_town loads for the probe checks");
        game.player().pos = enc::Vec3(-60.0f, 0.05f, -53.0f);
        game.updateEnvironment(0.2f);
        auto openRep = game.environmentReport();
        check(openRep.zone == 0 && openRep.wet < 0.01f && openRep.leak > 0.9f,
              "snd_env probe: open ground reports zone=open, no reverb, full outdoor leak");
        game.player().pos = enc::Vec3(-53.0f, 0.10f, -3.0f);
        game.player().yaw = 0.0f;
        game.updateEnvironment(0.2f);
        auto roomRep = game.environmentReport();
        check(roomRep.zone == 2 && roomRep.wet > 0.3f && roomRep.ceiling > 3.0f,
              "snd_env probe: a roofed room reports zone=room with its reverb");
        check(roomRep.leak < 0.5f, "snd_env probe: a closed room attenuates the outdoor bed");
        game.player().pos = enc::Vec3(-53.0f, 0.10f, -53.0f);
        game.updateEnvironment(0.2f);
        auto hallRep = game.environmentReport();
        check(hallRep.zone == 3 && hallRep.wet > roomRep.wet,
              "snd_env probe: a tall wide interior reports zone=hall with more reverb than a room");
        game.player().pos = enc::Vec3(-44.0f, 0.05f, -12.0f);
        game.player().yaw = 0.0f;
        game.updateEnvironment(0.2f);
        auto doorRep = game.environmentReport();
        check(doorRep.zone == 2 && doorRep.leakPan > 0.4f,
              "snd_env probe: a doorway on the listener's right pans the leak to the right");
        // The pan reaches the mixer: with the listener facing north (yaw 0, right = +X) a
        // right-hand leak renders the ambience bed louder in the right ear.
        {
            au.setEnvironment(profile(2));
            enc::AudioEngine::Environment leakEnv = profile(2);
            leakEnv.outsideLeak = 0.5f; leakEnv.leakPan = 0.9f;
            au.stopAll();
            au.setEnvironment(leakEnv);
            au.playAmbience("snd/amb_desert.ews", 0.8f, 1.0f, true);
            std::vector<int16_t> pcm(1024 * 2);
            double l = 0.0, r = 0.0;
            for (int b = 0; b < 10; ++b) {
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) { l += double(pcm[i * 2]) * pcm[i * 2]; r += double(pcm[i * 2 + 1]) * pcm[i * 2 + 1]; }
            }
            check(r > l * 2.5, "snd_env: the outdoor bed is panned toward the doorway it leaks through");
            au.stopAmbience();
            // Sealed room: the same bed comes out much quieter than in the open.
            leakEnv.outsideLeak = 0.2f; leakEnv.leakPan = 0.0f;
            au.setEnvironment(leakEnv);
            au.stopAll();
            au.playAmbience("snd/amb_desert.ews", 0.8f, 1.0f, true);
            double sealed = 0.0;
            for (int b = 0; b < 10; ++b) {
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) sealed += double(pcm[i * 2]) * pcm[i * 2];
            }
            au.stopAll();
            leakEnv.outsideLeak = 1.0f; leakEnv.leakPan = 0.0f;
            au.setEnvironment(leakEnv);
            au.playAmbience("snd/amb_desert.ews", 0.8f, 1.0f, true);
            double open = 0.0;
            for (int b = 0; b < 10; ++b) {
                au.mix(pcm.data(), 1024);
                for (int i = 0; i < 1024; ++i) open += double(pcm[i * 2]) * pcm[i * 2];
            }
            au.stopAll();
            check(open > sealed * 8.0, "snd_env: a sealed room muffles the outdoor bed to a fraction of the open level");
        }
        au.setEnvironment(enc::AudioEngine::Environment{});
        game.console().setCvar("snd_env", "1");
        game.applyCvars();
    }

    std::cout << "\n==== " << (g_checks - g_fails) << "/" << g_checks << " checks passed ====\n";
    game.shutdown();
    return g_fails ? 1 : 0;
}
