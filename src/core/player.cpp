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
    // ADS narrows the field of view; a magnified optic narrows it further by its zoom
    // factor, and sprinting widens it slightly (speed sensation).
    float baseFov = 75.0f;
    float adsFov = baseFov / std::max(1.0f, scopeZoom());
    // Red dots / iron sights keep a mild 1.25x-like squeeze so aiming still feels tighter.
    float mild = 0.86f;
    c.fov = lerpf(lerpf(baseFov, baseFov * mild, adsBlend), adsFov, adsBlend * (scopeZoom() > 1.05f ? 1.0f : 0.0f))
          + sprintFovBlend * 6.0f;
    return c;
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
    wModuleAmmo = 0; moduleRegen = 0; moduleCooldown = 0; moduleCap = 0;
}

void Player::switchWeapon() {
    if (!hasWeapon[0] && !hasWeapon[1]) return;
    activeSlot = 1 - activeSlot;
    reloadTimer = 0; reloading = false;
    ads = false;
    underbarrelActive = false;          // the other gun starts on its own trigger
    wModuleAmmo = 0; moduleRegen = 0; moduleCooldown = 0; moduleCap = 0;
    switchSoundTimer = 0.05f;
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
    reloading = true;
    reloadTimer = d->reloadTime;
    // Reload sounds fire from update() at the right moments (mag out / mag in / bolt rack).
    reloadStartSound = true;
    reloadEndSound = true;
    reloadBoltSound = true;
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
    wModuleAmmo--;                 // reloaded slowly by Player::update
    moduleCooldown = 0.85f;        // one shell at a time; works for all three module kinds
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
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;
    // Key "3" switched the trigger to the underbarrel module: fire that instead of the
    // host weapon until the player switches back.
    if (underbarrelActive) {
        const AttachmentDef* m = underbarrelModule(lib);
        if (m) {
            if (moduleCooldown <= 0 && wModuleAmmo > 0) fireModule(lib, ball, fx, audio);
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
    WeaponLibrary::Effective eff = lib.effective(*w);
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    Vec3 muzzle = c.pos + fwd * 0.55f + right * (adsBlend > 0.5f ? 0.0f : 0.16f) - up * 0.12f;
    float spread = lerpf(eff.spread, eff.adsSpread, adsBlend) * (sprinting ? 2.2f : 1.0f)
                 * (stance == Stance::Prone ? 0.7f : (stance == Stance::Crouch ? 0.85f : 1.0f));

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
    if (fx) fx->spawnMuzzleFlash(g.pos, c.forward());
    if (g_audio) g_audio->play("snd/pin_pull.ews", 0.7f, randf(0.95f, 1.05f));
}

void Player::update(float dt, float now, Input& input, World& world,
                    const WeaponLibrary& lib, ParticleSystem* fx, Ballistics& ball,
                    AudioEngine& audio, bool allowInput) {
    fireCooldown = std::max(0.0f, fireCooldown - dt);
    damageFlash = std::max(0.0f, damageFlash - dt * 1.4f);
    recoilPitch = lerpf(recoilPitch, 0.0f, std::min(1.0f, dt * 9.0f));
    recoilYaw = lerpf(recoilYaw, 0.0f, std::min(1.0f, dt * 9.0f));
    meleeTimer = std::max(0.0f, meleeTimer - dt);
    moduleCooldown = std::max(0.0f, moduleCooldown - dt);
    // Underbarrel modules (shotgun / grenade launcher / flamethrower) recharge one round
    // every 1.6 s up to their capacity; no manual reload for the module.
    {
        const AttachmentDef* m = underbarrelModule(lib);
        if (!m) underbarrelActive = false;
        int cap = m ? (m->underbarrel == "shotgun" ? 4 : (m->underbarrel == "grenade" ? 2 : 4)) : 0;
        moduleCap = cap;
        if (wModuleAmmo > cap) wModuleAmmo = cap;
        if (cap > 0 && wModuleAmmo < cap) {
            moduleRegen += dt;
            if (moduleRegen >= 1.6f) { moduleRegen = 0; wModuleAmmo++; }
        } else moduleRegen = 0;
        if (cap == 0) wModuleAmmo = 0;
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
    // No headroom: stay crouched instead of clipping into the ceiling.
    if (stance == Stance::Stand && !fitsAt(world, Stance::Stand)) {
        stance = Stance::Crouch; blockedStand = true;
    }
    if (stance != Stance::Stand && fitsAt(world, Stance::Stand)) blockedStand = false;
    // Sprint (Shift) is limited by a stamina pool: draining it below zero sets `exhausted`,
    // and the player then has to recover part of the pool before sprinting again.
    bool sprintWish = allowInput && input.down(Key::Shift) && stance == Stance::Stand && onGround;
    // Sprinting needs forward motion (or strafing) - holding Shift while standing still does
    // not burn stamina.
    bool moving = allowInput && (input.down(Key::W) || input.down(Key::S) || input.down(Key::A) || input.down(Key::D));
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
        if (pos.x > 4000.0f) pos.x = 4000.0f;  if (pos.x < -4000.0f) pos.x = -4000.0f;
        if (pos.z > 4000.0f) pos.z = 4000.0f;  if (pos.z < -4000.0f) pos.z = -4000.0f;
        onGround = false;
        sprinting = false;
        eyeBlend = lerpf(eyeBlend, eyeHeight(), std::min(1.0f, dt * 12.0f));
        landDip = lerpf(landDip, 0.0f, std::min(1.0f, dt * 10.0f));
        jumpBuffer = 0.0f;
        // Actions still work while flying (fire, reload, grenades, melee, weapon switch).
        if (allowInput) {
            ads = input.mouseDown(MouseBtn::Right);
            if (input.pressed(Key::Num1) || input.pressed(Key::Num2)) switchWeapon();
            if (input.pressed(Key::Num3)) toggleUnderbarrel(lib);
            if (input.pressed(Key::R)) reload(lib);
            if (input.pressed(Key::G)) throwGrenade(false, fx);
            if (input.pressed(Key::Q)) throwGrenade(true, fx);
            if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f, randf(0.95f, 1.06f)); }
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

    // Movement
    float speed = stance == Stance::Prone ? 1.5f : (stance == Stance::Crouch ? 3.0f : (sprinting ? 7.2f : 4.8f));
    if (ads) speed *= 0.6f;
    Vec3 fwd = Vec3(-std::sin(yaw), 0, -std::cos(yaw));
    Vec3 right = Vec3(std::cos(yaw), 0, -std::sin(yaw));
    Vec3 wish(0);
    if (allowInput) {
        if (input.down(Key::W)) wish += fwd;
        if (input.down(Key::S)) wish -= fwd;
        if (input.down(Key::D)) wish += right;
        if (input.down(Key::A)) wish -= right;
    }
    if (glm::length(wish) > 0.001f) wish = glm::normalize(wish) * speed;
    float accel = onGround ? 12.0f : 3.0f;
    vel.x = lerpf(vel.x, wish.x, std::min(1.0f, dt * accel));
    vel.z = lerpf(vel.z, wish.z, std::min(1.0f, dt * accel));

    // Jump: one impulse per press, only from the ground (the old onGround test compared the
    // already-updated position with itself, so holding Space let the player keep jumping in
    // mid-air and "fly").
    jumpBuffer = std::max(0.0f, jumpBuffer - dt);
    if (allowInput && input.pressed(Key::Space)) jumpBuffer = 0.12f;      // small coyote/buffer window
    if (jumpBuffer > 0.0f && onGround && stance != Stance::Prone && vel.y <= 0.01f) {
        vel.y = 5.4f;
        onGround = false;
        jumpBuffer = 0.0f;
        jumpCount++;
    }
    vel.y -= 15.0f * dt;
    if (vel.y < -55.0f) vel.y = -55.0f;   // terminal velocity

    // Integrate with capsule collision. The capsule has the same radius in every stance.
    const float capR = 0.34f;
    const float capH = stanceHeight();
    Vec3 feet = pos;
    Vec3 nextFeet = feet + vel * dt;
    Vec3 resolved;
    world.moveCapsule(feet, nextFeet, capR, capH, resolved);

    // Ground detection: a floor exists directly under the capsule and we are not moving up.
    // resolved >= nextFeet.y means the capsule was pushed up out of a floor: that IS the
    // ground contact, which is how the ceiling/floor push-out is interpreted.
    bool pushedUp = (nextFeet.y <= feet.y + 1e-5f) && (resolved.y > nextFeet.y + 1e-5f);
    float floorProbe = resolved.y - (pushedUp ? 0.0f : 0.12f);
    bool floorExists = world.floorBelow(Vec3(resolved.x, floorProbe, resolved.z), capR, 0.25f, lastFloorY);
    bool wasOnGround = onGround;
    onGround = floorExists && vel.y <= 0.01f && (resolved.y - lastFloorY) < 0.06f;
    if (floorExists && vel.y <= 0.0f && resolved.y < lastFloorY) {
        resolved.y = lastFloorY;                    // snap onto the floor, no sinking
    }
    if (floorExists && onGround) {
        if (!wasOnGround && vel.y < -3.0f) landDip = std::min(0.10f, -vel.y * 0.006f);
        if (vel.y < 0) vel.y = 0.0f;
    }
    // Ceiling: upward motion that ended lower than intended hit something overhead.
    if (vel.y > 0.0f && nextFeet.y > feet.y + 1e-4f && resolved.y < nextFeet.y - 1e-4f) {
        vel.y = 0.0f;
    }
    if (onGround && glm::length(vel) > 0.01f) { /* sliding is fine */ }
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
        if (input.pressed(Key::Num1) || input.pressed(Key::Num2)) switchWeapon();
        if (input.pressed(Key::Num3)) toggleUnderbarrel(lib);
        if (input.pressed(Key::R)) reload(lib);
        if (input.pressed(Key::G)) throwGrenade(false, fx);
        if (input.pressed(Key::Q)) throwGrenade(true, fx);
        if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f, randf(0.95f, 1.06f)); }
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

void Player::renderViewModel(Renderer& r, ModelManager& models, TextureManager& tex,
                             const WeaponLibrary& lib, float aspect) const {
    WeaponInstance* w = const_cast<Player*>(this)->active();
    if (!w) return;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;

    // The view model lives in a rigid "weapon space" bolted to the camera. The gun mesh AND
    // every attachment share the same viewModel matrix, so modules follow the weapon through
    // every camera pitch/yaw, bob and reload as one solid piece.
    // Weapon space: +X = right, +Y = up, -Z = forward (the barrel points down -Z).
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));

    // Attachment positions are derived from the actual mesh bounds (barrel tip / receiver
    // top / magazine well), so a rail module sits on the gun instead of floating in space.
    const Model* model = models.load(d->model);
    Vec3 bmin(-0.03f, -0.05f, -0.35f), bmax(0.03f, 0.05f, 0.35f);
    if (model) { bmin = model->boundsMin; bmax = model->boundsMax; }
    const float zFront = bmin.z, zRear = bmax.z;
    const float len = zRear - zFront;
    const float yTop = bmax.y, yBot = bmin.y;
    const bool pistol = d->cls == WeaponClass::Pistol || d->cls == WeaponClass::MachinePistol;
    // View-model scale: long guns fill the lower-right corner at ~0.46; pistols stay
    // compact so they read as a sidearm rather than a sawn-off rifle.
    const float scale = pistol ? 0.42f : (d->cls == WeaponClass::Launcher ? 0.42f : 0.46f);

    // Which sight the player looks through: the fitted optic's window, or the iron sights.
    const AttachmentDef* optic = nullptr;
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (ad && ad->slot == AttachSlot::Optic) { optic = ad; break; }
    }
    // Height of the sight line above the weapon origin (weapon-space units): the optic's
    // optical axis or the top of the iron-sight posts. Aiming lifts/lowers the gun so this
    // line lies exactly on the camera axis, which is where the crosshair sits.
    float sightLocalY = yTop + 0.022f;
    if (optic) sightLocalY = yTop + 0.028f + (optic->category == "red_dot" || optic->category == "holo" ? 0.03f : 0.0f);

    const float bobAmp = 0.006f * (1.0f - adsBlend) + 0.004f * (sprinting ? 1.0f : 0.0f);
    const float bob = std::sin(bobPhase) * bobAmp;
    const float bobV = std::cos(bobPhase * 2.0f) * bobAmp * 0.6f;
    // Hip position: gun held low and to the right. ADS: bore/sight line on the eye line.
    Vec3 hip(0.20f, -0.21f, 0.58f);
    // ADS puts the sight line on the eye line; the gun sits a little further forward so the
    // rear of the stock drops out of the centre of the screen instead of forming a black wall.
    Vec3 adsPos(0.0f, -sightLocalY * scale, 0.52f);
    Vec3 rel = glm::mix(hip, adsPos, adsBlend);
    Vec3 base = c.pos + fwd * rel.z + right * (rel.x + bob)
              + up * (rel.y + bobV + (reloading ? 0.15f : 0.0f));
    Mat4 basis = Mat4(1.0f);
    basis[0] = Vec4(right, 0);
    basis[1] = Vec4(up, 0);
    basis[2] = Vec4(-fwd, 0);
    basis[3] = Vec4(base, 1);
    Mat4 vm = basis * glm::scale(Mat4(1.0f), Vec3(scale));
    if (reloading) vm = vm * glm::rotate(Mat4(1.0f), -0.35f, Vec3(1, 0, 0));
    // Sprinting: the weapon is canted down and away from the centre.
    if (sprinting) vm = vm * glm::rotate(Mat4(1.0f), 0.22f, Vec3(0, 1, 0)) * glm::rotate(Mat4(1.0f), 0.10f, Vec3(1, 0, 0));

    // Bore axis height (where the barrel actually points).
    const float boreY = pistol ? 0.012f : 0.010f;

    if (model) {
        models.draw(model, vm, Color(1.42f, 1.42f, 1.48f, 1));
    } else {
        r.drawBoxModel(Vec3(0, 0, 0), Vec3(0.06f, 0.09f, len), vm, Color(0.22f, 0.24f, 0.26f));
    }

    auto mountPos = [&](AttachSlot sl) -> Vec3 {
        switch (sl) {
            case AttachSlot::Muzzle:     return Vec3(0, boreY, zFront - 0.055f);
            case AttachSlot::Optic:      return Vec3(0, yTop + 0.028f, zFront + len * 0.34f);
            case AttachSlot::Magazine:   return Vec3(0, yBot - 0.06f, zFront + len * 0.44f);
            case AttachSlot::Grip:       return Vec3(0, yBot - 0.045f, zFront + len * 0.72f);
            case AttachSlot::Underbarrel:return Vec3(0, yBot - 0.045f, zFront + len * 0.22f);
        }
        return Vec3(0);
    };
    auto mountSize = [&](AttachSlot sl) -> Vec3 {
        switch (sl) {
            case AttachSlot::Muzzle:     return Vec3(0.045f, 0.045f, 0.15f);
            case AttachSlot::Optic:      return Vec3(0.05f, 0.05f, 0.17f);
            case AttachSlot::Magazine:   return Vec3(0.05f, 0.16f, 0.075f);
            case AttachSlot::Grip:       return Vec3(0.035f, 0.09f, 0.045f);
            case AttachSlot::Underbarrel:return Vec3(0.055f, 0.055f, 0.26f);
        }
        return Vec3(0.04f);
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

    // --- iron sights ---------------------------------------------------------------------
    // Every weapon gets a front post + rear sight body. While aiming, the rear sight is
    // drawn as two upright ears with a notch the front post sits in - the classic three-dot
    // picture. Without an optic these ARE the sighting device (bullets leave from the bore).
    const bool hasOptic = optic != nullptr;
    const Color ironCol(0.10f, 0.10f, 0.11f);
    const Color dotCol = Color(0.85f, 0.88f, 0.55f);
    if (!hasOptic) {
        float frontZ = zFront + 0.06f;
        float rearZ = zRear - 0.10f;
        // front sight: post + protective ears
        r.drawBoxModel(Vec3(0, yTop + 0.014f, frontZ), Vec3(0.010f, 0.028f, 0.012f), vm, ironCol);
        r.drawBoxModel(Vec3(-0.013f, yTop + 0.016f, frontZ), Vec3(0.006f, 0.032f, 0.016f), vm, Color(0.07f, 0.07f, 0.08f));
        r.drawBoxModel(Vec3( 0.013f, yTop + 0.016f, frontZ), Vec3(0.006f, 0.032f, 0.016f), vm, Color(0.07f, 0.07f, 0.08f));
        if (adsBlend > 0.2f) r.drawBoxModel(Vec3(0, yTop + 0.020f, frontZ + 0.008f), Vec3(0.004f, 0.004f, 0.002f), vm, dotCol);
        // rear sight: base + two ears with a notch between them
        r.drawBoxModel(Vec3(0, yTop + 0.008f, rearZ), Vec3(0.030f, 0.016f, 0.014f), vm, ironCol);
        r.drawBoxModel(Vec3(-0.011f, yTop + 0.020f, rearZ), Vec3(0.008f, 0.022f, 0.014f), vm, Color(0.07f, 0.07f, 0.08f));
        r.drawBoxModel(Vec3( 0.011f, yTop + 0.020f, rearZ), Vec3(0.008f, 0.022f, 0.014f), vm, Color(0.07f, 0.07f, 0.08f));
        if (adsBlend > 0.2f) r.drawBoxModel(Vec3(0, yTop + 0.018f, rearZ + 0.008f), Vec3(0.004f, 0.004f, 0.002f), vm, dotCol);
    }

    // Every fitted attachment is bolted to the gun; the underbarrel module is highlighted
    // while it is the active trigger target (key "3").
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (!ad) continue;
        bool active = underbarrelActive && ad->slot == AttachSlot::Underbarrel;
        Vec3 lp = mountPos(ad->slot);
        Vec3 ls = mountSize(ad->slot);
        if (ad->slot == AttachSlot::Underbarrel && pistol) {
            // No fore-end rail on pistols: the module hangs under the dust cover.
            lp.z = zFront + len * 0.30f;
            ls.z = std::min(ls.z, len * 0.42f);
        }
        if (ad->slot == AttachSlot::Optic) {
            // Optic housing: tube that matches the optic class (short reflex vs long scope),
            // with a glass window at the rear and a lens ring at the front.
            float tubeLen = 0.17f, tubeR = 0.05f;
            if (ad->category == "red_dot" || ad->category == "holo") { tubeLen = 0.10f; tubeR = 0.045f; }
            else if (ad->category == "prismatic") { tubeLen = 0.26f; tubeR = 0.048f; }
            else if (ad->category == "hybrid") { tubeLen = 0.24f; tubeR = 0.050f; }
            else if (ad->category == "thermal") { tubeLen = 0.22f; tubeR = 0.055f; }
            ls = Vec3(tubeR, tubeR * 1.05f, tubeLen);
            // rail mount
            r.drawBoxModel(lp - Vec3(0, tubeR * 0.70f, 0), Vec3(0.034f, 0.022f, tubeLen * 0.55f), vm, Color(0.06f, 0.06f, 0.07f));
            r.drawBoxModel(lp, ls, vm, mountColor(ad, false));
            // lenses: rear eyepiece (dark glass with a faint tint) + front objective
            Color glass = ad->thermal ? Color(0.05f, 0.35f, 0.32f) : Color(0.06f, 0.10f, 0.14f);
            if (ad->category == "red_dot" || ad->category == "holo") {
                // open reflex window: thin frame + slightly blue window
                r.drawBoxModel(lp + Vec3(0, tubeR * 0.55f, 0), Vec3(tubeR * 1.5f, 0.008f, 0.03f), vm, Color(0.08f, 0.08f, 0.09f));
                r.drawBoxModel(lp + Vec3(0, tubeR * 0.55f, 0.004f), Vec3(tubeR * 1.3f, tubeR * 1.15f, 0.003f), vm, Color(0.35f, 0.55f, 0.70f, 0.55f));
            } else {
                r.drawBoxModel(lp + Vec3(0, 0, tubeLen * 0.50f), Vec3(tubeR * 1.35f, tubeR * 1.35f, 0.012f), vm, Color(0.05f, 0.05f, 0.06f));
                r.drawBoxModel(lp + Vec3(0, 0, tubeLen * 0.50f + 0.008f), Vec3(tubeR * 1.10f, tubeR * 1.10f, 0.004f), vm, glass);
                r.drawBoxModel(lp + Vec3(0, 0, -tubeLen * 0.50f), Vec3(tubeR * 1.20f, tubeR * 1.20f, 0.010f), vm, Color(0.05f, 0.05f, 0.06f));
                // elevation turret on top
                r.drawBoxModel(lp + Vec3(0, tubeR + 0.010f, tubeLen * 0.05f), Vec3(0.016f, 0.014f, 0.016f), vm, Color(0.09f, 0.09f, 0.10f));
            }
            continue;
        }
        r.drawBoxModel(lp, ls, vm, mountColor(ad, active));
        // Extra cues so module types read apart at a glance.
        if (ad->slot == AttachSlot::Underbarrel) {
            r.drawBoxModel(lp + Vec3(0, -0.012f, -ls.z * 0.55f), Vec3(0.032f, 0.032f, ls.z * 0.5f), vm,
                           Color(0.09f, 0.09f, 0.10f));
            if (ad->underbarrel == "grenade")
                r.drawBoxModel(lp + Vec3(0, 0.045f, -ls.z * 0.12f), Vec3(0.045f, 0.035f, 0.07f), vm, Color(0.12f, 0.12f, 0.10f));
        }
    }
    (void)tex; (void)aspect;
}

} // namespace enc
