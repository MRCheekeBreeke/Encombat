#include "hud.hpp"
#include "renderer.hpp"
#include "text.hpp"
#include "texture.hpp"
#include "world.hpp"
#include "weapons.hpp"

namespace enc {

void HUD::render(Renderer& r, Text& text, TextureManager& tex,
                 const Player& p, const World& world, const WeaponLibrary& lib,
                 const std::string& prompt, float now) {
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f;
    Color white(0.92f, 0.95f, 0.96f);
    Color accent(0.55f, 0.85f, 0.30f);   // MW3 lime accent
    Color dim(0.55f, 0.60f, 0.62f, 0.75f);

    // Compass strip (top center)
    float cx = W * 0.5f;
    float yawDeg = glm::degrees(p.yaw);
    r.drawRect2D(cx - 240*s, 0, 480*s, 30*s, Color(0.02f,0.03f,0.04f,0.55f));
    r.drawRect2D(cx - 240*s, 30*s, 480*s, 1*s, Color(0.7f,0.85f,0.65f,0.35f));
    static const char* dirs[] = {"N","NE","E","SE","S","SW","W","NW"};
    for (int i = -3; i <= 3; ++i) {
        float degrees = std::floor(yawDeg / 45.0f) * 45.0f + i * 45.0f;
        int idx = ((int(std::round(degrees / 45.0f)) % 8) + 8) % 8;
        float diff = degrees - yawDeg;
        float x = cx + diff * 3.2f * s;
        if (x > cx - 230*s && x < cx + 230*s) {
            text.drawCentered(r, x, 6*s, dirs[idx], 14*s, idx == 0 ? accent : white, false);
            r.drawRect2D(x - 0.5f*s, 24*s, 1*s, 6*s, Color(0.8f,0.9f,0.8f,0.5f));
        }
    }
    r.drawRect2D(cx - 1*s, 20*s, 2*s, 12*s, accent);

    // Minimap (top left): tactical 2082 grid showing nearby walls
    float mx = 24*s, my = 24*s, ms = 148*s;
    r.drawRect2D(mx, my, ms, ms, Color(0.03f,0.05f,0.06f,0.65f));
    r.drawRectOutline2D(mx, my, ms, ms, Color(0.45f,0.65f,0.55f,0.55f), 1*s);
    float scale = 1.4f * s;
    float cosY = std::cos(-p.yaw), sinY = std::sin(-p.yaw);
    auto toMap = [&](const Vec3& wp) -> Vec2 {
        Vec2 d(wp.x - p.pos.x, wp.z - p.pos.z);
        float rx = d.x * cosY - d.y * sinY;
        float ry = d.x * sinY + d.y * cosY;
        return Vec2(mx + ms*0.5f + rx * scale, my + ms*0.5f + ry * scale);
    };
    for (auto& b : world.level().boxes) {
        if (!b.solid || b.size.y < 0.4f) continue;
        Vec2 a = toMap(b.pos - b.size * 0.5f);
        Vec2 c = toMap(b.pos + b.size * 0.5f);
        if (c.x < mx || a.x > mx + ms || c.y < my || a.y > my + ms) continue;
        r.drawRectOutline2D(std::min(a.x,c.x), std::min(a.y,c.y),
                            std::max(2.0f, std::abs(c.x-a.x)), std::max(2.0f, std::abs(c.y-a.y)),
                            Color(0.45f,0.55f,0.50f,0.55f), 1*s);
    }
    r.drawRect2D(mx + ms*0.5f - 4*s, my + ms*0.5f - 4*s, 8*s, 8*s, accent);
    r.drawRect2D(mx + ms*0.5f - 1*s, my + ms*0.5f - 14*s, 2*s, 10*s, accent);
    text.draw(r, mx + 6*s, my + ms - 18*s, "SECTOR // 2082", 10*s, dim, false);

    // Crosshair (dynamic spread)
    WeaponInstance* w = const_cast<Player*>(&p)->active();
    const WeaponDef* d = w ? lib.get(w->defName) : nullptr;
    float spread = (d ? (p.ads ? d->adsSpread : d->spread) : 0.01f) * 900.0f * s;
    float gap = clampf(spread, 4*s, 26*s) + (p.sprinting ? 10*s : 0);
    float len = 7*s;
    Color ch = p.ads ? Color(accent.r,accent.g,accent.b,0.7f) : Color(0.9f,0.95f,0.9f,0.85f);
    r.drawRect2D(cx - gap - len, H*0.5f - 1*s, len, 2*s, ch);
    r.drawRect2D(cx + gap, H*0.5f - 1*s, len, 2*s, ch);
    r.drawRect2D(cx - 1*s, H*0.5f - gap - len, 2*s, len, ch);
    r.drawRect2D(cx - 1*s, H*0.5f + gap, 2*s, len, ch);
    if (now - lastHit_ < 0.16f) {
        float a = 1.0f - (now - lastHit_) / 0.16f;
        Color hc(1,0.2f,0.15f,a);
        for (int k = -1; k <= 1; k += 2) {
            r.drawRect2D(cx + k*8*s - 1*s, H*0.5f - 8*s, 2*s, 4*s, hc);
            r.drawRect2D(cx + k*8*s - 1*s, H*0.5f + 4*s, 2*s, 4*s, hc);
        }
        r.drawRect2D(cx - 14*s, H*0.5f - 1*s, 4*s, 2*s, hc);
        r.drawRect2D(cx + 10*s, H*0.5f - 1*s, 4*s, 2*s, hc);
    }

    // Ammo block (bottom right) — HUD no health bar
    float rx = W - 26*s, by = H - 26*s;
    r.drawRect2D(rx - 210*s, by - 78*s, 210*s, 78*s, Color(0.02f,0.03f,0.04f,0.5f));
    r.drawRect2D(rx - 210*s, by - 78*s, 3*s, 78*s, accent);
    if (w && d) {
        text.drawRight(r, rx - 12*s, by - 72*s, d->name, 16*s, white);
        std::string mag = std::to_string(w->magAmmo);
        int res = p.reserve.find(d->ammoName) != p.reserve.end() ? p.reserve.find(d->ammoName)->second : 0;
        text.drawRight(r, rx - 12*s, by - 52*s, mag, 42*s, w->magAmmo <= d->magSize/4 ? Color(1,0.45f,0.3f) : white);
        text.drawRight(r, rx - 12*s, by - 26*s, "/ " + std::to_string(res), 17*s, dim);
        if (p.reloading) text.drawRight(r, rx - 80*s, by - 46*s, "RELOADING", 12*s, accent);
        std::string atts;
        for (auto& a : w->attachments) atts += lib.attachment(a) ? lib.attachment(a)->category + " " : "";
        text.drawRight(r, rx - 12*s, by - 14*s, atts, 9*s, dim, false);
    } else {
        text.drawRight(r, rx - 12*s, by - 40*s, "NO WEAPON", 18*s, dim);
    }
    // Grenades + stance (bottom left)
    text.draw(r, 26*s, H - 52*s, "G  FRAG " + std::to_string(p.fragCount) + "   Q  FLASH " + std::to_string(p.flashCount), 13*s, dim);
    const char* st = p.stance == Stance::Prone ? "PRONE" : (p.stance == Stance::Crouch ? "CROUCH" : "STAND");
    text.draw(r, 26*s, H - 32*s, std::string(st) + (p.nightVision ? "   [NV ON]" : ""), 12*s, p.nightVision ? accent : dim);
    if (world.targetCount() > 0) {
        text.draw(r, 26*s, my + ms + 12*s, "TARGETS  " + std::to_string(world.targetsHit()) + " / " + std::to_string(world.targetCount()), 13*s, accent);
    }
    if (!prompt.empty()) {
        text.drawCentered(r, cx, H * 0.65f, prompt, 16*s, white);
    }
    if (now - msgTime_ < 3.0f) {
        text.drawCentered(r, cx, H * 0.18f, msg_, 16*s, accent);
    }
    if (p.damageFlash > 0.01f) {
        r.drawRect2D(0, 0, W, H, Color(0.55f,0.02f,0.02f, p.damageFlash * 0.18f));
    }
    if (p.nightVision) {
        r.drawRect2D(0, 0, W, H, Color(0.0f,0.45f,0.08f,0.14f));
    }
}

} // namespace enc
