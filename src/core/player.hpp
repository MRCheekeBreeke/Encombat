#pragma once
#include "common.hpp"
#include "weapons.hpp"
#include "input.hpp"
#include "camera.hpp"

namespace enc {

enum class Stance { Stand, Crouch, Prone };

struct Grenade {
    Vec3 pos, vel;
    Quat orient;
    Vec3 angVel;
    bool flash = false;
    float fuse = 2.5f;
    bool alive = true;
};

struct Player {
    int id = 0;
    std::string name = "Operator";
    // pos is the FEET position. The camera sits at pos + eyeHeight(), the collision capsule
    // occupies [pos.y, pos.y + stanceHeight()].
    Vec3 pos{0, 0.0f, 0};
    Vec3 vel{0};
    float eyeBlend = 1.68f;      // smoothed eye height (stance transitions)
    bool blockedStand = false;   // crouched because there is no room to stand up
    float landDip = 0.0f;        // small camera dip after landing
    float jumpBuffer = 0.0f;     // pressed-jump buffered for a few frames
    float lastFloorY = 0.0f;     // last floor height found under the capsule
    int jumpCount = 0;           // total jumps performed (diagnostics)
    int wallHits = 0;
    float yaw = 0, pitch = 0;
    float sensScale = 1.0f;                      // [input] sensitivity multiplier (raw mouse counts)
    float health = 100.0f, maxHealth = 100.0f;   // never shown on HUD
    float lastDamageTime = -100.0f;
    bool onGround = false;
    bool noclip = false;          // free flight: no gravity, no capsule collision
    float noclipSpeed = 1.0f;     // Shift doubles, Ctrl halves
    Stance stance = Stance::Stand;
    bool sprinting = false, ads = false, reloading = false;
    float reloadTimer = 0, fireCooldown = 0, recoilPitch = 0, recoilYaw = 0;
    float adsBlend = 0, bobPhase = 0, meleeTimer = 0;
    bool nightVision = false;
    // Key "3": cycles which weapon module is fitted/active — Off -> Muzzle -> Optic ->
    // Magazine -> Grip -> Underbarrel -> Off. Only modules the gun allows are cycled;
    // Off means the module is detached from the model (and its stats are not applied
    // while it is stowed, so the toggle is visible and gameplay-meaningful).
    // Key "3": switch the trigger to the underbarrel module fitted on the active weapon
    // (shotgun / grenade launcher / flamethrower). Toggles between the host weapon and
    // the module; the module recharges its shells automatically.
    bool underbarrelActive = false;
    const AttachmentDef* underbarrelModule(const WeaponLibrary& lib) const;
    bool toggleUnderbarrel(const WeaponLibrary& lib);   // key 3, returns true if toggled
    int wModuleAmmo = 0, moduleCap = 0;
    float moduleRegen = 0, moduleCooldown = 0;
    void fireModule(const WeaponLibrary& lib, Ballistics& ball, class ParticleSystem* fx, class AudioEngine& audio);
    int fragCount = 4, flashCount = 2;
    std::map<std::string, int> reserve;   // ammoName -> reserve rounds
    WeaponInstance slots[2];
    int activeSlot = 0;
    bool hasWeapon[2] = {false, false};
    float damageFlash = 0;
    int kills = 0, deaths = 0;

    WeaponInstance* active() { return hasWeapon[activeSlot] ? &slots[activeSlot] : nullptr; }
    void giveWeapon(const WeaponInstance& w, int slot = -1);
    void switchWeapon();                    // keys 1 and 2 both do this
    bool reload(const WeaponLibrary& lib);
    void takeDamage(float amount, float now, class ParticleSystem* fx = nullptr);
    void update(float dt, float now, Input& input, class World& world,
                const WeaponLibrary& lib, class ParticleSystem* fx, class Ballistics& ball,
                class AudioEngine& audio, bool allowInput);
    void renderViewModel(class Renderer& r, class ModelManager& models, class TextureManager& tex,
                         const WeaponLibrary& lib, float screenAspect) const;
    Camera camera() const;
    float eyeHeight() const;
    // Collision capsule height for the current stance (full body height).
    float stanceHeight() const;
    static float stanceHeight(Stance s);
    bool fitsAt(class World& world, Stance s) const;
    void fire(const WeaponLibrary& lib, class Ballistics& ball, class ParticleSystem* fx, class AudioEngine& audio, float now);
    void throwGrenade(bool flash, class ParticleSystem* fx);
};

} // namespace enc
