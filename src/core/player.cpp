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
}

void Player::switchWeapon() {
    if (!hasWeapon[0] && !hasWeapon[1]) return;
    activeSlot = 1 - activeSlot;
    reloadTimer = 0; reloading = false;
    ads = false;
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

void Player::fire(const WeaponLibrary& lib, Ballistics& ball, ParticleSystem* fx, AudioEngine& audio, float now) {
    (void)now;
    WeaponInstance* w = active();
    if (!w || reloading || fireCooldown > 0) return;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;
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

void Player::renderViewModel(Renderer& r, ModelManager& models, TextureManager& tex,
                             const WeaponLibrary& lib, float aspect) const {
    WeaponInstance* w = const_cast<Player*>(this)->active();
    if (!w) return;
    const WeaponDef* d = lib.get(w->defName);
    if (!d) return;
    // View-model rendered in camera space, then transformed by inverse view? Simpler:
    // build a world transform offset from camera eye along forward/right/up.
    Camera c = camera();
    Vec3 fwd = c.forward(), right = c.right(), up = glm::normalize(glm::cross(right, fwd));
    float bob = std::sin(bobPhase) * 0.006f * (1.0f - adsBlend);
    Vec3 base = c.pos + fwd * (0.62f + adsBlend * 0.06f)
              + right * (0.22f - adsBlend * 0.22f) - up * (0.21f - adsBlend * 0.05f)
              + right * bob - up * (reloading ? 0.15f : 0.0f);
    Mat4 orient = glm::lookAt(Vec3(0), fwd, up);
    Mat4 m = glm::translate(glm::identity<Mat4>(), base) * glm::inverse(orient);
    // Viewmodel scale: gun meshes are authored ~1 m long; 0.5 gives a believable on-screen size.
    m = m * glm::scale(glm::identity<Mat4>(), Vec3(0.40f));
    const Model* model = models.load(d->model);
    if (model) {
        models.draw(model, m, Color(1.55f,1.55f,1.60f,1));
    } else {
        r.drawBox(base, Vec3(0.06f, 0.09f, 0.55f), Color(0.22f,0.24f,0.26f));
        r.drawBox(base + fwd * 0.35f, Vec3(0.025f, 0.025f, 0.3f), Color(0.1f));
    }
    // attachments visual indicators
    for (auto& a : w->attachments) {
        const AttachmentDef* ad = lib.attachment(a);
        if (!ad) continue;
        Vec3 off = base + fwd * (ad->slot == AttachSlot::Muzzle ? 0.30f : (ad->slot == AttachSlot::Optic ? 0.0f : 0.05f));
        off += up * (ad->slot == AttachSlot::Optic ? 0.06f : -0.03f);
        r.drawBox(off, Vec3(0.035f, 0.035f, ad->slot == AttachSlot::Muzzle ? 0.14f : 0.05f),
                  ad->thermal ? Color(0.1f,0.4f,0.4f) : Color(0.12f,0.13f,0.15f));
    }
    (void)tex; (void)aspect;
}

} // namespace enc
