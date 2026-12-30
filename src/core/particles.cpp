#include "particles.hpp"
#include "renderer.hpp"
#include "texture.hpp"

namespace enc {

void ParticleSystem::spawn(ParticleKind kind, const Vec3& pos, const Vec3& vel, float scale) {
    Particle p;
    p.kind = kind; p.pos = pos; p.vel = vel;
    switch (kind) {
        case ParticleKind::Smoke:
            p.maxLife = randf(1.4f, 3.0f); p.size = 0.5f * scale; p.grow = 0.9f * scale;
            p.color = Color(0.28f,0.28f,0.30f,0.6f); p.gravity = -0.15f; p.drag = 1.1f; break;
        case ParticleKind::Fire:
            p.maxLife = randf(0.25f, 0.6f); p.size = 0.35f * scale; p.grow = 0.25f * scale;
            p.color = Color(1.0f, randf(0.35f,0.75f), 0.1f, 0.95f); p.gravity = -1.5f; p.drag = 0.8f; break;
        case ParticleKind::Spark:
            p.maxLife = randf(0.25f, 0.8f); p.size = 0.08f * scale; p.grow = -0.05f;
            p.color = Color(1.0f, 0.85f, 0.35f, 1); p.gravity = -9.8f; p.drag = 0.3f; break;
        case ParticleKind::Debris:
            p.maxLife = randf(0.6f, 1.5f); p.size = 0.12f * scale; p.grow = 0;
            p.color = Color(0.4f,0.38f,0.35f,1); p.gravity = -9.8f; p.drag = 0.1f; break;
        case ParticleKind::Dust:
            p.maxLife = randf(0.7f, 1.6f); p.size = 0.4f * scale; p.grow = 0.7f * scale;
            p.color = Color(0.55f,0.50f,0.42f,0.45f); p.gravity = -0.4f; p.drag = 1.4f; break;
        case ParticleKind::Blood:
            p.maxLife = randf(0.4f, 1.0f); p.size = 0.14f * scale; p.grow = -0.05f;
            p.color = Color(0.6f,0.02f,0.02f,0.9f); p.gravity = -9.8f; p.drag = 0.2f; break;
        case ParticleKind::Explosion:
            p.maxLife = randf(0.3f, 0.7f); p.size = 1.2f * scale; p.grow = 2.0f * scale;
            p.color = Color(1.0f, 0.45f, 0.08f, 1); p.gravity = -1.0f; p.drag = 1.6f; break;
        case ParticleKind::Flash:
            p.maxLife = 0.07f; p.size = 0.6f * scale; p.grow = 0.2f;
            p.color = Color(1,0.9f,0.55f,1); p.gravity = 0; p.drag = 0; break;
    }
    p.life = p.maxLife;
    particles_.push_back(p);
    if (particles_.size() > 4000) particles_.erase(particles_.begin(), particles_.begin() + 500);
}

void ParticleSystem::spawnImpact(const Vec3& pos, const Vec3& normal, int material) {
    for (int i = 0; i < 8; ++i) {
        Vec3 v = normal * randf(1, 4) + Vec3(randf(-3,3), randf(-1,4), randf(-3,3));
        spawn(material == 4 ? ParticleKind::Blood : ParticleKind::Spark, pos, v, 0.7f);
    }
    for (int i = 0; i < 4; ++i) {
        Vec3 v = normal * randf(0.2f, 1.0f) + Vec3(randf(-0.5f,0.5f), randf(0,0.8f), randf(-0.5f,0.5f));
        spawn(material == 1 ? ParticleKind::Dust : ParticleKind::Smoke, pos, v, 0.6f);
    }
}

void ParticleSystem::spawnExplosion(const Vec3& pos, float radius) {
    for (int i = 0; i < 24; ++i) {
        Vec3 v(randf(-1,1), randf(-0.3f,1), randf(-1,1));
        v = glm::normalize(v) * randf(2, 9) * (radius / 3.0f);
        spawn(ParticleKind::Explosion, pos, v, radius / 3.0f);
    }
    for (int i = 0; i < 28; ++i) {
        Vec3 v(randf(-1,1), randf(0,1.2f), randf(-1,1));
        v = glm::normalize(v) * randf(1, 5);
        spawn(ParticleKind::Smoke, pos, v, radius / 2.0f);
    }
    for (int i = 0; i < 25; ++i) {
        Vec3 v(randf(-1,1), randf(0,1), randf(-1,1));
        spawn(ParticleKind::Spark, pos, glm::normalize(v) * randf(6, 18), 1.0f);
    }
}

void ParticleSystem::spawnMuzzleFlash(const Vec3& pos, const Vec3& dir) {
    for (int i = 0; i < 3; ++i)
        spawn(ParticleKind::Flash, pos, dir * randf(0.5f, 2.0f), 0.8f);
    for (int i = 0; i < 2; ++i)
        spawn(ParticleKind::Smoke, pos, dir * 1.5f + Vec3(randf(-.3f,.3f), randf(0,.4f), randf(-.3f,.3f)), 0.35f);
}

void ParticleSystem::screenEffect(const std::string& tex, float x, float y, float scale, float life, const Color& col) {
    ScreenEffect e; e.texture = tex; e.x = x; e.y = y; e.scale = scale; e.life = life; e.maxLife = life; e.color = col;
    screen_.push_back(e);
    if (screen_.size() > 64) screen_.erase(screen_.begin());
}

void ParticleSystem::update(float dt) {
    for (auto it = particles_.begin(); it != particles_.end(); ) {
        it->life -= dt;
        if (it->life <= 0) { it = particles_.erase(it); continue; }
        it->vel.y += it->gravity * dt;
        it->vel *= std::max(0.0f, 1.0f - it->drag * dt);
        it->pos += it->vel * dt;
        it->size = std::max(0.01f, it->size + it->grow * dt);
        ++it;
    }
    for (auto it = screen_.begin(); it != screen_.end(); ) {
        it->life -= dt;
        if (it->life <= 0) it = screen_.erase(it); else ++it;
    }
}

void ParticleSystem::render3D(Renderer& r, const Camera& cam, TextureManager& tex) {
    static const std::map<ParticleKind, std::string> texNames = {
        {ParticleKind::Smoke, "tex/smoke.etx"},
        {ParticleKind::Fire, "tex/fire.etx"},
        {ParticleKind::Explosion, "tex/fire.etx"},
        {ParticleKind::Dust, "tex/smoke.etx"},
        {ParticleKind::Flash, "tex/flash.etx"},
        {ParticleKind::Spark, "tex/spark.etx"},
        {ParticleKind::Debris, "tex/spark.etx"},
        {ParticleKind::Blood, "tex/blood.etx"},
    };
    // crude depth sort back-to-front
    std::vector<size_t> order(particles_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return glm::length(particles_[a].pos - cam.pos) > glm::length(particles_[b].pos - cam.pos);
    });
    for (size_t idx : order) {
        const Particle& p = particles_[idx];
        float t = p.life / p.maxLife;
        Color c = p.color;
        c.a *= (p.kind == ParticleKind::Fire || p.kind == ParticleKind::Flash) ? t : (1.0f - t);
        if (c.a <= 0.01f) continue;
        Vec3 right = glm::normalize(cam.right());
        Vec3 up = glm::normalize(glm::cross(cam.forward(), cam.right()) * -1.0f);
        unsigned tid = tex.get(texNames.at(p.kind));
        r.drawQuad3D(p.pos, right, up, p.size, p.size, c, tid);
    }
}

void ParticleSystem::render2D(Renderer& r, TextureManager& tex) {
    for (auto& e : screen_) {
        float t = e.life / e.maxLife;
        Color c = e.color; c.a *= t;
        float s = e.scale * r.height();
        unsigned id = tex.get(e.texture);
        r.drawImage2D(e.x * r.width() - s * 0.5f, e.y * r.height() - s * 0.5f, s, s, id, c);
    }
}

} // namespace enc
