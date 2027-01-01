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
    float baseFov = 75.0f;                       // cl_fov * cl_fovscale (Game::applyCvars)
    float zoomFov = 1.0f;                        // r_zoom: >1 magnifies, <1 widens (0.3..4)
    bool autoReload = false;                     // cl_autoreload: start reload when the mag runs dry
    bool autoJump = false;                       // phys_autojump: holding Space keeps jumping
    bool sprintToggle = false;                   // cl_sprinttoggle: Shift toggles sprint instead of holding
    bool sprintLatched = false;                  // sprint toggle state
    bool frozen = false;                         // freeze/unfreeze: no movement, look still works
    bool thirdPerson = false;                    // cl_thirdperson: shoulder camera
    float breathHold = 0.0f;                     // hold_breath: seconds of steady (tight-spread) aim left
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
    // --- view-model animation state (v2 skeleton clips: idle/fire/reload/melee/draw/inspect)
    float viewTime = 0.0f;         // continuous clock for the looping idle sway
    float fireAnimT = -1.0f;       // >= 0 while the fire clip plays (reset by fire(), advanced in update)
    float reloadAnimLen = 1.0f;    // length of the current reload, for clip normalisation
    bool reloadTactical = false;   // reload keeps the chambered round (fire clip = mag swap only)
    float drawAnimT = -1.0f;       // >= 0 while the draw / equip clip plays (weapon switch, module swap)
    float inspectTimer = 0.0f;     // > 0 while the inspect clip plays; starts after a long idle
    float idleTime = 0.0f;         // idle clock: an inspect kicks in after ~14 s of no action
    bool moduleSwapAnim = false;   // the running draw clip hands over to the underbarrel module
    // --- sprint stamina (Shift): a finite sprint pool. Sprinting drains it, standing/walking
    // refills it; at zero the player is exhausted and has to wait for a partial refill before
    // sprinting again (hysteresis so it does not stutter on the boundary).
    float stamina = 1.0f, staminaMax = 1.0f;
    bool exhausted = false;
    float staminaDrain = 0.22f;     // units/s while sprinting (about 4.5 s of full sprint)
    float staminaRegen = 0.26f;     // units/s while not sprinting
    float exhaustRecover = 0.28f;   // fraction that must be regained before sprinting again
    // --- movement / physics tuning (driven by phys_* cvars through Game::applyCvars)
    float gravity = 15.0f;           // m/s^2 (was a hard-coded 15)
    float jumpSpeed = 5.4f;          // m/s take-off speed (jump height = v^2 / 2g)
    float runSpeed = 4.8f, sprintSpeed = 7.2f, crouchSpeed = 3.0f, proneSpeed = 1.5f;
    float moveAccel = 12.0f, airAccel = 3.0f;
    float friction = 1.0f;           // ground traction: how fast velocity aligns with the wish dir
    float airControl = 1.0f;         // multiplier on air acceleration
    float stepHeight = 0.45f;        // max ledge a walking player climbs (stairs, kerbs, crates)
    float slideSlope = 1.0f;         // terrain slide strength on steep ground
    float terminalVel = 55.0f;       // m/s fall speed cap
    // Diagnostics: how far the capsule climbed a ledge this frame (for the step-smoothing dip)
    float stepSmooth = 0.0f;
    float sprintFovBlend = 0.0f;    // smoothed sprint FOV kick (0..1)
    // --- aim down sights: optic zoom + scope overlay for long-range optics
    bool reloadStartSound = false, reloadEndSound = false, reloadBoltSound = false;
    float switchSoundTimer = -1.0f;
    float adsZoom = 1.0f;           // current optic magnification (smoothly moves towards target)
    float adsZoomSmooth = 1.0f;
    float scopeZoom() const;                     // optical magnification from the fitted optic
    bool scopeActive(const WeaponLibrary& lib) const;   // true while ADS through a magnified optic
    bool nightVision = false;
    // Key "3": cycles which weapon module is fitted/active — Off -> Muzzle -> Optic ->
    // Magazine -> Grip -> Underbarrel -> Off. Only modules the gun allows are cycled;
    // Off means the module is detached from the model (and its stats are not applied
    // while it is stowed, so the toggle is visible and gameplay-meaningful).
    // Key "3": switch the trigger to the underbarrel module fitted on the active weapon
    // (shotgun / grenade launcher / flamethrower). Toggles between the host weapon and
    // the module. Each module has its own magazine drawn from its own reserve ammo
    // (12ga / 40mm / flamer fuel) and is reloaded by hand with R, exactly like a gun.
    bool underbarrelActive = false;
    const AttachmentDef* underbarrelModule(const WeaponLibrary& lib) const;
    bool toggleUnderbarrel(const WeaponLibrary& lib);   // key 3, returns true if toggled
    int wModuleAmmo = 0, moduleCap = 0;
    float moduleReloadTimer = 0, moduleCooldown = 0, moduleReloadLen = 1.0f;
    bool moduleReloading = false, moduleReloadStart = false, moduleReloadEnd = false;
    bool moduleReloadBolt = false;
    bool moduleInit = false;        // first frame a module is seen: load the magazine from the pool
    void fireModule(const WeaponLibrary& lib, Ballistics& ball, class ParticleSystem* fx, class AudioEngine& audio);
    // Module magazine helpers (see update()/fireModule()).
    const char* moduleAmmoName(const AttachmentDef* m) const;   // 12ga | 40mm | flamer
    int moduleMagSize(const AttachmentDef* m) const;            // 4 | 2 | 96 (flamer: pressure units)
    bool reloadModule(const WeaponLibrary& lib, class AudioEngine& audio);
    void syncModuleAmmo(const WeaponLibrary& lib);              // after equip / weapon switch
    // Sounds the player owns (steps, landing, breath): emitted from update() so they follow
    // the current surface/material under the feet.
    std::string surfaceSound = "concrete";      // concrete | metal | wood | gravel | grass | snow
    // Called whenever a footstep is emitted: game.cpp hooks this to make noise the AI/world
    // reacts to and to keep the surface in sync with the floor material.
    std::function<void(const std::string&, float)> onFootstep;
    // Key 1/2: the game hooks this so the weapon in hand is dropped on the ground as a
    // physics body before the switch, instead of vanishing from the slot.
    std::function<void()> onSwitchRequest;
    // Fired at the muzzle whenever a shot goes off: Game turns it into a short-lived point
    // light so shooting in a dark tunnel actually lights the walls.
    std::function<void(const Vec3&)> onMuzzleFlash;
    int stepVariant = 0;
    float stepAccum = 0.0f;
    float breathTimer = 0.0f;
    bool wasOnGround = false;
    float airTime = 0.0f;
    int fragCount = 4, flashCount = 2;
    // --- grenades: holding G / Q cradles a live grenade in the left hand and the throw
    // happens on release. A frag with the pin pulled cooks down; held too long it goes off
    // in the hand. The flashbang has a longer, non-lethal-in-hand timer.
    bool grenadeHeld = false, grenadeHeldFlash = false;
    float grenadeHoldT = 0.0f;      // how long the grenade has been in the hand (s)
    float cookFuse = 0.0f;          // remaining fuse of the grenade in the hand (s)
    float cookDrift = 0.0f;         // 0 = far from blowing, 1 = about to detonate
    int grenadeBlowups = 0;         // diagnostics: frags that detonated in the hand
    bool grenadeBlowupPending = false;   // set for one frame: the held grenade went off; Game detonates it
    bool grenadeBlowupFlash = false;
    float grenadeHoldLimit() const { return grenadeHeldFlash ? 3.4f : 2.6f; }
    float grenadeDrift() const { return std::min(1.0f, std::max(0.0f, (grenadeHoldLimit() - cookFuse) / grenadeHoldLimit())); }
    std::map<std::string, int> reserve;   // ammoName -> reserve rounds
    WeaponInstance slots[2];
    int activeSlot = 0;
    bool hasWeapon[2] = {false, false};
    float damageFlash = 0;
    int kills = 0, deaths = 0;

    WeaponInstance* active() { return hasWeapon[activeSlot] ? &slots[activeSlot] : nullptr; }
    const WeaponInstance* active() const { return hasWeapon[activeSlot] ? &slots[activeSlot] : nullptr; }
    const AttachmentDef* opticModule(const WeaponLibrary& lib) const;
    void giveWeapon(const WeaponInstance& w, int slot = -1);
    void switchWeapon();                    // keys 1 and 2 both do this
    void startDraw(bool moduleSwap = false); // play the draw / equip clip
    bool reload(const WeaponLibrary& lib);
    void takeDamage(float amount, float now, class ParticleSystem* fx = nullptr);
    void update(float dt, float now, Input& input, class World& world,
                const WeaponLibrary& lib, class ParticleSystem* fx, class Ballistics& ball,
                class AudioEngine& audio, bool allowInput);
    void renderViewModel(class Renderer& r, class ModelManager& models, class TextureManager& tex,
                         const WeaponLibrary& lib, float screenAspect) const;
    // Samples the view-model clip stack (idle base; reload replaces; fire/melee on top) into
    // per-bone model-space matrices for `model`.
    void viewPose(const class Model* model, std::vector<Mat4>& outWorld) const;
    Camera camera() const;
    float eyeHeight() const;
    // Collision capsule height for the current stance (full body height).
    float stanceHeight() const;
    static float stanceHeight(Stance s);
    bool fitsAt(class World& world, Stance s) const;
    void fire(const WeaponLibrary& lib, class Ballistics& ball, class ParticleSystem* fx, class AudioEngine& audio, float now);
    void throwGrenade(bool flash, class ParticleSystem* fx);
    bool startGrenadeHold(bool flash);      // G/Q down: cradle a live grenade in the left hand
    void releaseGrenade(class ParticleSystem* fx);   // G/Q released: throw it
};

} // namespace enc
