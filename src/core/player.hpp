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
    Vec3 pos{0, 1.7f, 0};
    Vec3 vel{0};
    float yaw = 0, pitch = 0;
    float sensScale = 1.0f;                      // [input] sensitivity multiplier (raw mouse counts)
    float health = 100.0f, maxHealth = 100.0f;   // never shown on HUD
    float lastDamageTime = -100.0f;
    bool onGround = false;
    Stance stance = Stance::Stand;
    bool sprinting = false, ads = false, reloading = false;
    float reloadTimer = 0, fireCooldown = 0, recoilPitch = 0, recoilYaw = 0;
    float adsBlend = 0, bobPhase = 0, meleeTimer = 0;
    bool nightVision = false;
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
    void fire(const WeaponLibrary& lib, class Ballistics& ball, class ParticleSystem* fx, class AudioEngine& audio, float now);
    void throwGrenade(bool flash, class ParticleSystem* fx);
};

} // namespace enc
