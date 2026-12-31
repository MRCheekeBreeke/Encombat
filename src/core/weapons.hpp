#pragma once
#include "common.hpp"
#include "ballistics.hpp"

namespace enc {

class WeaponLibrary;

enum class WeaponClass {
    Pistol, MachinePistol, PDW, AssaultRifle, Shotgun, Sniper, LMG, Launcher
};

inline std::string className(WeaponClass c) {
    switch (c) {
        case WeaponClass::Pistol: return "pistol";
        case WeaponClass::MachinePistol: return "machine_pistol";
        case WeaponClass::PDW: return "pdw";
        case WeaponClass::AssaultRifle: return "assault_rifle";
        case WeaponClass::Shotgun: return "shotgun";
        case WeaponClass::Sniper: return "sniper";
        case WeaponClass::LMG: return "lmg";
        case WeaponClass::Launcher: return "launcher";
    }
    return "unknown";
}

enum class AttachSlot {
    Muzzle, Optic, Magazine, Grip, Underbarrel
};

struct AttachmentDef {
    std::string name, category, model, texture;
    AttachSlot slot = AttachSlot::Muzzle;
    float spreadMult = 1, recoilMult = 1, adsTimeMult = 1, velocityMult = 1, magMult = 1, rangeMult = 1;
    bool suppressed = false;
    bool thermal = false;
    int zoom = 1;
    std::string underbarrel;   // "shotgun", "grenade", "flamethrower"
};

struct WeaponDef {
    std::string name;
    // Per-weapon attachment anchors in weapon space (author-time mount points emitted by
    // tools/gunmodels.py). Empty until parsed; hasMount() reports whether a slot was authored.
    std::map<std::string, Vec3> mounts;
    WeaponClass cls = WeaponClass::AssaultRifle;
    std::string model, texture, sound, ammoName;
    AmmoType ammo;
    int magSize = 30, pellets = 1, fireRateRPM = 700;
    float reloadTime = 2.0f, spread = 0.008f, adsSpread = 0.002f, recoil = 0.02f;
    bool automatic = true, explosive = false;
    float explosionRadius = 0;
    // Ballistic grenades (launchers). `fireMode == "projectile"` means the trigger launches a
    // physical grenade/rocket instead of hitscan pellets; `templateName` names another weapon
    // whose ammo (velocity/mass/caliber/damage) is used for the launched round so a launcher
    // can fire a different grenade type (frag / HEAT / incendiary / flash).
    std::string fireMode;
    std::string templateName;
    std::vector<std::string> allowedMuzzle, allowedOptic, allowedMag, allowedGrip, allowedUnderbarrel;
    bool hasMount(const std::string& key, Vec3& out) const {
        auto it = mounts.find(key);
        if (it == mounts.end()) return false;
        out = it->second; return true;
    }
};

// Distinct physical weapon object: identity = (defName + exact sorted attachment set).
// Magazine ammo is owned by the instance and NEVER shared between instances.
struct WeaponInstance {
    uint32_t uid = 0;
    std::string defName;
    std::vector<std::string> attachments; // sorted unique attachment names
    int magAmmo = 0;
    Vec3 pos{0}, vel{0};
    Quat orient = Quat(1,0,0,0);
    bool onGround = false;
    bool picked = false;

    bool identicalTo(const WeaponInstance& o) const {
        return defName == o.defName && attachments == o.attachments;
    }
    bool sameClassAs(const WeaponInstance& o, const WeaponLibrary& lib) const;
    uint32_t identityHash() const;
};

class WeaponLibrary {
public:
    void init(const std::map<std::string, std::string>& weaponDefs,
              const std::map<std::string, std::string>& attachDefs);
    const WeaponDef* get(const std::string& name) const;
    // Resolves a weapon's launched-round definition: its own ammo, or the template weapon's.
    const WeaponDef* projectileSource(const WeaponDef& w) const {
        if (!w.templateName.empty()) {
            const WeaponDef* t = get(w.templateName);
            if (t) return t;
        }
        return &w;
    }
    const AttachmentDef* attachment(const std::string& name) const;
    std::vector<std::string> names(WeaponClass cls) const;
    std::vector<std::string> attachmentsFor(const std::string& weapon, AttachSlot slot) const;
    WeaponInstance create(const std::string& defName, const std::vector<std::string>& attachments = {}) const;
    // Effective stats with all attachments applied
    struct Effective {
        float spread = 0.008f, adsSpread = 0.002f, recoil = 0.02f, velocityMult = 1, adsTimeMult = 1;
        int magSize = 30;
        bool suppressed = false, thermal = false;
        std::string underbarrel;
        int zoom = 1;
    };
    // `stowedSlot` (optional): the module the player put away with key "3". It is skipped
    // for stat modification and reported as absent, so stowing a module has a visible effect.
    Effective effective(const WeaponInstance& w, int stowedSlot = -1) const;
    size_t weaponCount() const { return weapons_.size(); }
    size_t attachmentCount() const { return attachments_.size(); }
private:
    std::map<std::string, WeaponDef> weapons_;
    std::map<std::string, AttachmentDef> attachments_;
};

} // namespace enc
