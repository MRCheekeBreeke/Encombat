#pragma once
#include "common.hpp"
#include "camera.hpp"

namespace enc {

enum class ParticleKind { Smoke, Fire, Spark, Debris, Dust, Blood, Explosion, Flash };

struct Particle {
    ParticleKind kind = ParticleKind::Smoke;
    Vec3 pos, vel;
    float life = 0, maxLife = 1;
    float size = 0.5f, grow = 0.5f;
    Color color{1,1,1,1};
    float gravity = 0, drag = 0.5f;
};

struct ScreenEffect {
    float x = 0.5f, y = 0.5f;  // normalized
    float scale = 0.2f;
    float life = 0, maxLife = 1;
    std::string texture;
    Color color{1,1,1,1};
};

class ParticleSystem {
public:
    void spawn(ParticleKind kind, const Vec3& pos, const Vec3& vel = Vec3(0), float scale = 1.0f);
    void spawnImpact(const Vec3& pos, const Vec3& normal, int material);
    void spawnExplosion(const Vec3& pos, float radius);
    void spawnMuzzleFlash(const Vec3& pos, const Vec3& dir);
    void screenEffect(const std::string& tex, float x, float y, float scale, float life, const Color& col = Color(1,1,1,1));
    void update(float dt);
    void render3D(class Renderer& r, const Camera& cam, class TextureManager& tex);
    void render2D(class Renderer& r, class TextureManager& tex);
    void clear() { particles_.clear(); screen_.clear(); }
    size_t count() const { return particles_.size(); }
private:
    std::vector<Particle> particles_;
    std::vector<ScreenEffect> screen_;
};

} // namespace enc
