#pragma once
#include "common.hpp"
#include "player.hpp"

namespace enc {

class HUD {
public:
    void render(class Renderer& r, class Text& text, class TextureManager& tex,
                const Player& p, const class World& world, const class WeaponLibrary& lib,
                const std::string& prompt, float now);
    void hitMarker(float now) { lastHit_ = now; }
    void setMessage(const std::string& s, float now) { msg_ = s; msgTime_ = now; }
    // cl_hud / cl_hudscale / cl_crosshair (read from cvars by Game::applyCvars).
    void setVisible(bool v) { visible_ = v; }
    bool visible() const { return visible_; }
    void setScale(float k) { scale_ = k; }
    void setCrosshair(bool on) { crosshair_ = on; }
    float scale() const { return scale_; }
    bool crosshair() const { return crosshair_; }
    // Compass bearing math, exposed for tests: the HUD strip shows `heading` degrees at its
    // centre marker and a cardinal label `name` at horizontal offset `offsetX` from it.
    // yaw 0 = north (-Z); turning right decreases yaw, so the heading is -yaw.
    struct CompassMark { float heading; int index; const char* name; float diff; };
    static CompassMark compassMark(float yawRad, int i);
private:
    float lastHit_ = -100;
    std::string msg_;
    float msgTime_ = -100;
    bool visible_ = true;
    bool crosshair_ = true;
    float scale_ = 1.0f;
};

} // namespace enc
