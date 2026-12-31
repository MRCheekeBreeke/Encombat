#include "weapons.hpp"

namespace enc {

bool WeaponInstance::sameClassAs(const WeaponInstance& o, const WeaponLibrary& lib) const {
    const WeaponDef* a = lib.get(defName);
    const WeaponDef* b = lib.get(o.defName);
    return a && b && a->cls == b->cls;
}

uint32_t WeaponInstance::identityHash() const {
    uint32_t h = 2166136261u;
    auto feed = [&](const std::string& s) {
        for (unsigned char c : s) { h ^= c; h *= 16777619u; }
        h ^= 0xFF; h *= 16777619u;
    };
    feed(defName);
    for (auto& a : attachments) feed(a);
    return h;
}

static WeaponClass parseClass(const std::string& s) {
    if (s == "pistol") return WeaponClass::Pistol;
    if (s == "machine_pistol") return WeaponClass::MachinePistol;
    if (s == "pdw") return WeaponClass::PDW;
    if (s == "shotgun") return WeaponClass::Shotgun;
    if (s == "sniper") return WeaponClass::Sniper;
    if (s == "lmg") return WeaponClass::LMG;
    if (s == "launcher") return WeaponClass::Launcher;
    return WeaponClass::AssaultRifle;
}

static std::map<std::string, std::string> parseKV(const std::string& s) {
    std::map<std::string, std::string> out;
    for (auto& part : split(s, ';')) {
        auto eq = part.find('=');
        if (eq == std::string::npos) continue;
        out[lower(trim(part.substr(0, eq)))] = trim(part.substr(eq + 1));
    }
    return out;
}
static float getF(const std::map<std::string, std::string>& kv, const std::string& k, float def) {
    auto it = kv.find(k); if (it == kv.end()) return def;
    try { return std::stof(it->second); } catch (...) { return def; }
}
static int getI(const std::map<std::string, std::string>& kv, const std::string& k, int def) {
    auto it = kv.find(k); if (it == kv.end()) return def;
    try { return std::stoi(it->second); } catch (...) { return def; }
}
static bool getB(const std::map<std::string, std::string>& kv, const std::string& k, bool def) {
    auto it = kv.find(k); if (it == kv.end()) return def;
    return it->second == "1" || it->second == "true";
}
static std::vector<std::string> getList(const std::map<std::string, std::string>& kv, const std::string& k) {
    auto it = kv.find(k); if (it == kv.end()) return {};
    return split(it->second, ',');
}

void WeaponLibrary::init(const std::map<std::string, std::string>& wdefs,
                         const std::map<std::string, std::string>& adefs) {
    weapons_.clear(); attachments_.clear();
    for (auto& [name, def] : adefs) {
        auto kv = parseKV(def);
        AttachmentDef a;
        a.name = name;
        a.category = kv.count("category") ? kv["category"] : "unknown";
        a.model = kv.count("model") ? kv["model"] : "models/attach_box.emd";
        a.texture = kv.count("texture") ? kv["texture"] : "tex/metal.etx";
        a.slot = AttachSlot::Muzzle;
        if (a.category == "optic" || a.category == "red_dot" || a.category == "holo" ||
            a.category == "prismatic" || a.category == "hybrid" || a.category == "thermal") a.slot = AttachSlot::Optic;
        else if (a.category == "ext_mag") a.slot = AttachSlot::Magazine;
        else if (a.category == "grip") a.slot = AttachSlot::Grip;
        else if (a.category == "underbarrel") a.slot = AttachSlot::Underbarrel;
        a.spreadMult = getF(kv, "spread", 1);
        a.recoilMult = getF(kv, "recoil", 1);
        a.adsTimeMult = getF(kv, "ads_time", 1);
        a.velocityMult = getF(kv, "velocity", 1);
        a.magMult = getF(kv, "mag", 1);
        a.rangeMult = getF(kv, "range", 1);
        a.suppressed = getB(kv, "suppressed", false);
        a.thermal = getB(kv, "thermal", false);
        a.zoom = getI(kv, "zoom", 1);
        a.underbarrel = kv.count("underbarrel") ? kv["underbarrel"] : "";
        attachments_[name] = a;
    }
    for (auto& [name, def] : wdefs) {
        auto kv = parseKV(def);
        WeaponDef w;
        w.name = name;
        w.cls = parseClass(kv.count("class") ? kv["class"] : "assault_rifle");
        w.model = kv.count("model") ? kv["model"] : "models/weapon_generic.emd";
        w.texture = kv.count("texture") ? kv["texture"] : "tex/metal.etx";
        w.sound = kv.count("sound") ? kv["sound"] : "snd/rifle_556.ews";
        w.ammoName = kv.count("ammo") ? kv["ammo"] : "5.56x45";
        w.ammo.name = w.ammoName;
        w.ammo.caliberMM = getF(kv, "caliber", 5.56f);
        w.ammo.muzzleVelocity = getF(kv, "velocity", 850);
        w.ammo.massGrams = getF(kv, "mass", 4);
        w.ammo.dragCoeff = getF(kv, "drag", 0.0012f);
        w.ammo.penetration = getF(kv, "penetration", 1);
        w.ammo.damage = getF(kv, "damage", 35);
        w.magSize = getI(kv, "mag", 30);
        w.pellets = getI(kv, "pellets", 1);
        w.fireRateRPM = getI(kv, "rpm", 700);
        w.reloadTime = getF(kv, "reload", 2.0f);
        w.spread = getF(kv, "spread", 0.008f);
        w.adsSpread = getF(kv, "ads_spread", 0.002f);
        w.recoil = getF(kv, "recoil", 0.02f);
        w.automatic = getB(kv, "auto", true);
        w.explosive = getB(kv, "explosive", false);
        w.explosionRadius = getF(kv, "radius", 0);
        w.fireMode = kv.count("fire_mode") ? kv["fire_mode"] : "";
        w.templateName = kv.count("template") ? kv["template"] : "";
        w.allowedMuzzle = getList(kv, "muzzle");
        w.allowedOptic = getList(kv, "optic");
        w.allowedMag = getList(kv, "ext_mag");
        w.allowedGrip = getList(kv, "grip");
        w.allowedUnderbarrel = getList(kv, "underbarrel");
        // mounts=muzzle:x,y,z|optic:x,y,z|mag:...|grip:...|underbarrel:...
        if (kv.count("mounts")) {
            for (auto& part : split(kv["mounts"], '|')) {
                auto colon = part.find(':');
                if (colon == std::string::npos) continue;
                std::string key = lower(trim(part.substr(0, colon)));
                std::string val = trim(part.substr(colon + 1));
                float xyz[3] = {0, 0, 0};
                int idx = 0;
                for (auto& num : split(val, ',')) {
                    if (idx > 2) break;
                    try { xyz[idx] = std::stof(num); } catch (...) {}
                    ++idx;
                }
                if (idx == 3) w.mounts[key] = Vec3(xyz[0], xyz[1], xyz[2]);
            }
        }
        weapons_[name] = w;
    }
}

const WeaponDef* WeaponLibrary::get(const std::string& name) const {
    auto it = weapons_.find(name);
    return it == weapons_.end() ? nullptr : &it->second;
}
const AttachmentDef* WeaponLibrary::attachment(const std::string& name) const {
    auto it = attachments_.find(name);
    return it == attachments_.end() ? nullptr : &it->second;
}
std::vector<std::string> WeaponLibrary::names(WeaponClass cls) const {
    std::vector<std::string> out;
    for (auto& [k, v] : weapons_) if (v.cls == cls) out.push_back(k);
    return out;
}
std::vector<std::string> WeaponLibrary::attachmentsFor(const std::string& weapon, AttachSlot slot) const {
    const WeaponDef* w = get(weapon);
    if (!w) return {};
    switch (slot) {
        case AttachSlot::Muzzle: return w->allowedMuzzle;
        case AttachSlot::Optic: return w->allowedOptic;
        case AttachSlot::Magazine: return w->allowedMag;
        case AttachSlot::Grip: return w->allowedGrip;
        case AttachSlot::Underbarrel: return w->allowedUnderbarrel;
    }
    return {};
}
WeaponInstance WeaponLibrary::create(const std::string& defName, const std::vector<std::string>& attachments) const {
    static uint32_t nextUid = 1;
    WeaponInstance w;
    w.uid = nextUid++;
    w.defName = defName;
    w.attachments = attachments;
    std::sort(w.attachments.begin(), w.attachments.end());
    w.attachments.erase(std::unique(w.attachments.begin(), w.attachments.end()), w.attachments.end());
    const WeaponDef* d = get(defName);
    w.magAmmo = d ? d->magSize : 0;
    Effective e = effective(w);
    w.magAmmo = e.magSize;
    return w;
}
WeaponLibrary::Effective WeaponLibrary::effective(const WeaponInstance& w, int stowedSlot) const {
    Effective e;
    const WeaponDef* d = get(w.defName);
    if (d) {
        e.spread = d->spread; e.adsSpread = d->adsSpread; e.recoil = d->recoil;
        e.magSize = d->magSize;
    }
    for (auto& a : w.attachments) {
        const AttachmentDef* ad = attachment(a);
        if (!ad) continue;
        if (stowedSlot >= 0 && int(ad->slot) == stowedSlot) continue;
        e.spread *= ad->spreadMult; e.adsSpread *= ad->spreadMult;
        e.recoil *= ad->recoilMult; e.adsTimeMult *= ad->adsTimeMult;
        e.velocityMult *= ad->velocityMult;
        e.magSize = int(e.magSize * ad->magMult);
        e.suppressed = e.suppressed || ad->suppressed;
        e.thermal = e.thermal || ad->thermal;
        e.zoom = std::max(e.zoom, ad->zoom);
        if (!ad->underbarrel.empty()) e.underbarrel = ad->underbarrel;
    }
    return e;
}

} // namespace enc
