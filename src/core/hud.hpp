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
private:
    float lastHit_ = -100;
    std::string msg_;
    float msgTime_ = -100;
};

} // namespace enc
