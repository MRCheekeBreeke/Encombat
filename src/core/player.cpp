#include "player.hpp"
#include "world.hpp"
#include "particles.hpp"
#include "ballistics.hpp"
#include "audio.hpp"
#include "renderer.hpp"
#include "model.hpp"
#include "texture.hpp"
#include "physics.hpp"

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
    c.fov = lerpf(75.0f, 55.0f, adsBlend) + (sprinting ? 4.0f : 0.0f);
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
        audio.play("snd/gunshot.ews", 0.9f, 0.82f);
        recoilPitch += 0.045f;
    } else if (m->underbarrel == "grenade") {
        // Lofted 40mm grenade: high arc, slower velocity, lands ~40-90 m out.
        AmmoType a; a.name = "40mm"; a.caliberMM = 40.0f; a.muzzleVelocity = 76.0f;
        a.massGrams = 230.0f; a.dragCoeff = 0.002f; a.damage = 90.0f;
        ball.fire(muzzle, glm::normalize(fwd + up * 0.085f), a, id);
        audio.play("snd/gunshot.ews", 0.8f, 0.55f);
        recoilPitch += 0.06f;
        if (fx) for (int i = 0; i < 4; ++i) fx->spawn(ParticleKind::Smoke, muzzle, fwd * randf(1, 3), 0.5f);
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
    if (w->magAmmo <= 0) { reload(lib); return; }
    w->magAmmo--;
    fireCooldown = 60.0f / float(d->fireRateRPM);
    WeaponLibrary::Effective eff = lib.effective(*w);
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    Vec3 muzzle = c.pos + fwd * 0.55f + right * (adsBlend > 0.5f ? 0.0f : 0.16f) - up * 0.12f;
    float spread = lerpf(eff.spread, eff.adsSpread, adsBlend) * (sprinting ? 2.2f : 1.0f)
                 * (stance == Stance::Prone ? 0.7f : (stance == Stance::Crouch ? 0.85f : 1.0f));
    if (d->explosive) {
        Vec3 hit, nrm; int mat = 0; RigidBody* body = nullptr;
        float speed = d->ammo.muzzleVelocity * eff.velocityMult;
        Projectile proj;
        ball.fire(muzzle, fwd, d->ammo, id);
        (void)hit; (void)nrm; (void)mat; (void)body; (void)speed;
    }
    for (int i = 0; i < d->pellets; ++i) {
        Vec3 dir = fwd + right * randf(-spread, spread) + up * randf(-spread, spread);
        AmmoType a = d->ammo;
        a.muzzleVelocity *= eff.velocityMult;
        ball.fire(muzzle, dir, a, id);
    }
    if (fx) fx->spawnMuzzleFlash(muzzle, fwd);
    audio.play(d->sound, eff.suppressed ? 0.35f : 0.85f, randf(0.95f,1.05f));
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

    if (reloading) {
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
    // No headroom: stay crouched instead of clipping into the ceiling.
    if (stance == Stance::Stand && !fitsAt(world, Stance::Stand)) {
        stance = Stance::Crouch; blockedStand = true;
    }
    if (stance != Stance::Stand && fitsAt(world, Stance::Stand)) blockedStand = false;
    sprinting = allowInput && input.down(Key::Shift) && !ads && stance == Stance::Stand && onGround;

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
            if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f); }
            if (input.mouseDown(MouseBtn::Left) || input.mousePressed(MouseBtn::Left)) {
                WeaponInstance* w = active();
                if (w) {
                    const WeaponDef* d = lib.get(w->defName);
                    if (d && (d->automatic || input.mousePressed(MouseBtn::Left))) fire(lib, ball, fx, audio, now);
                }
            }
        }
        adsBlend = lerpf(adsBlend, ads ? 1.0f : 0.0f, std::min(1.0f, dt * 10.0f));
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

    // Actions
    if (allowInput) {
        ads = input.mouseDown(MouseBtn::Right) && !sprinting;
        if (input.pressed(Key::Num1) || input.pressed(Key::Num2)) switchWeapon();
        if (input.pressed(Key::Num3)) toggleUnderbarrel(lib);
        if (input.pressed(Key::R)) reload(lib);
        if (input.pressed(Key::G)) throwGrenade(false, fx);
        if (input.pressed(Key::Q)) throwGrenade(true, fx);
        if (input.pressed(Key::E)) { meleeTimer = 0.35f; audio.play("snd/melee.ews", 0.9f); }
        if (input.mouseDown(MouseBtn::Left) || (input.mousePressed(MouseBtn::Left))) {
            WeaponInstance* w = active();
            if (w) {
                const WeaponDef* d = lib.get(w->defName);
                if (d && (d->automatic || input.mousePressed(MouseBtn::Left))) fire(lib, ball, fx, audio, now);
            }
        }
    }
    adsBlend = lerpf(adsBlend, ads ? 1.0f : 0.0f, std::min(1.0f, dt * 10.0f));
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
    // every camera pitch/yaw, bob and reload as one solid piece (they used to be drawn as
    // separate world-space boxes that drifted away from the gun when the camera turned).
    // Weapon space: +X = right, +Y = up, -Z = forward (the barrel points down -Z).
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    float bob = std::sin(bobPhase) * 0.006f * (1.0f - adsBlend);
    Vec3 base = c.pos + fwd * (0.62f + adsBlend * 0.06f)
              + right * (0.22f - adsBlend * 0.22f) - up * (0.21f - adsBlend * 0.05f)
              + right * bob - up * (reloading ? 0.15f : 0.0f);
    Mat4 basis = Mat4(1.0f);
    basis[0] = Vec4(right, 0);
    basis[1] = Vec4(up, 0);
    basis[2] = Vec4(-fwd, 0);
    basis[3] = Vec4(base, 1);
    const float scale = 0.40f;
    Mat4 vm = basis * glm::scale(Mat4(1.0f), Vec3(scale));
    if (reloading) vm = vm * glm::rotate(Mat4(1.0f), -0.35f, Vec3(1, 0, 0));

    // Attachment positions are derived from the actual mesh bounds (barrel tip / receiver
    // top / magazine well), so a rail module sits on the gun instead of floating in space.
    const Model* model = models.load(d->model);
    Vec3 bmin(-0.03f, -0.05f, -0.35f), bmax(0.03f, 0.05f, 0.35f);
    if (model) { bmin = model->boundsMin; bmax = model->boundsMax; }
    const float zFront = bmin.z, zRear = bmax.z;
    const float len = zRear - zFront;
    const float yTop = bmax.y, yBot = bmin.y;
    // Class-specific mounting rails. Pistols carry no fore-end rail (underbarrel has nothing
    // to sit on), long guns do.
    const bool pistol = d->cls == WeaponClass::Pistol || d->cls == WeaponClass::MachinePistol;

    if (model) {
        models.draw(model, vm, Color(1.55f, 1.55f, 1.60f, 1));
    } else {
        r.drawBoxModel(Vec3(0, 0, 0), Vec3(0.06f, 0.09f, len), vm, Color(0.22f, 0.24f, 0.26f));
    }

    auto mountPos = [&](AttachSlot sl) -> Vec3 {
        switch (sl) {
            case AttachSlot::Muzzle:     return Vec3(0, 0.005f, zFront - 0.055f);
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
        r.drawBoxModel(lp, ls, vm, mountColor(ad, active));
        // Extra cues so module types read apart at a glance.
        if (ad->slot == AttachSlot::Underbarrel) {
            r.drawBoxModel(lp + Vec3(0, -0.012f, -ls.z * 0.55f), Vec3(0.032f, 0.032f, ls.z * 0.5f), vm,
                           Color(0.09f, 0.09f, 0.10f));
            if (ad->underbarrel == "grenade")
                r.drawBoxModel(lp + Vec3(0, 0.045f, -ls.z * 0.12f), Vec3(0.045f, 0.035f, 0.07f), vm, Color(0.12f, 0.12f, 0.10f));
        }
        if (ad->slot == AttachSlot::Optic) {
            r.drawBoxModel(lp + Vec3(0, 0.012f, -ls.z * 0.5f), Vec3(0.034f, 0.034f, 0.03f), vm, Color(0.05f, 0.05f, 0.06f));
        }
    }
    (void)tex; (void)aspect;
}

} // namespace enc
