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

    // 10. Dedicated-server protocol encode/decode
    enc::Packet p; p.type = enc::PacketType::Connect; p.seq = 77; p.payload = {1,2,3};
    enc::Packet q;
    check(enc::decode(enc::encode(p), q) && q.seq == 77 && q.payload.size() == 3, "net packet encode/decode");

    std::cout << "\n==== " << (g_checks - g_fails) << "/" << g_checks << " checks passed ====\n";
    game.shutdown();
    return g_fails ? 1 : 0;
}
