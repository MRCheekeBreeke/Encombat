#pragma once
#include "common.hpp"
#include <vector>

namespace enc {

// A point light in the world: street lamps, muzzle flashes, explosions, fire particles.
// The lighting model is the classic key + fill + hemisphere ambient of the 3D shader plus
// an additive sum over the nearest point lights, so a night level built mostly of lamps
// reads as pools of warm light on a cold ambient rather than a flat dim wash.
struct PointLight {
    Vec3 pos{0};
    Vec3 color{1, 1, 1};
    float radius = 12.0f;      // cut-off distance (attenuation reaches 0 here)
    float intensity = 1.0f;    // linear scale on the colour
    float life = -1.0f;        // seconds remaining; transient lights count down through 0
    float maxLife = 0.0f;      // > 0 marks a transient light (expires when life <= 0)
    float flicker = 0.0f;      // 0 = steady, >0 = fire/lamp flicker amount
    float phase = 0.0f;
    bool shadow = false;       // casts a real shadow (only a few: shadow casting costs a pass)
    bool dynamic = false;      // spawned at runtime (muzzle flash / explosion)
};

// The set of lights alive this frame. Kept tiny and flat: the renderer only ever looks at the
// nearest N (uLightCount) and the rest are dropped at submission time.
class LightSystem {
public:
    void clear() { lights_.clear(); }
    void clearDynamic() {
        lights_.erase(std::remove_if(lights_.begin(), lights_.end(),
                                     [](const PointLight& l) { return l.dynamic; }), lights_.end());
    }
    PointLight& add(const PointLight& l) { lights_.push_back(l); return lights_.back(); }
    Vec3 addDynamic(const Vec3& pos, const Vec3& color, float radius, float intensity, float life,
                    bool flicker = false, bool shadow = false);
    // Muzzle flash / explosion helpers (short-lived, bright, no shadow).
    void muzzleFlash(const Vec3& pos, float strength = 1.0f);
    void explosion(const Vec3& pos, float radius, float strength = 1.0f);
    void update(float dt, float now);
    size_t count() const { return lights_.size(); }
    const std::vector<PointLight>& lights() const { return lights_; }
    std::vector<PointLight>& lightsMut() { return lights_; }
    // The lights that matter for a camera position: sorted by contribution and truncated to
    // `maxCount`. Returns indices into lights() so callers keep the original objects.
    void select(const Vec3& camPos, int maxCount, std::vector<int>& out) const;
    // Current flicker-modified colour of a light (stable across a frame).
    static Vec3 effective(const PointLight& l, float now);
private:
    std::vector<PointLight> lights_;
};

} // namespace enc
