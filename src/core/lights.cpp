#include "lights.hpp"
#include <algorithm>

namespace enc {

Vec3 LightSystem::effective(const PointLight& l, float now) {
    float k = l.intensity;
    if (l.flicker > 0.0f) {
        // Two incommensurate sines + a fast jitter: a lamp ballast buzz that never repeats.
        float t = now * 11.0f + l.phase;
        k *= 1.0f + l.flicker * (0.55f * std::sin(t) + 0.30f * std::sin(t * 2.37f + 1.3f) + 0.15f * std::sin(t * 5.9f));
    }
    if (l.life >= 0.0f && l.maxLife > 0.0f) {
        float f = clampf(l.life / l.maxLife, 0.0f, 1.0f);
        k *= f * f;                       // fast fade at the end of a flash
    }
    return l.color * k;
}

Vec3 LightSystem::addDynamic(const Vec3& pos, const Vec3& color, float radius, float intensity,
                             float life, bool flicker, bool shadow) {
    PointLight l;
    l.pos = pos;
    l.color = color;
    l.radius = radius;
    l.intensity = intensity;
    l.life = life;
    l.maxLife = life;
    l.flicker = flicker ? 0.25f : 0.0f;
    l.phase = randf(0.0f, 6.28f);
    l.shadow = shadow;
    l.dynamic = true;
    lights_.push_back(l);
    return effective(lights_.back(), 0.0f);
}

void LightSystem::muzzleFlash(const Vec3& pos, float strength) {
    PointLight l;
    l.pos = pos;
    l.color = Vec3(1.0f, 0.82f, 0.52f);
    l.radius = 9.0f;
    l.intensity = 2.6f * strength;
    l.life = 0.055f;
    l.maxLife = l.life;
    l.dynamic = true;
    lights_.push_back(l);
}

void LightSystem::explosion(const Vec3& pos, float radius, float strength) {
    PointLight l;
    l.pos = pos + Vec3(0, 0.4f, 0);
    l.color = Vec3(1.0f, 0.66f, 0.32f);
    l.radius = std::max(10.0f, radius * 4.5f);
    l.intensity = 4.5f * strength;
    l.life = 0.42f;
    l.maxLife = l.life;
    l.dynamic = true;
    lights_.push_back(l);
}

void LightSystem::update(float dt, float now) {
    (void)now;
    for (auto& l : lights_) {
        if (l.life >= 0.0f) l.life -= dt;
    }
    // Transient lights have maxLife > 0 and count down to (past) zero; permanent map lamps
    // carry life == -1 and maxLife == 0 and are never removed here.
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(),
                                 [](const PointLight& l) { return l.maxLife > 0.0f && l.life <= 0.0f; }),
                  lights_.end());
}

void LightSystem::select(const Vec3& camPos, int maxCount, std::vector<int>& out) const {
    out.clear();
    if (lights_.empty() || maxCount <= 0) return;
    struct Cand { int idx; float score; };
    std::vector<Cand> cand;
    cand.reserve(lights_.size());
    for (int i = 0; i < int(lights_.size()); ++i) {
        const PointLight& l = lights_[i];
        if (l.life >= 0.0f && l.life <= 0.0f) continue;
        float d = glm::length(l.pos - camPos);
        if (d > l.radius + 60.0f) continue;            // far past its own reach
        float reach = std::max(0.05f, 1.0f - d / (l.radius * 1.5f));
        float score = l.intensity * reach * reach * (l.shadow ? 1.35f : 1.0f);
        cand.push_back({i, score});
    }
    int n = std::min<int>(maxCount, int(cand.size()));
    std::partial_sort(cand.begin(), cand.begin() + n, cand.end(),
                      [](const Cand& a, const Cand& b) { return a.score > b.score; });
    for (int i = 0; i < n; ++i) out.push_back(cand[i].idx);
}

} // namespace enc
