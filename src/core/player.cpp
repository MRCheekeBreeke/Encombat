#include "player.hpp"
#include "world.hpp"
#include "particles.hpp"
#include "ballistics.hpp"
#include "audio.hpp"
#include "renderer.hpp"
#include "model.hpp"
#include "texture.hpp"
#include "physics.hpp"
#include "globals.hpp"

namespace enc {

float Player::eyeHeight() const {
    switch (stance) {
        case Stance::Stand: return 1.68f;
        case Stance::Crouch: return 1.10f;
        case Stance::Prone: return 0.42f;
    }
    return 1.68f;
}

float Player::stanceHeight(Stance s) {
    switch (s) {
        case Stance::Stand: return 1.80f;
        case Stance::Crouch: return 1.15f;
        case Stance::Prone: return 0.60f;
    }
    return 1.80f;
}

float Player::stanceHeight() const { return stanceHeight(stance); }

bool Player::fitsAt(World& world, Stance s) const {
    return !world.overlapsSolid(pos, 0.34f, stanceHeight(s));
}

Camera Player::camera() const {
    Camera c;
    c.pos = pos + Vec3(0, eyeBlend + landDip, 0);
    c.yaw = yaw + recoilYaw;
    c.pitch = clampf(pitch + recoilPitch, -1.45f, 1.45f);
    // cl_thirdperson: pull the camera back along the view ray (shoulder offset so the
    // weapon and body stay visible). ADS forces first person so aiming stays usable.
    if (thirdPerson && adsBlend < 0.5f) {
        Vec3 fwd = c.forward();
        Vec3 right = c.right();
        float dist = 2.6f;
        c.pos -= fwd * dist;
        c.pos += right * 0.55f;
        c.pos.y += 0.25f;
    }
    // ADS narrows the field of view; a magnified optic narrows it further by its zoom
    // factor, and sprinting widens it slightly (speed sensation). The base FOV comes from
    // the cl_fov / cl_fovscale cvars (Game::applyCvars) and r_zoom scales the whole image.
    float baseFov = this->baseFov;
    float adsFov = baseFov / std::max(1.0f, scopeZoom());
    // Red dots / iron sights keep a mild 1.25x-like squeeze so aiming still feels tighter.
    float mild = 0.86f;
    c.fov = lerpf(lerpf(baseFov, baseFov * mild, adsBlend), adsFov, adsBlend * (scopeZoom() > 1.05f ? 1.0f : 0.0f))
          + sprintFovBlend * 6.0f;
    c.fov /= clampf(zoomFov, 0.3f, 4.0f);
    return c;
}

void Player::startDraw(bool moduleSwap) {
    drawAnimT = 0.0f;
    moduleSwapAnim = moduleSwap;
    idleTime = 0.0f;
    inspectTimer = 0.0f;
}

void Player::giveWeapon(const WeaponInstance& w, int slot) {
    int s = slot;
    if (s < 0 || s > 1) {
        s = !hasWeapon[0] ? 0 : (!hasWeapon[1] ? 1 : activeSlot);
    }
    slots[s] = w;                 // distinct instance: magAmmo comes ONLY from w
    hasWeapon[s] = true;
    activeSlot = s;
    reloadTimer = 0; reloading = false;
    underbarrelActive = false;
    moduleReloading = false; moduleReloadTimer = 0; moduleCooldown = 0;
    moduleReloadStart = moduleReloadEnd = moduleReloadBolt = false;
    moduleInit = false;
    startDraw(false);
}

void Player::switchWeapon() {
    if (!hasWeapon[0] && !hasWeapon[1]) return;
    activeSlot = 1 - activeSlot;
    reloadTimer = 0; reloading = false;
    ads = false;
    underbarrelActive = false;          // the other gun starts on its own trigger
    moduleReloading = false; moduleReloadTimer = 0; moduleCooldown = 0;
    moduleReloadStart = moduleReloadEnd = moduleReloadBolt = false;
    moduleInit = false;
    switchSoundTimer = 0.05f;
    startDraw(false);
}

// ---- underbarrel module supply ------------------------------------------------------
// Each module draws from its OWN ammo pool (12ga shells, 40mm grenades, flamer fuel),
// kept in Player::reserve under its own name so it never eats the host weapon's ammo.
const char* Player::moduleAmmoName(const AttachmentDef* m) const {
    if (!m) return "";
    if (m->underbarrel == "shotgun") return "12ga";
    if (m->underbarrel == "grenade") return "40mm";
    if (m->underbarrel == "flamethrower") return "flamer";
    return "";
}

int Player::moduleMagSize(const AttachmentDef* m) const {
    if (!m) return 0;
    if (m->underbarrel == "shotgun") return 4;
    if (m->underbarrel == "grenade") return 2;
    if (m->underbarrel == "flamethrower") return 100;   // fuel units, ~0.9 units per burst
    return 0;
}

void Player::syncModuleAmmo(const WeaponLibrary& lib) {
    const AttachmentDef* m = underbarrelModule(lib);
    if (!m) { moduleCap = 0; wModuleAmmo = 0; return; }
    int cap = moduleMagSize(m);
    moduleCap = cap;
    if (reserve.find(moduleAmmoName(m)) == reserve.end())
        reserve[moduleAmmoName(m)] = (m->underbarrel == "flamethrower") ? 400 : (m->underbarrel == "shotgun" ? 24 : 8);
    if (wModuleAmmo <= 0 && !moduleReloading) wModuleAmmo = std::min(cap, reserve[moduleAmmoName(m)]);
}

bool Player::reloadModule(const WeaponLibrary& lib, AudioEngine& audio) {
    const AttachmentDef* m = underbarrelModule(lib);
    if (!m || moduleReloading) return false;
    int cap = moduleMagSize(m);
    if (wModuleAmmo >= cap) return false;
    const char* nm = moduleAmmoName(m);
    int& pool = reserve[nm];
    if (pool <= 0) return false;
    moduleReloading = true;
    moduleReloadTimer = (m->underbarrel == "shotgun") ? 1.9f : (m->underbarrel == "grenade" ? 2.2f : 1.6f);
    moduleReloadLen = moduleReloadTimer;
    moduleReloadStart = moduleReloadEnd = moduleReloadBolt = true;
    (void)audio;
    return true;
}

bool Player::reload(const WeaponLibrary& lib) {
    WeaponInstance* w = active();
    if (!w || reloading) return false;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return false;
    int mag = lib.effective(*w).magSize;
    if (w->magAmmo >= mag) return false;
    int& res = reserve[d->ammoName];
    if (res <= 0) return false;
    // Tactical reload: there is still a round in the chamber (magAmmo > 0), so the reload
    // is a plain magazine swap - no bolt rack, and slightly quicker.  An empty magazine
    // forces the full cycle (rack the bolt after the new mag goes in).
    reloadTactical = w->magAmmo > 0;
    reloading = true;
    reloadTimer = reloadTactical ? d->reloadTime * 0.80f : d->reloadTime;
    reloadAnimLen = reloadTimer;
    idleTime = 0.0f;
    inspectTimer = 0.0f;
    // Reload sounds fire from update() at the right moments (mag out / mag in / bolt rack).
    reloadStartSound = true;
    reloadEndSound = true;
    reloadBoltSound = !reloadTactical;
    return true;
}

void Player::takeDamage(float amount, float now, ParticleSystem* fx) {
    health -= amount;
    lastDamageTime = now;
    damageFlash = std::min(1.0f, damageFlash + amount / 45.0f);
    if (fx) {
        fx->screenEffect("tex/blood.etx", randf(0.15f,0.85f), randf(0.15f,0.85f), randf(0.25f,0.65f), 2.0f, Color(0.75f,0.03f,0.03f,0.85f));
        fx->screenEffect("tex/blood.etx", 0.5f, 0.5f, 1.6f, 0.45f, Color(0.55f,0.0f,0.0f,0.35f));
    }
    if (health <= 0) {
        health = maxHealth;
        deaths++;
        if (fx) fx->screenEffect("tex/blood.etx", 0.5f, 0.5f, 2.0f, 1.8f, Color(0.5f,0,0,0.75f));
    }
}

void Player::fireModule(const WeaponLibrary& lib, Ballistics& ball, ParticleSystem* fx, AudioEngine& audio) {
    const AttachmentDef* m = underbarrelModule(lib);
    if (!m) return;
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    Vec3 muzzle = c.pos + fwd * 0.50f + right * (adsBlend > 0.5f ? 0.0f : 0.14f) - up * 0.16f;
    if (wModuleAmmo <= 0) return;
    wModuleAmmo -= 1;              // one shell / grenade / fuel tick per trigger pull
    moduleCooldown = (m->underbarrel == "flamethrower") ? 0.11f : 0.85f;
    if (m->underbarrel == "shotgun") {
        for (int i = 0; i < 8; ++i) {
            Vec3 dir = glm::normalize(fwd + right * randf(-0.06f, 0.06f) + up * randf(-0.06f, 0.06f));
            AmmoType a; a.name = "12/70"; a.caliberMM = 18.5f; a.muzzleVelocity = 400.0f;
            a.massGrams = 32.0f; a.dragCoeff = 0.004f; a.damage = 15.0f;
            ball.fire(muzzle, dir, a, id);
        }
        audio.play("snd/shotgun.ews", 0.9f, 0.86f);
        recoilPitch += 0.045f;
    } else if (m->underbarrel == "grenade") {
        // 40 mm low-pressure grenade: a REAL ballistic grenade, not a bullet. It leaves the
        // tube slowly, arcs under gravity, bounces off geometry and detonates on its fuse
        // (see Ballistics::launch / Game::onExplosion for the blast).
        AmmoType a; a.name = "40mm"; a.caliberMM = 40.0f; a.muzzleVelocity = 74.0f;
        a.massGrams = 230.0f; a.dragCoeff = 0.0045f; a.damage = 95.0f;
        Vec3 dir = (adsBlend > 0.5f) ? fwd : glm::normalize(fwd + up * 0.035f);
        ball.launch(muzzle, dir, a, id, ProjectileKind::Grenade, 5.0f, 95.0f, 3.2f, false, false, false);
        audio.play("snd/gl_fire.ews", 0.85f, randf(0.95f, 1.05f));
        recoilPitch += 0.06f;
        if (fx) for (int i = 0; i < 8; ++i)
            fx->spawn(ParticleKind::Smoke, muzzle + fwd * 0.1f, fwd * randf(0.5f, 3.0f) + Vec3(randf(-0.6f, 0.6f), randf(0, 0.8f), randf(-0.6f, 0.6f)), 0.6f);
    } else {   // flamethrower
        for (int i = 0; i < 3; ++i) {
            Vec3 dir = glm::normalize(fwd + right * randf(-0.05f, 0.05f) + up * randf(-0.03f, 0.06f));
            AmmoType a; a.name = "flame"; a.caliberMM = 0.0f; a.muzzleVelocity = 24.0f;
            a.massGrams = 10.0f; a.dragCoeff = 0.02f; a.damage = 18.0f;
            ball.fire(muzzle, dir, a, id);
        }
        if (fx) for (int i = 0; i < 5; ++i)
            fx->spawn(ParticleKind::Fire, muzzle + fwd * randf(0.2f, 1.2f), fwd * randf(6, 14) + Vec3(randf(-1,1), randf(0,1.5f), randf(-1,1)), 0.8f);
        audio.play("snd/flamer.ews", 0.55f, 0.9f);
        recoilPitch += 0.012f;
    }
    if (fx && m->underbarrel != "flamethrower") fx->spawnMuzzleFlash(muzzle, fwd);
    bobPhase += 0.5f;
}

void Player::fire(const WeaponLibrary& lib, Ballistics& ball, ParticleSystem* fx, AudioEngine& audio, float now) {
    (void)now;
    WeaponInstance* w = active();
    if (!w || reloading || fireCooldown > 0) return;
    // A grenade in the hand occupies it: no trigger work until the throw (or the bang).
    if (grenadeHeld) return;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;
    // Key "3" switched the trigger to the underbarrel module: fire that instead of the
    // host weapon until the player switches back.
    if (underbarrelActive) {
        const AttachmentDef* m = underbarrelModule(lib);
        if (m) {
            if (moduleReloading || moduleCooldown > 0) return;
            if (wModuleAmmo > 0) { fireModule(lib, ball, fx, audio); return; }
            // dry module: click, then reload from its own reserve pool (if any)
            audio.play("snd/dry_fire.ews", 0.7f, randf(0.96f, 1.04f));
            reloadModule(lib, audio);
            return;
        }
        underbarrelActive = false;
    }
    if (w->magAmmo <= 0) {
        audio.play("snd/dry_fire.ews", 0.7f, randf(0.96f, 1.04f));
        reload(lib);
        return;
    }
    w->magAmmo--;
    fireCooldown = 60.0f / float(d->fireRateRPM);
    // cl_autoreload: an emptied magazine starts reloading without another trigger pull.
    if (autoReload && w->magAmmo == 0 && !reloading) reload(lib);
    fireAnimT = 0.0f;
    idleTime = 0.0f;
    inspectTimer = 0.0f;
    WeaponLibrary::Effective eff = lib.effective(*w);
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    Vec3 muzzle = c.pos + fwd * 0.55f + right * (adsBlend > 0.5f ? 0.0f : 0.16f) - up * 0.12f;
    float spread = lerpf(eff.spread, eff.adsSpread, adsBlend) * (sprinting ? 2.2f : 1.0f)
                 * (stance == Stance::Prone ? 0.7f : (stance == Stance::Crouch ? 0.85f : 1.0f))
                 * (breathHold > 0.0f ? 0.15f : 1.0f);   // hold_breath: steady aim

    // ---- launchers: the trigger launches real ballistic ordnance (grenade / rocket) ------
    if (d->fireMode == "projectile" || d->cls == WeaponClass::Launcher) {
        const WeaponDef* src = lib.projectileSource(*d);
        AmmoType a = src ? src->ammo : d->ammo;
        a.muzzleVelocity *= eff.velocityMult;
        float radius = d->explosionRadius > 0.0f ? d->explosionRadius : (src ? src->explosionRadius : 4.0f);
        float damage = a.damage > 1.0f ? a.damage : 120.0f;
        bool flash = (d->fireMode == "flash");
        bool rocket = (d->fireMode == "rocket");
        // Low-pressure grenade launchers (M203/XM-25 style) reach further than the 74 m/s
        // underbarrel tube but still arc noticeably at range.
        if (!rocket && d->fireMode == "grenade" && a.muzzleVelocity < 60.0f) a.muzzleVelocity = 76.0f;
        float fuse = rocket ? -1.0f : 3.4f;
        Vec3 dir = fwd;
        if (!rocket && adsBlend < 0.5f) dir = glm::normalize(fwd + up * 0.02f);
        ball.launch(muzzle, dir, a, id, rocket ? ProjectileKind::Rocket : ProjectileKind::Grenade,
                    radius, damage, fuse, flash, rocket, rocket);
        std::string snd = "snd/gl_fire.ews";
        if (rocket) snd = "snd/rocket_launch.ews";
        else if (flash) snd = "snd/gl_fire.ews";
        audio.play(snd, eff.suppressed ? 0.5f : 0.95f, randf(0.95f, 1.05f));
        if (rocket) audio.playAt("snd/amb_flamer.ews", 0.35f, 1.0f, muzzle, false);
        if (fx) {
            fx->spawnMuzzleFlash(muzzle, fwd);
            // Backblast / launch smoke blowing backwards out of the tube.
            for (int i = 0; i < 10; ++i)
                fx->spawn(ParticleKind::Smoke, muzzle, -fwd * randf(1.5f, 6.0f) + Vec3(randf(-1.2f, 1.2f), randf(-0.2f, 1.0f), randf(-1.2f, 1.2f)), 0.8f);
        }
        recoilPitch += eff.recoil > 0.0f ? eff.recoil : (rocket ? 0.05f : 0.035f);
        recoilYaw += randf(-0.008f, 0.008f);
        bobPhase += 1.2f;
        return;
    }

    // ---- ordinary firearms: hitscan-style pellets with spread + ballistic drops ---------
    for (int i = 0; i < d->pellets; ++i) {
        Vec3 dir = fwd + right * randf(-spread, spread) + up * randf(-spread, spread);
        AmmoType a = d->ammo;
        a.muzzleVelocity *= eff.velocityMult;
        ball.fire(muzzle, dir, a, id);
    }
    if (fx) fx->spawnMuzzleFlash(muzzle, fwd);
    if (onMuzzleFlash) onMuzzleFlash(muzzle);
    if (eff.suppressed) audio.play("snd/suppressed.ews", 0.75f, randf(0.95f, 1.05f));
    else audio.play(d->sound, 0.85f, randf(0.95f, 1.05f));
    recoilPitch += eff.recoil * (adsBlend > 0.5f ? 0.65f : 1.0f);
    recoilYaw += randf(-eff.recoil * 0.35f, eff.recoil * 0.35f);
    bobPhase += 0.9f;
}

void Player::throwGrenade(bool flash, ParticleSystem* fx) {
    if (flash ? flashCount <= 0 : fragCount <= 0) return;
    if (flash) flashCount--; else fragCount--;
    Camera c = camera();
    Grenade g;
    g.pos = c.pos + c.forward() * 0.6f;
    g.vel = c.forward() * 15.0f + Vec3(0, 3.0f, 0);
    g.angVel = Vec3(randf(-8,8), randf(-8,8), randf(-8,8));
    g.flash = flash;
    g.fuse = flash ? 1.8f : 2.5f;
    extern std::vector<Grenade>* g_grenades;   // defined in game.cpp (same namespace enc)
    if (g_grenades) g_grenades->push_back(g);
    // A thrown grenade leaves a puff of dust, not a muzzle flash: the old call lit the
    // whole view up for a frame like a rifle shot.
    if (fx) fx->spawn(ParticleKind::Smoke, g.pos, c.forward() * 0.6f + Vec3(0, 0.2f, 0), 0.45f);
    if (g_audio) g_audio->play("snd/pin_pull.ews", 0.7f, randf(0.95f, 1.05f));
}

bool Player::startGrenadeHold(bool flash) {
    if (grenadeHeld) return true;
    if (flash ? flashCount <= 0 : fragCount <= 0) return false;
    if (reloading || moduleReloading) return false;   // hands are busy with a magazine
    grenadeHeld = true;
    grenadeHeldFlash = flash;
    grenadeHoldT = 0.0f;
    cookFuse = flash ? 1.8f : 2.5f;
    idleTime = 0.0f;
    inspectTimer = 0.0f;
    // Pin pulled: no gunfire, no toggle chatter while the hand holds a live grenade.
    if (g_audio) g_audio->play("snd/pin_pull.ews", 0.7f, randf(0.95f, 1.05f));
    return true;
}

void Player::releaseGrenade(ParticleSystem* fx) {
    if (!grenadeHeld) return;
    bool flash = grenadeHeldFlash;
    // The fuse keeps running after the throw: a grenade cooked in the hand detonates at
    // whatever is left of its fuse, so holding it long makes the throw arrive "hot".
    float fuse = std::max(0.05f, cookFuse);
    grenadeHeld = false;
    grenadeHoldT = 0.0f;
    cookFuse = 0.0f;
    if (flash ? flashCount <= 0 : fragCount <= 0) return;
    if (flash) flashCount--; else fragCount--;
    Camera c = camera();
    Grenade g;
    g.pos = c.pos + c.forward() * 0.6f;
    g.vel = c.forward() * 15.0f + Vec3(0, 3.0f, 0);
    g.angVel = Vec3(randf(-8,8), randf(-8,8), randf(-8,8));
    g.flash = flash;
    g.fuse = fuse;
    extern std::vector<Grenade>* g_grenades;   // defined in game.cpp (same namespace enc)
    if (g_grenades) g_grenades->push_back(g);
    if (fx) fx->spawn(ParticleKind::Smoke, g.pos, c.forward() * 0.6f + Vec3(0, 0.2f, 0), 0.45f);
    if (g_audio) g_audio->play("snd/melee.ews", 0.55f, randf(0.95f, 1.05f));
}

void Player::update(float dt, float now, Input& input, World& world,
                    const WeaponLibrary& lib, ParticleSystem* fx, Ballistics& ball,
                    AudioEngine& audio, bool allowInput) {
    fireCooldown = std::max(0.0f, fireCooldown - dt);
    fireAnimT += dt;
    viewTime += dt;
    damageFlash = std::max(0.0f, damageFlash - dt * 1.4f);
    recoilPitch = lerpf(recoilPitch, 0.0f, std::min(1.0f, dt * 9.0f));
    recoilYaw = lerpf(recoilYaw, 0.0f, std::min(1.0f, dt * 9.0f));
    meleeTimer = std::max(0.0f, meleeTimer - dt);
    moduleCooldown = std::max(0.0f, moduleCooldown - dt);
    breathHold = std::max(0.0f, breathHold - dt);
    // --- view-model one-shot clips and the idle -> inspect timer -----------------------
    if (drawAnimT >= 0.0f) {
        drawAnimT += dt;
        if (drawAnimT > 0.60f) { drawAnimT = -1.0f; moduleSwapAnim = false; }
    }
    if (inspectTimer > 0.0f) {
        inspectTimer -= dt;
        if (inspectTimer < 0.0f) inspectTimer = 0.0f;
    }
    // Any action at all breaks the idle pose: moving, aiming, sprinting or a jump.
    if (glm::length(Vec2(vel.x, vel.z)) > 0.6f || ads || sprinting || !onGround) {
        idleTime = 0.0f;
        inspectTimer = 0.0f;
    }
    // Idle clock: resets on any action, and once it passes 14 s the gun is inspected.
    idleTime += dt;
    if (idleTime > 14.0f && inspectTimer <= 0.0f && !reloading && !grenadeHeld && meleeTimer <= 0.0f && drawAnimT < 0.0f) {
        inspectTimer = 2.0f;
        idleTime = 0.0f;   // the next inspect needs another 14 s of quiet
    }
    // --- grenade in the hand: releasing G/Q throws it (checked before the cook tick so the
    //     throw always wins the frame the button comes up); the fuse burns down meanwhile
    //     and too long a hold goes off in the hand.
    if (grenadeHeld && !input.down(Key::G) && !input.down(Key::Q)) releaseGrenade(fx);
    if (grenadeHeld) {
        grenadeHoldT += dt;
        cookFuse -= dt;
        if (cookFuse <= 0.0f) {
            // The grenade goes off in the hand: Game reads this flag this frame and runs
            // the full explosion (damage, particles, light, sound) at the player's feet.
            bool wasFlash = grenadeHeldFlash;
            grenadeBlowupPending = true;
            grenadeBlowupFlash = wasFlash;
            grenadeHeld = false;
            grenadeHoldT = 0.0f;
            cookFuse = 0.0f;
            if (wasFlash) { if (flashCount > 0) flashCount--; }
            else { if (fragCount > 0) fragCount--; grenadeBlowups++; }
        }
    }
    // Underbarrel modules (shotgun / grenade launcher / flamethrower): a real magazine
    // fed from the module's own reserve pool. Nothing regenerates on its own - the
    // player reloads the module with R while it is on the trigger (key 3), exactly like
    // the host weapon. Replaces the old free auto-recharge.
    {
        const AttachmentDef* m = underbarrelModule(lib);
        if (!m) { underbarrelActive = false; moduleReloading = false; moduleCap = 0; wModuleAmmo = 0; moduleInit = false; }
        else {
            int cap = moduleMagSize(m);
            const char* nm = moduleAmmoName(m);
            if (reserve.find(nm) == reserve.end())
                reserve[nm] = (m->underbarrel == "flamethrower") ? 400 : (m->underbarrel == "shotgun" ? 24 : 8);
            moduleCap = cap;
            if (wModuleAmmo > cap) wModuleAmmo = cap;
            if (!moduleInit) { moduleInit = true; syncModuleAmmo(lib); }
            if (moduleReloading) {
                float total = (m->underbarrel == "shotgun") ? 1.9f : (m->underbarrel == "grenade" ? 2.2f : 1.6f);
                if (moduleReloadStart) {
                    moduleReloadStart = false;
                    audio.play(m->underbarrel == "shotgun" ? "snd/shell_insert.ews" : "snd/mag_out.ews", 0.75f, randf(0.96f, 1.04f));
                }
                if (moduleReloadEnd && moduleReloadTimer <= total * 0.5f) {
                    moduleReloadEnd = false;
                    audio.play(m->underbarrel == "shotgun" ? "snd/shell_insert.ews" : "snd/mag_in.ews", 0.8f, randf(0.96f, 1.04f));
                }
                if (moduleReloadBolt && moduleReloadTimer <= total * 0.12f) {
                    moduleReloadBolt = false;
                    audio.play(m->underbarrel == "shotgun" ? "snd/pump.ews" : "snd/bolt_rack.ews", 0.8f, randf(0.96f, 1.04f));
                }
                moduleReloadTimer -= dt;
                if (moduleReloadTimer <= 0.0f) {
                    int& pool = reserve[nm];
                    int need = cap - wModuleAmmo;
                    int take = std::min(need, pool);
                    wModuleAmmo += take; pool -= take;
                    moduleReloading = false;
                }
            } else if (wModuleAmmo <= 0) {
                // Empty magazine on the trigger: reload from the module's own reserve pool.
                if (reserve[nm] > 0) reloadModule(lib, audio);
            }
        }
    }

    // CoD health regen after 5s out of combat
    if (health < maxHealth && now - lastDamageTime > 5.0f)
        health = std::min(maxHealth, health + 22.0f * dt);

    if (switchSoundTimer > 0.0f) {
        switchSoundTimer -= dt;
        if (switchSoundTimer <= 0.0f) {
            switchSoundTimer = -1.0f;
            audio.play("snd/weapon_switch.ews", 0.7f, randf(0.96f, 1.04f));
        }
    }
    if (reloading) {
        if (reloadStartSound) {
            reloadStartSound = false;
            const WeaponDef* rd = nullptr;
            if (WeaponInstance* rw = active()) rd = lib.get(rw->defName);
            bool shotgun = rd && rd->cls == WeaponClass::Shotgun;
            audio.play(shotgun ? "snd/shell_insert.ews" : "snd/mag_out.ews", 0.75f, randf(0.96f, 1.04f));
        }
        const WeaponDef* rdef = nullptr;
        if (WeaponInstance* rw = active()) rdef = lib.get(rw->defName);
        bool shutgun2 = rdef && rdef->cls == WeaponClass::Shotgun;
        float total = rdef ? rdef->reloadTime : 2.0f;
        // Second phase: magazine in / bolt at 55% and 90% of the reload.
        if (reloadEndSound && reloadTimer <= total * 0.55f) {
            reloadEndSound = false;
            audio.play(shutgun2 ? "snd/shell_insert.ews" : "snd/mag_in.ews", 0.8f, randf(0.96f, 1.04f));
        }
        if (reloadBoltSound && reloadTimer <= total * 0.14f) {
            reloadBoltSound = false;
            std::string s2 = shutgun2 ? "snd/pump.ews" : (rdef && rdef->cls == WeaponClass::Sniper ? "snd/bolt_rack.ews" : "snd/bolt_rack.ews");
            audio.play(s2, 0.8f, randf(0.96f, 1.04f));
        }
        reloadTimer -= dt;
        if (reloadTimer <= 0) {
            WeaponInstance* w = active();
            if (w) {
                const WeaponDef* d = lib.get(w->defName);
                int mag = lib.effective(*w).magSize;
                int need = mag - w->magAmmo;
                if (d) {
                    int& res = reserve[d->ammoName];
                    int take = std::min(need, res);
                    w->magAmmo += take; res -= take;
                }
            }
            reloading = false;
        }
    }

    // Look. Raw mouse counts are used; 0.0008 rad/count is ~25 cm per 360 deg at 800 CPI.
    // Positive dx (mouse right) must DECREASE yaw: with forward = (-sin yaw, 0, -cos yaw),
    // decreasing yaw turns the view towards +right.
    if (allowInput) {
        float sens = 0.0008f * sensScale * (ads ? 0.55f : 1.0f);
        yaw -= input.mouseDX() * sens;
        pitch = clampf(pitch - input.mouseDY() * sens, -1.45f, 1.45f);
        if (std::abs(input.mouseDX()) + std::abs(input.mouseDY()) > 0.5f) {
            idleTime = 0.0f;
            inspectTimer = 0.0f;
        }
    }

    // Stance. Changing stance never teleports the player: pos is the feet position and the
    // eye height is only smoothed for the camera, so the capsule grows/shrinks in place.
    if (allowInput) {
        if (input.pressed(Key::Z)) {
            if (stance == Stance::Prone) {
                if (fitsAt(world, Stance::Stand)) { stance = Stance::Stand; blockedStand = false; }
                else blockedStand = true;
            } else stance = Stance::Prone;
        }
        if (input.pressed(Key::C)) {
            if (stance == Stance::Crouch) {
                if (fitsAt(world, Stance::Stand)) { stance = Stance::Stand; blockedStand = false; }
                else blockedStand = true;
            } else if (stance == Stance::Stand) stance = Stance::Crouch;
            else stance = Stance::Crouch;   // from prone: rise to crouch
        }
    }
    auto emitFootstep = [&](AudioEngine& aud, float gain) {
        static const char* surfaces[] = {"concrete", "metal", "wood", "gravel", "grass", "snow"};
        const char* surf = "concrete";
        for (const char* cand : surfaces) if (surfaceSound == cand) { surf = cand; break; }
        int variants = (std::string(surf) == "grass" || std::string(surf) == "snow") ? 3 : 4;
        stepVariant = (stepVariant + 1) % variants;
        std::string name = "snd/step_" + std::string(surf) + std::to_string(stepVariant + 1) + ".ews";
        aud.play(name, 0.55f * gain, randf(0.94f, 1.06f));
        if (onFootstep) onFootstep(std::string(surf), gain);
    };
    // There is no automatic crouch any more: a capsule that touched a table top or a car
    // bonnet sideways used to be forced into Crouch (`blockedStand`), which read as the
    // player randomly ducking while walking into furniture.  The capsule now stays in the
    // stance the player chose (Z/C are manual), and horizontal collisions are resolved by
    // moveCapsule() alone.  `blockedStand` is kept clear so the HUD/state never reports a
    // phantom "cannot stand".
    blockedStand = false;
    // Sprint (Shift) is limited by a stamina pool: draining it below zero sets `exhausted`,
    // and the player then has to recover part of the pool before sprinting again.
    // cl_sprinttoggle switches Shift from hold-to-sprint to press-to-toggle.
    if (sprintToggle) {
        if (input.pressed(Key::Shift)) sprintLatched = !sprintLatched;
    } else {
        sprintLatched = false;
    }
    bool sprintHeld = sprintToggle ? sprintLatched : input.down(Key::Shift);
    bool sprintWish = allowInput && sprintHeld && stance == Stance::Stand && onGround;
    // Sprinting needs forward motion (or strafing) - holding Shift while standing still does
    // not burn stamina.
    bool moving = allowInput && !frozen && (input.down(Key::W) || input.down(Key::S) || input.down(Key::A) || input.down(Key::D));
    if (exhausted && stamina >= staminaMax * exhaustRecover) exhausted = false;
    sprinting = sprintWish && moving && !ads && !exhausted && stamina > 0.0f;
    if (sprinting) {
        stamina -= staminaDrain * dt;
        if (stamina <= 0.0f) { stamina = 0.0f; exhausted = true; sprinting = false; }
        // Footstep cadence: a sprint step every 0.32 s.
        stepAccum += dt;
        if (stepAccum >= 0.32f) { stepAccum = 0.0f; emitFootstep(audio, 1.0f); }
    } else {
        // Regenerate slower while moving, faster while standing still.
        float rate = (moving || !onGround) ? staminaRegen * 0.65f : staminaRegen;
        stamina = std::min(staminaMax, stamina + rate * dt);
        if (onGround && glm::length(Vec2(vel.x, vel.z)) > 1.2f && !ads) {
            stepAccum += dt * (ads ? 0.6f : 1.0f);
            float cadence = stance == Stance::Crouch ? 0.62f : (stance == Stance::Prone ? 1.1f : 0.54f);
            if (stepAccum >= cadence) { stepAccum = 0.0f; emitFootstep(audio, stance == Stance::Crouch ? 0.45f : 0.7f); }
        } else if (!moving) stepAccum = std::min(stepAccum, 0.2f);
    }

    // Noclip: free flight along the full look direction (including pitch), no gravity and
    // no collision. Space rises, Ctrl sinks, Shift boosts. This is handled before the normal
    // capsule integration so toggling noclip on/off never leaves stale velocity or stance.
    if (noclip) {
        Vec3 look = camera().forward();
        Vec3 flat(-std::sin(yaw), 0, -std::cos(yaw));
        Vec3 rgt(std::cos(yaw), 0, -std::sin(yaw));
        Vec3 wish(0);
        if (allowInput) {
            if (input.down(Key::W)) wish += look;
            if (input.down(Key::S)) wish -= look;
            if (input.down(Key::D)) wish += rgt;
            if (input.down(Key::A)) wish -= rgt;
            if (input.down(Key::Space)) wish += Vec3(0, 1, 0);
            if (input.down(Key::Ctrl) || input.down(Key::CtrlLeft) || input.down(Key::CtrlRight)) wish -= Vec3(0, 1, 0);
        }
        float sp = 14.0f * noclipSpeed * (input.down(Key::Shift) ? 2.5f : 1.0f);
        if (glm::length(wish) > 0.001f) wish = glm::normalize(wish) * sp;
        vel = glm::mix(vel, wish, std::min(1.0f, dt * 10.0f));
        pos += vel * dt;
        pos.y = clampf(pos.y, -80.0f, 500.0f);
        if (pos.x > 4000.0f) pos.x = 4000.0f;
        if (pos.x < -4000.0f) pos.x = -4000.0f;
        if (pos.z > 4000.0f) pos.z = 4000.0f;
        if (pos.z < -4000.0f) pos.z = -4000.0f;
        onGround = false;
        sprinting = false;
        eyeBlend = lerpf(eyeBlend, eyeHeight(), std::min(1.0f, dt * 12.0f));
        landDip = lerpf(landDip, 0.0f, std::min(1.0f, dt * 10.0f));
        jumpBuffer = 0.0f;
        // Actions still work while flying (fire, reload, grenades, melee, weapon switch).
        if (allowInput) {
            ads = input.mouseDown(MouseBtn::Right);
            if (input.pressed(Key::Num1) || input.pressed(Key::Num2)) { if (onSwitchRequest) onSwitchRequest(); else switchWeapon(); }
            if (input.pressed(Key::Num3)) { if (toggleUnderbarrel(lib)) startDraw(true); }
            if (input.pressed(Key::R) && !grenadeHeld) { if (underbarrelActive) reloadModule(lib, audio); else reload(lib); }
            // Grenades: hold G/Q to cradle a live grenade in the left hand, release to throw.
            // A held frag cooks down and detonates in the hand if it is not thrown in time.
            if (input.pressed(Key::G) && !grenadeHeld) startGrenadeHold(false);
            if (input.pressed(Key::Q) && !grenadeHeld) startGrenadeHold(true);
            if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f, randf(0.95f, 1.06f)); idleTime = 0.0f; }
            if (input.mouseDown(MouseBtn::Left) || input.mousePressed(MouseBtn::Left)) {
                WeaponInstance* w = active();
                if (w) {
                    const WeaponDef* d = lib.get(w->defName);
                    if (d && (d->automatic || input.mousePressed(MouseBtn::Left))) fire(lib, ball, fx, audio, now);
                }
            }
        }
        adsBlend = lerpf(adsBlend, ads ? 1.0f : 0.0f, std::min(1.0f, dt * 10.0f));
        sprintFovBlend = lerpf(sprintFovBlend, 0.0f, std::min(1.0f, dt * 8.0f));
        adsZoomSmooth = lerpf(adsZoomSmooth, 1.0f, std::min(1.0f, dt * 8.0f));
        (void)flat;
        return;
    }

    // Movement. Friction and acceleration are real knobs now (phys_friction / speed cvars):
    // a grounded player with traction converges on the wish velocity in ~1/friction seconds;
    // in the air the same happens much slower (air control), so a jump keeps its momentum.
    float speed = stance == Stance::Prone ? proneSpeed : (stance == Stance::Crouch ? crouchSpeed : (sprinting ? sprintSpeed : runSpeed));
    if (ads) speed *= 0.6f;
    Vec3 fwd = Vec3(-std::sin(yaw), 0, -std::cos(yaw));
    Vec3 right = Vec3(std::cos(yaw), 0, -std::sin(yaw));
    Vec3 wish(0);
    if (allowInput && !frozen) {
        if (input.down(Key::W)) wish += fwd;
        if (input.down(Key::S)) wish -= fwd;
        if (input.down(Key::D)) wish += right;
        if (input.down(Key::A)) wish -= right;
    }
    if (glm::length(wish) > 0.001f) wish = glm::normalize(wish) * speed;
    // Ground traction: a player standing still holds position (high friction bleeds any
    // residual slide); in the air the horizontal speed is preserved (Quake-style air control).
    float accel = onGround ? moveAccel * friction : airAccel * airControl;
    vel.x = lerpf(vel.x, wish.x, std::min(1.0f, dt * accel));
    vel.z = lerpf(vel.z, wish.z, std::min(1.0f, dt * accel));
    // A slope steeper than the walk limit slides the player downhill even without input.
    if (onGround && world.hasTerrain()) {
        Vec3 gn = world.terrain().normalAt(pos.x, pos.z);
        float steep = 1.0f - gn.y;                     // 0 flat .. 1 vertical
        if (steep > 0.30f && slideSlope > 0.0f) {
            Vec3 downhill = glm::normalize(Vec3(gn.x, 0.0f, gn.z) + Vec3(0.0f, 1e-4f, 0.0f));
            float push = (steep - 0.30f) * 34.0f * slideSlope;
            vel.x += downhill.x * push * dt;
            vel.z += downhill.z * push * dt;
            if (sprinting) sprinting = false;
        }
    }

    // Jump: one impulse per press, only from the ground (the old onGround test compared the
    // already-updated position with itself, so holding Space let the player keep jumping in
    // mid-air and "fly"). Take-off speed comes from the phys_jump cvar.
    jumpBuffer = std::max(0.0f, jumpBuffer - dt);
    if (allowInput && input.pressed(Key::Space)) jumpBuffer = 0.12f;      // small coyote/buffer window
    // phys_autojump: holding Space re-triggers the jump as soon as the player lands.
    if (allowInput && autoJump && input.down(Key::Space) && onGround && !frozen) jumpBuffer = 0.12f;
    if (jumpBuffer > 0.0f && onGround && stance != Stance::Prone && vel.y <= 0.01f) {
        vel.y = jumpSpeed;
        onGround = false;
        jumpBuffer = 0.0f;
        jumpCount++;
    }
    vel.y -= gravity * dt;
    if (vel.y < -terminalVel) vel.y = -terminalVel;   // terminal velocity

    // Integrate with capsule collision. The capsule has the same radius in every stance.
    // Step climbing: when the direct move is blocked by a low ledge (stairs, kerbs, crates up
    // to stepHeight) the capsule is retried from stepHeight higher and then settles back down
    // onto the ledge, instead of being stopped dead by a 20 cm kerb.
    const float capR = 0.34f;
    const float capH = stanceHeight();
    Vec3 feet = pos;
    Vec3 nextFeet = feet + vel * dt;
    Vec3 resolved;
    world.moveCapsule(feet, nextFeet, capR, capH, resolved);
    stepSmooth = 0.0f;
    if (onGround && stepHeight > 0.01f && glm::length(Vec2(resolved.x - nextFeet.x, resolved.z - nextFeet.z)) > 0.02f) {
        Vec3 upFeet = feet + Vec3(0.0f, stepHeight, 0.0f);
        if (!world.overlapsSolid(upFeet, capR, capH)) {
            Vec3 upNext = upFeet + vel * dt;
            Vec3 upRes;
            world.moveCapsule(upFeet, upNext, capR, capH, upRes);
            // Probe the floor under the raised position, then drop onto it.
            float fy = 0.0f;
            if (world.floorBelow(Vec3(upRes.x, upRes.y + 0.05f, upRes.z), capR, stepHeight + 0.05f, fy) &&
                fy > nextFeet.y + 0.02f && fy <= nextFeet.y + stepHeight + 0.02f) {
                float gain = fy - resolved.y;
                if (gain > 0.02f) {
                    resolved = Vec3(upRes.x, fy, upRes.z);
                    stepSmooth = gain;
                    onGround = true;
                }
            }
        }
    }

    // Ground detection: a floor exists directly under the capsule and we are not moving up.
    // resolved >= nextFeet.y means the capsule was pushed up out of a floor: that IS the
    // ground contact, which is how the ceiling/floor push-out is interpreted.
    // Step-up already found a floor for this frame: the capsule is standing on the ledge.
    bool steppedUp = stepSmooth > 0.0f;
    bool pushedUp = (nextFeet.y <= feet.y + 1e-5f) && (resolved.y > nextFeet.y + 1e-5f);
    float floorProbe = resolved.y - ((pushedUp || steppedUp) ? 0.0f : 0.12f);
    bool floorExists = world.floorBelow(Vec3(resolved.x, floorProbe, resolved.z), capR, 0.25f, lastFloorY);
    // A dynamic body (a barrel, a crate) is a floor too: without this the capsule was
    // held up by the body's own push-out while `onGround` stayed false, so gravity kept
    // accumulating a downward velocity that launched the player the moment he stepped off.
    if (!floorExists) floorExists = world.floorBelowDynamic(Vec3(resolved.x, floorProbe, resolved.z), capR, 0.25f, lastFloorY);
    bool wasOnGround = onGround;
    if (steppedUp) {
        onGround = true;
    } else {
        onGround = floorExists && vel.y <= 0.01f && (resolved.y - lastFloorY) < 0.06f;
        if (floorExists && vel.y <= 0.0f && resolved.y < lastFloorY) {
            resolved.y = lastFloorY;                // snap onto the floor, no sinking
        }
    }
    if (floorExists && onGround) {
        if (!wasOnGround && vel.y < -3.0f) landDip = std::min(0.10f, -vel.y * 0.006f);
        if (vel.y < 0) vel.y = 0.0f;
    }
    // Ceiling: upward motion that ended lower than intended hit something overhead.
    if (vel.y > 0.0f && nextFeet.y > feet.y + 1e-4f && resolved.y < nextFeet.y - 1e-4f) {
        vel.y = 0.0f;
    }
    pos = resolved;
    if (pos.y < -30) { pos = world.spawnPos(id) - Vec3(0, 0, 0); vel = Vec3(0); onGround = false; }

    // Smooth the camera eye height towards the stance target.
    eyeBlend = lerpf(eyeBlend, eyeHeight(), std::min(1.0f, dt * 12.0f));
    landDip = lerpf(landDip, 0.0f, std::min(1.0f, dt * 10.0f));

    // Optic zoom target: a magnified optic raises the zoom factor while aiming (the camera
    // FOV narrows and the HUD draws a scope overlay). Resolved every frame, input or not.
    {
        const WeaponInstance* aw = active();
        const WeaponDef* ad = aw ? lib.get(aw->defName) : nullptr;
        const AttachmentDef* op = opticModule(lib);
        float target = 1.0f;
        if (op && op->slot == AttachSlot::Optic) {
            int z = std::max(1, op->zoom);
            target = float(z);
            // red dot / holo stay 1x (the window is just an aiming point)
            if (op->category == "red_dot" || op->category == "holo") target = 1.0f;
            // a thermal sight keeps its catalog zoom (3x/6x)
            if (op->category == "thermal") target = std::max(1.0f, float(z));
        }
        // Sniper rifles without an optic still have a scope fitted by default.
        adsZoom = (ad && ad->cls == WeaponClass::Sniper && target <= 1.0f) ? 4.0f : target;
    }

    // Actions
    if (allowInput) {
        ads = input.mouseDown(MouseBtn::Right) && !sprinting;
        if (input.pressed(Key::Num1) || input.pressed(Key::Num2)) { if (onSwitchRequest) onSwitchRequest(); else switchWeapon(); }
        if (input.pressed(Key::Num3)) { if (toggleUnderbarrel(lib)) startDraw(true); }
        if (input.pressed(Key::R) && !grenadeHeld) { if (underbarrelActive) reloadModule(lib, audio); else reload(lib); }
        if (input.pressed(Key::G) && !grenadeHeld) startGrenadeHold(false);
        if (input.pressed(Key::Q) && !grenadeHeld) startGrenadeHold(true);
        if (grenadeHeld && !input.down(Key::G) && !input.down(Key::Q)) releaseGrenade(fx);
        if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f, randf(0.95f, 1.06f)); idleTime = 0.0f; }
        if (input.mouseDown(MouseBtn::Left) || (input.mousePressed(MouseBtn::Left))) {
            WeaponInstance* w = active();
            if (w) {
                const WeaponDef* d = lib.get(w->defName);
                if (d && (d->automatic || input.mousePressed(MouseBtn::Left))) fire(lib, ball, fx, audio, now);
            }
        }
    }
    adsBlend = lerpf(adsBlend, ads ? 1.0f : 0.0f, std::min(1.0f, dt * 10.0f));
    adsZoomSmooth = lerpf(adsZoomSmooth, ads ? std::max(1.0f, adsZoom) : 1.0f, std::min(1.0f, dt * 7.0f));
    sprintFovBlend = lerpf(sprintFovBlend, sprinting ? 1.0f : 0.0f, std::min(1.0f, dt * 6.0f));
    // Landing / jump sounds and heavy breathing when out of stamina.
    if (onGround && !wasOnGround && airTime > 0.12f) {
        float impact = clampf(-vel.y * 0.0f + airTime * 2.0f, 0.4f, 1.0f);
        audio.play(airTime > 0.45f ? "snd/land_hard.ews" : "snd/land.ews", 0.55f + impact * 0.35f, randf(0.95f, 1.05f));
    }
    if (!onGround) airTime += dt; else airTime = 0.0f;
    wasOnGround = onGround;
    breathTimer -= dt;
    if (exhausted && breathTimer <= 0.0f) {
        breathTimer = 1.7f;
        audio.play("snd/breath_hard.ews", 0.5f, randf(0.97f, 1.03f));
    } else if (!exhausted && sprinting && breathTimer <= 0.0f && stamina < staminaMax * 0.55f) {
        breathTimer = 1.1f;
        audio.play("snd/breath.ews", 0.32f, randf(0.97f, 1.03f));
    }
    if (glm::length(Vec2(vel.x, vel.z)) > 0.5f && onGround) bobPhase += dt * (sprinting ? 13 : 9);
}

const AttachmentDef* Player::underbarrelModule(const WeaponLibrary& lib) const {
    WeaponInstance* w = const_cast<Player*>(this)->active();
    if (!w) return nullptr;
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (ad && ad->slot == AttachSlot::Underbarrel && !ad->underbarrel.empty()) return ad;
    }
    return nullptr;
}

const AttachmentDef* Player::opticModule(const WeaponLibrary& lib) const {
    const WeaponInstance* w = active();
    if (!w) return nullptr;
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (ad && ad->slot == AttachSlot::Optic) return ad;
    }
    return nullptr;
}

float Player::scopeZoom() const {
    // The optic zoom is resolved by the weapon library in update()/fire paths; when no
    // library is at hand the cached value (adsZoom) is used.
    return adsZoomSmooth;
}

bool Player::scopeActive(const WeaponLibrary& lib) const {
    (void)lib;
    return adsBlend > 0.55f && adsZoom > 1.6f;
}

bool Player::toggleUnderbarrel(const WeaponLibrary& lib) {
    const AttachmentDef* m = underbarrelModule(lib);
    if (!m) { underbarrelActive = false; return false; }     // nothing fitted to switch to
    underbarrelActive = !underbarrelActive;
    return true;
}

// A small lathe mesh for the grenade held in the left hand: an olive "egg" body with a
// dark fuze head and a bright safety lever, drawn in the hand's own transform.  The world
// model of the same grenade is a box pair (see Game::render); this is only what the player
// sees in their glove while the pin is pulled.
static void drawHeldGrenade(Renderer& r, const Mat4& gm, const Color& body, const Color& metal) {
    struct Prof { float r, y; };
    static const Prof prof[] = {
        {0.0000f, -0.0340f}, {0.0150f, -0.0320f}, {0.0230f, -0.0240f}, {0.0260f, -0.0100f},
        {0.0260f,  0.0040f}, {0.0210f,  0.0150f}, {0.0150f,  0.0210f}, {0.0150f,  0.0270f},
        {0.0090f,  0.0270f}, {0.0090f,  0.0360f}, {0.0000f,  0.0360f}
    };
    const int np = int(sizeof(prof) / sizeof(prof[0]));
    const int seg = 12;
    auto emitBand = [&](int i0, int i1, const Color& c) {
        std::vector<float> v, n;
        v.reserve(size_t(seg) * 18); n.reserve(size_t(seg) * 18);
        for (int sIdx = 0; sIdx < seg; ++sIdx) {
            float a0 = 2.0f * 3.14159265f * float(sIdx) / float(seg);
            float a1 = 2.0f * 3.14159265f * float(sIdx + 1) / float(seg);
            auto P = [&](float a, float rr, float y) { return Vec3(std::cos(a) * rr, y, std::sin(a) * rr); };
            Vec3 p0 = P(a0, prof[i0].r, prof[i0].y), p1 = P(a1, prof[i0].r, prof[i0].y);
            Vec3 p2 = P(a1, prof[i1].r, prof[i1].y), p3 = P(a0, prof[i1].r, prof[i1].y);
            float dr = prof[i1].r - prof[i0].r, dy = prof[i1].y - prof[i0].y;
            Vec3 nrm = glm::normalize(Vec3(0.0f, -dr, dy));
            if (prof[i1].r < 1e-5f) nrm = Vec3(0, 1, 0);
            if (prof[i0].r < 1e-5f) nrm = Vec3(0, -1, 0);
            Vec3 tri[6] = {p0, p1, p2, p0, p2, p3};
            for (int k = 0; k < 6; ++k) { v.push_back(tri[k].x); v.push_back(tri[k].y); v.push_back(tri[k].z);
                                          n.push_back(nrm.x); n.push_back(nrm.y); n.push_back(nrm.z); }
        }
        r.drawMesh(v.data(), int(v.size() / 3), nullptr, n.data(), gm, c, 0, false);
    };
    for (int i = 0; i + 1 < np; ++i) {
        bool head = prof[i].y >= 0.021f - 1e-4f;
        emitBand(i, i + 1, head ? Color(0.17f, 0.17f, 0.15f) : body);
    }
    // Fuze head + safety lever down the right-hand side.
    r.drawBoxModel(Vec3(0, 0.040f, 0), Vec3(0.017f, 0.010f, 0.017f), gm, Color(0.55f, 0.55f, 0.52f));
    r.drawBoxModel(Vec3(0.018f, 0.010f, 0), Vec3(0.006f, 0.058f, 0.012f), gm, metal);
}

// ---------------------------------------------------------------------------------------
// View model: pose + placement
//
// Two layers live here:
//   * Player::viewPose()   - skeleton clip stack (idle -> inspect -> draw -> reload -> fire
//                            -> melee) sampled into per-bone model-space matrices.
//   * Player::renderViewModel() - where the weapon sits in front of the eye (hip / ADS),
//                            sway, sprint cant, recoil punch and the hands.
//
// Weapon space used by the models: +X = right, +Y = up, -Z = forward (barrel down -Z),
// origin in the receiver.  Everything below is authored in that space and scaled by
// `scale` before it reaches the camera.
// ---------------------------------------------------------------------------------------

void Player::viewPose(const Model* model, std::vector<Mat4>& outWorld) const {
    if (!model || model->bones.empty()) return;
    std::vector<Vec3> basePos(model->bones.size());
    std::vector<Quat> baseRot(model->bones.size());
    for (size_t i = 0; i < model->bones.size(); ++i) {
        basePos[i] = model->bones[i].restPos;
        baseRot[i] = model->bones[i].restRot;
    }
    auto applyClip = [&](const Animation* an, float t, float weight) {
        if (!an || weight <= 0.0f) return;
        std::vector<Vec3> p; std::vector<Quat> r;
        model->samplePose(*an, t, p, r);
        for (size_t i = 0; i < basePos.size() && i < p.size(); ++i) {
            basePos[i] = glm::mix(basePos[i], p[i], weight);
            Quat qa = baseRot[i], qb = r[i];
            if (glm::dot(qa, qb) < 0.0f) qb = -qb;
            baseRot[i] = glm::normalize(glm::mix(qa, qb, weight));
        }
    };
    // 1. Idle sway is the looping base layer for everything else.
    if (const Animation* aIdle = model->findAnim("idle")) applyClip(aIdle, viewTime, 1.0f);

    // 2. Inspect: a slow one-shot that starts after a long quiet spell (idleTime) and rolls
    //    the gun over so the left side shows.  It cancels the moment the player acts.
    bool playingInspect = false;
    if (inspectTimer > 0.0f) {
        if (const Animation* aIns = model->findAnim("inspect")) {
            float played = aIns->duration - inspectTimer;
            float w = std::min(1.0f, std::min(played / 0.20f, inspectTimer / 0.20f));
            applyClip(aIns, played, w);
            playingInspect = true;
        }
    }

    // 3. Draw / equip: the gun swings up from below (weapon switch), or the hands hand the
    //    gun over to the underbarrel module and back (key 3, moduleSwapAnim).
    if (drawAnimT >= 0.0f) {
        if (const Animation* aDraw = model->findAnim("draw")) {
            float t = std::min(aDraw->duration, drawAnimT * (aDraw->duration / 0.55f));
            applyClip(aDraw, t, std::min(1.0f, drawAnimT / 0.06f));   // 60 ms fade-in
        }
    }

    // 4. Reload: replaces the idle layer while it runs (the clip is authored for 2.0 s and
    //    stretched to the weapon's real reload time).  Tactical reloads (a round still in
    //    the chamber) play the first part only: mag swap, no bolt rack.
    {
        bool modReload = underbarrelActive && moduleReloading;
        if (reloading || modReload) {
            if (const Animation* aReload = model->findAnim("reload")) {
                float len = modReload ? moduleReloadLen : reloadAnimLen;
                float left = modReload ? moduleReloadTimer : reloadTimer;
                bool tactical = modReload ? true : reloadTactical;
                if (len > 0.01f) {
                    float played = std::max(0.0f, len - left);
                    float t = played * (aReload->duration / len);
                    // Tactical: stop before the bolt rack (the clip racks at 1.50..1.72 of 2.0 s).
                    if (tactical) t = std::min(t, aReload->duration * 0.72f);
                    float fade = std::min(1.0f, std::min(played / 0.14f, left / 0.14f));
                    applyClip(aReload, t, fade);
                }
            }
        }
    }

    // 5. Fire kick: one-shot, re-triggered by fire() (fireAnimT reset there, advanced in
    //    update).  Damped while reloading so the two clips do not fight.
    if (const Animation* aFire = model->findAnim("fire"); aFire && fireAnimT >= 0.0f && fireAnimT <= aFire->duration)
        applyClip(aFire, fireAnimT, reloading ? 0.35f : 1.0f);

    // 6. Melee butt-stroke.
    if (const Animation* aMelee = model->findAnim("melee"); aMelee && meleeTimer > 0.0f) {
        float played = 0.35f - meleeTimer;
        float t = std::min(aMelee->duration, played * (aMelee->duration / 0.35f));
        applyClip(aMelee, t, 1.0f);
    }
    (void)playingInspect;
    model->poseToWorld(basePos, baseRot, outWorld);
}

void Player::renderViewModel(Renderer& r, ModelManager& models, TextureManager& tex,
                             const WeaponLibrary& lib, float aspect) const {
    WeaponInstance* w = const_cast<Player*>(this)->active();
    if (!w) return;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;
    // Through a magnified optic the scope overlay owns the screen: the eye is on the
    // ocular lens, so the weapon body must not be drawn (it would fill the aperture with
    // the back of the receiver instead of the magnified view).
    if (scopeActive(lib)) return;

    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));

    const Model* model = models.load(d->model);
    Vec3 bmin(-0.03f, -0.05f, -0.35f), bmax(0.03f, 0.05f, 0.35f);
    if (model) { bmin = model->boundsMin; bmax = model->boundsMax; }
    const float zFront = bmin.z, zRear = bmax.z;
    const float len = zRear - zFront;
    const float yTop = bmax.y, yBot = bmin.y;
    const bool pistol = d->cls == WeaponClass::Pistol || d->cls == WeaponClass::MachinePistol;
    // View-model scale: the gun fills a good part of the lower-right of the frame at hip.
    // Pistols and launchers stay a little smaller so they read as sidearms / tubes.
    const float scale = pistol ? 0.62f : (d->cls == WeaponClass::Launcher ? 0.58f : 0.72f);

    // Which sight the player looks through: the fitted optic's window, or the iron sights.
    const AttachmentDef* optic = nullptr;
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (ad && ad->slot == AttachSlot::Optic) { optic = ad; break; }
    }
    auto anchor = [&](const char* key, AttachSlot sl, Vec3& out) -> bool {
        (void)sl;
        if (d->hasMount(key, out)) { out *= scale; return true; }
        return false;
    };
    // Sight line height above the weapon origin (scaled) - the ADS placement lines this
    // up with the eye so the player looks straight through the optic / iron sights.
    float sightLocalY;
    Vec3 optAnchor(0);
    if (!d->hasMount("optic", optAnchor)) optAnchor = Vec3(0, yTop + 0.010f, zFront + len * 0.34f);
    if (!optic) {
        sightLocalY = (optAnchor.y + 0.014f) * scale;
    } else if (optic->category == "red_dot" || optic->category == "holo") {
        sightLocalY = (optAnchor.y + 0.0366f) * scale;
    } else if (optic->category == "prismatic" || optic->category == "hybrid") {
        sightLocalY = (optAnchor.y + 0.028f) * scale;
    } else if (optic->category == "thermal") {
        sightLocalY = (optAnchor.y + 0.030f) * scale;
    } else {
        sightLocalY = (optAnchor.y + 0.020f) * scale;
    }

    // ---- placement --------------------------------------------------------------------
    // Hip: the gun sits low-right and close, so the receiver, magazine and both arms are
    // clearly in frame (the old 0.20,-0.21,0.58 pose buried it in the corner).
    const float bobAmp = 0.005f * (1.0f - adsBlend) + 0.004f * (sprinting ? 1.0f : 0.0f);
    const float bob = std::sin(bobPhase) * bobAmp;
    const float bobV = std::cos(bobPhase * 2.0f) * bobAmp * 0.6f;
    Vec3 hip(0.155f, -0.175f, 0.415f);
    // ADS: put the sight line on the eye line.  The eye sits just behind the REAR OF THE
    // RECEIVER (the "butt" bone's rest z, i.e. where the stock meets the receiver), not
    // behind the butt plate and not over the receiver: behind the butt plate the eye stares
    // at the stock's end plate, and over the receiver the eye ends up INSIDE the gun and
    // the near plane slices it in half (the old "scope cuts the weapon" bug).  From the
    // receiver rear the stock falls behind the camera and is near-clipped, while the top
    // of the receiver, the sight and both hands stay in front of the eye.
    // The eye is kept at least 0.16 (weapon units) behind the optic mount so the sight
    // never collides with the near plane.  Sidearms / launchers are held at arm's length.
    float buttZ = zRear - 0.10f;
    if (model) {
        const int bb = model->findBone("butt");
        if (bb >= 0) buttZ = model->bones[size_t(bb)].restPos.z;
    }
    float adsZ;
    if (pistol || d->cls == WeaponClass::Launcher) {
        adsZ = zRear * scale + 0.22f;
    } else {
        adsZ = (buttZ + 0.115f) * scale;
    }
    // Never let the sight come closer to the eye than the near plane can take: the optic
    // sits optAnchor.z (weapon units, -Z forward) ahead of the weapon origin, so its camera
    // distance is adsZ + optAnchor.z * scale and must stay >= 0.20 m.
    const float minEye = 0.20f - optAnchor.z * scale;
    adsZ = std::max(adsZ, minEye);
    // Aiming down a tube (launcher) keeps the tube below the eye line.
    Vec3 adsPos(0.0f, -sightLocalY, glm::clamp(adsZ, 0.12f, 0.95f));
    Vec3 rel = glm::mix(hip, adsPos, adsBlend);
    Vec3 base = c.pos + fwd * rel.z + right * (rel.x + bob)
              + up * (rel.y + bobV + (reloading ? 0.05f : 0.0f));
    Mat4 basis = Mat4(1.0f);
    basis[0] = Vec4(right, 0);
    basis[1] = Vec4(up, 0);
    basis[2] = Vec4(-fwd, 0);
    basis[3] = Vec4(base, 1);
    Mat4 vm = basis * glm::scale(Mat4(1.0f), Vec3(scale));
    // Reload dip: a small rotation in weapon space, not a huge one.
    if (reloading) vm = vm * glm::rotate(Mat4(1.0f), -0.22f, Vec3(1, 0, 0));
    // Sprinting: the weapon is canted down and away from the centre.
    if (sprinting) vm = vm * glm::rotate(Mat4(1.0f), 0.22f, Vec3(0, 1, 0)) * glm::rotate(Mat4(1.0f), 0.10f, Vec3(1, 0, 0));
    // Hold the gun slightly rolled at hip so the left side (and the hand there) reads.
    vm = vm * glm::rotate(Mat4(1.0f), 0.06f * (1.0f - adsBlend), Vec3(0, 0, 1));

    // ---- pose ---------------------------------------------------------------------------
    std::vector<Mat4> poseWorld;
    const bool skinned = model && !model->bones.empty() && model->submeshes[0].skinned();
    if (skinned) viewPose(model, poseWorld);
    Mat4 handLWorld(1.0f);        // weapon-space transform of the left hand (grenade cradle)
    Mat4 modelSpace = vm;         // model space = view transform * animated root bone
    const int rootBone = model ? model->findBone("root") : -1;
    if (skinned && rootBone >= 0 && size_t(rootBone) < poseWorld.size())
        modelSpace = vm * poseWorld[size_t(rootBone)];

    if (model) {
        if (skinned && poseWorld.size() == model->bones.size()) {
            models.drawPose(model, poseWorld, vm, Color(1.06f, 1.06f, 1.10f, 1));
            const Model* arms = models.load("models/c_arms_marine.emd");
            if (arms && !arms->bones.empty()) {
                std::vector<Mat4> aw(arms->bones.size(), Mat4(1.0f));
                for (size_t i = 0; i < arms->bones.size(); ++i) {
                    const int gb = model->findBone(arms->bones[i].name);
                    if (gb >= 0 && size_t(gb) < poseWorld.size()) aw[i] = poseWorld[size_t(gb)];
                }
                // --- left hand contact -------------------------------------------------
                // The left hand is a separate rigid mesh bound to `hand_l`.  Three states
                // move it off the handguard so it visibly does the work instead of the
                // magazine / grenade floating on its own:
                //   * reload  - rides the magazine: down out of the well with the mag,
                //               back up with the new one;
                //   * grenade - the gun lowers and rolls left while the left hand comes off
                //               the fore-end and cradles the live grenade in front of the eye;
                //   * module swap (key 3) - a quick tug on the underbarrel, then back.
                Mat4 handOffset = Mat4(1.0f);
                const int hl = model->findBone("hand_l");
                const int mg = model->findBone("mag");
                if (hl >= 0 && size_t(hl) < aw.size()) {
                    float rx = 0.0f, ry = 0.0f, rz = 0.0f, tx = 0.0f, ty = 0.0f, tz = 0.0f;
                    float roll = 0.0f;
                    bool move = false;
                    {
                        bool modReload = underbarrelActive && moduleReloading;
                        if (reloading || modReload) {
                            float len = modReload ? moduleReloadLen : reloadAnimLen;
                            float left = modReload ? moduleReloadTimer : reloadTimer;
                            if (len > 0.01f) {
                                float u = 1.0f - clampf(left / len, 0.0f, 1.0f);   // 0..1 through
                                // Follow the magazine: out 0.10..0.42, dwell, in 0.60..0.80.
                                float outT = clampf((u - 0.08f) / 0.20f, 0.0f, 1.0f);
                                float inT = clampf((u - 0.62f) / 0.22f, 0.0f, 1.0f);
                                float k = outT * (1.0f - inT);
                                if (mg >= 0 && size_t(mg) < poseWorld.size()) {
                                    // The mag bone carries the drop, so the hand just has to
                                    // land on the mag's origin and follow it down.
                                    Vec3 magLocal = Vec3(poseWorld[size_t(mg)][3]) - Vec3(poseWorld[size_t(hl)][3]);
                                    handOffset = glm::translate(Mat4(1.0f), magLocal * k);
                                    move = k > 0.001f;
                                }
                            }
                        }
                    }
                    if (grenadeHeld) {
                        // Cradle: the left hand leaves the handguard and comes back towards
                        // the eye (+Z) and down, palm rolled up, holding the grenade.
                        auto e = [](float t) { return t * t * (3.0f - 2.0f * t); };
                        float k = e(clampf(grenadeHoldT / 0.22f, 0.0f, 1.0f));
                        // hand_l rests under the fore-end; pull it down-right and towards
                        // the camera so it reads in the lower-left of the frame.
                        handOffset = glm::translate(Mat4(1.0f), Vec3(-0.155f, -0.085f, 0.150f) * k)
                                   * glm::rotate(Mat4(1.0f), -k * 0.75f, Vec3(1, 0, 0))
                                   * glm::rotate(Mat4(1.0f), k * 0.50f, Vec3(0, 0, 1));
                        move = true;
                    } else if (moduleSwapAnim && drawAnimT >= 0.0f) {
                        // Key 3: the left hand snaps down to the underbarrel module to work
                        // the changeover, then comes back up to the fore-end (both ways).
                        float u = clampf(drawAnimT / 0.55f, 0.0f, 1.0f);
                        float k = std::sin(u * 3.14159f);
                        handOffset = glm::translate(Mat4(1.0f), Vec3(0.0f, -0.048f, -0.055f) * k)
                                   * glm::rotate(Mat4(1.0f), k * 0.35f, Vec3(1, 0, 0));
                        move = true;
                    }
                    if (move) aw[size_t(hl)] = poseWorld[size_t(hl)] * handOffset;
                    handLWorld = aw[size_t(hl)];

                    (void)rx; (void)ry; (void)rz; (void)tx; (void)ty; (void)tz; (void)roll;
                }
                models.drawPose(arms, aw, vm, Color(1.0f, 1.0f, 1.0f, 1));
            }
        } else {
            models.draw(model, vm, Color(1.42f, 1.42f, 1.48f, 1));
        }
    } else {
        r.drawBoxModel(Vec3(0, 0, 0), Vec3(0.06f, 0.09f, len), vm, Color(0.22f, 0.24f, 0.26f));
    }
    // The grenade in the left hand (while G / Q is held): a small olive body that appears
    // in the hand as the pin is pulled and rides the hand bone until the throw.
    if (grenadeHeld) {
        float k = clampf(grenadeHoldT / 0.22f, 0.0f, 1.0f);
        // Held a hand's breadth above the palm (the hand mesh's origin is the palm centre,
        // the cradling rotation turned the palm up).
        Mat4 gm = vm * handLWorld * glm::translate(Mat4(1.0f), Vec3(0.0f, 0.064f, -0.022f))
                * glm::scale(Mat4(1.0f), Vec3(1.12f));
        Color body = grenadeHeldFlash ? Color(0.82f, 0.84f, 0.90f) : Color(0.21f, 0.27f, 0.16f);
        if (k > 0.05f) drawHeldGrenade(r, gm, body, Color(0.62f, 0.63f, 0.60f));
    }
    auto mountPos = [&](AttachSlot sl) -> Vec3 {
        Vec3 p;
        switch (sl) {
            case AttachSlot::Muzzle:
                if (anchor("muzzle", sl, p)) return p;
                return Vec3(0, 0.011f, zFront - 0.02f) * scale;
            case AttachSlot::Optic:
                if (anchor("optic", sl, p)) return p;
                return Vec3(0, yTop + 0.010f, zFront + len * 0.34f) * scale;
            case AttachSlot::Magazine:
                if (anchor("mag", sl, p)) return p;
                return Vec3(0, yBot - 0.03f, zFront + len * 0.30f) * scale;
            case AttachSlot::Grip:
                if (anchor("grip", sl, p)) return p;
                return Vec3(0, yBot - 0.01f, zFront + len * 0.62f) * scale;
            case AttachSlot::Underbarrel:
                if (anchor("underbarrel", sl, p)) return p;
                return Vec3(0, yBot - 0.01f, zFront + len * 0.34f) * scale;
        }
        return Vec3(0);
    };
    auto mountColor = [&](const AttachmentDef* ad, bool active) -> Color {
        if (ad->slot == AttachSlot::Optic && ad->thermal) return active ? Color(0.16f, 0.62f, 0.58f) : Color(0.10f, 0.36f, 0.36f);
        if (ad->slot == AttachSlot::Underbarrel) {
            if (ad->underbarrel == "grenade") return active ? Color(0.42f, 0.38f, 0.22f) : Color(0.28f, 0.26f, 0.17f);
            if (ad->underbarrel == "flamethrower") return active ? Color(0.33f, 0.30f, 0.22f) : Color(0.22f, 0.20f, 0.16f);
            return active ? Color(0.30f, 0.33f, 0.26f) : Color(0.20f, 0.22f, 0.18f);
        }
        float g = active ? 0.30f : 0.15f;
        return Color(g, g + 0.01f, g + 0.02f);
    };

    // --- iron sights (only on weapons that model no iron sights of their own) ------------
    const Color ironCol(0.10f, 0.10f, 0.11f);
    const Color dotCol = Color(0.85f, 0.88f, 0.55f);
    const bool hasOptic = optic != nullptr;
    Vec3 fs;
    if (!hasOptic && !d->hasMount("optic", fs)) {
        float frontZ = zFront + 0.06f;
        float rearZ = zRear - 0.10f;
        r.drawBoxModel(Vec3(0, yTop + 0.014f, frontZ), Vec3(0.010f, 0.028f, 0.012f), modelSpace, ironCol);
        r.drawBoxModel(Vec3(-0.013f, yTop + 0.016f, frontZ), Vec3(0.006f, 0.032f, 0.016f), modelSpace, Color(0.07f, 0.07f, 0.08f));
        r.drawBoxModel(Vec3( 0.013f, yTop + 0.016f, frontZ), Vec3(0.006f, 0.032f, 0.016f), modelSpace, Color(0.07f, 0.07f, 0.08f));
        if (adsBlend > 0.2f) r.drawBoxModel(Vec3(0, yTop + 0.020f, frontZ + 0.008f), Vec3(0.004f, 0.004f, 0.002f), modelSpace, dotCol);
        r.drawBoxModel(Vec3(0, yTop + 0.008f, rearZ), Vec3(0.030f, 0.016f, 0.014f), modelSpace, ironCol);
        r.drawBoxModel(Vec3(-0.011f, yTop + 0.020f, rearZ), Vec3(0.008f, 0.022f, 0.014f), modelSpace, Color(0.07f, 0.07f, 0.08f));
        r.drawBoxModel(Vec3( 0.011f, yTop + 0.020f, rearZ), Vec3(0.008f, 0.022f, 0.014f), modelSpace, Color(0.07f, 0.07f, 0.08f));
        if (adsBlend > 0.2f) r.drawBoxModel(Vec3(0, yTop + 0.018f, rearZ + 0.008f), Vec3(0.004f, 0.004f, 0.002f), modelSpace, dotCol);
    }

    // Every fitted attachment is drawn as its own 3-D model at this weapon's mount point:
    // suppressors, reflex/holo frames with lenses, prism scopes, thermal units, magazines,
    // grips and underbarrel modules are distinct meshes, not tinted boxes.
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (!ad) continue;
        const bool active = underbarrelActive && ad->slot == AttachSlot::Underbarrel;
        Vec3 lp = mountPos(ad->slot);
        const Model* am = ad->model.empty() ? nullptr : models.load(ad->model);
        if (am) {
            const Color tint = (ad->slot == AttachSlot::Underbarrel)
                                   ? (active ? Color(1.55f, 1.5f, 1.35f) : Color(1.05f, 1.05f, 1.02f))
                                   : Color(1.36f, 1.36f, 1.42f, 1);
            Mat4 am4 = modelSpace * glm::translate(Mat4(1.0f), lp);
            models.draw(am, am4, tint);
            continue;
        }
        // Fallback (only if the attachment mesh is absent from the pack).
        Vec3 ls(0.04f, 0.04f, 0.12f);
        if (ad->slot == AttachSlot::Optic) ls = Vec3(0.05f, 0.05f, 0.14f);
        else if (ad->slot == AttachSlot::Magazine) ls = Vec3(0.03f, 0.14f, 0.06f);
        else if (ad->slot == AttachSlot::Grip) ls = Vec3(0.032f, 0.09f, 0.04f);
        else if (ad->slot == AttachSlot::Underbarrel) ls = Vec3(0.05f, 0.05f, 0.24f);
        r.drawBoxModel(lp, ls, modelSpace, mountColor(ad, active));
    }
    (void)tex; (void)aspect;
}

} // namespace enc
