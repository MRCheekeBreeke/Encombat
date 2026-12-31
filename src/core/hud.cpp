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

    // Minimap (top left): north-up tactical panel. Walls/structures are collected around
    // the player every frame and drawn as filled rectangles, with the world-to-map transform
    // built from a proper basis so shapes never shear or swing when the player turns.
    float mx = 24*s, my = 24*s, ms = 150*s;
    r.drawRect2D(mx, my, ms, ms, Color(0.03f,0.05f,0.06f,0.80f));
    // Clip the map contents by drawing an inner background after computing, then culling
    // every rectangle against the panel bounds.
    float cxMap = mx + ms * 0.5f, cyMap = my + ms * 0.5f;
    // Range adapts to the level bounds so big outdoors maps (forest/winter) fit in the panel
    // instead of showing an empty square, while the small proving ground stays zoomed in.
    float halfExtent = 42.0f;
    const Level& lv = world.level();
    if (lv.hasBounds) {
        // Base the range on the level footprint (not the player's offset from the centre), so
        // standing at the south edge of the proving ground does not zoom the map all the way out.
        float span = std::max(lv.boundsMax.x - lv.boundsMin.x, lv.boundsMax.z - lv.boundsMin.z) * 0.55f;
        halfExtent = std::min(std::max(halfExtent, span), 260.0f);
    }
    float ppm = (ms * 0.5f) / halfExtent;          // pixels per metre
    auto toMap = [&](float wx, float wz) -> Vec2 {
        // North is -Z in world space (camera forward at yaw 0 is -Z), so north is up on the
        // panel: +Z (south) increases screen Y, -Z (north) decreases it.
        return Vec2(cxMap + (wx - p.pos.x) * ppm, cyMap + (wz - p.pos.z) * ppm);
    };
    auto insidePanel = [&](float x, float y, float w, float h) {
        return x + w > mx && x < mx + ms && y + h > my && y < my + ms;
    };
    for (auto& b : world.level().boxes) {
        if (!b.solid || !b.visible) continue;           // invisible boundary walls are not shown
        if (b.size.y < 0.6f) continue;                  // floors/ground
        if (b.size.y > 26.0f) continue;                 // towering backdrop scenery
        if (std::max(b.size.x, b.size.z) > 60.0f) continue; // huge terrain aprons
        Vec3 lo = b.pos - b.size * 0.5f, hi = b.pos + b.size * 0.5f;
        // Axis-aligned footprint in world space -> axis-aligned rectangle in map space.
        Vec2 a0 = toMap(lo.x, hi.z), a1 = toMap(hi.x, lo.z);
        float rx = std::min(a0.x, a1.x), ry = std::min(a0.y, a1.y);
        float rw = std::max(1.0f, std::abs(a1.x - a0.x));
        float rh = std::max(1.0f, std::abs(a1.y - a0.y));
        if (!insidePanel(rx, ry, rw, rh)) continue;
        bool tall = b.size.y > 3.0f;
        Color c = tall ? Color(0.32f,0.40f,0.38f,0.75f) : Color(0.22f,0.28f,0.27f,0.65f);
        r.drawRect2D(rx, ry, rw, rh, c);
    }
    // Player arrow: solid triangle pointing along the player's facing direction.
    // Screen-up on the map is north (-Z), so a player facing yaw 0 (looking towards -Z) points up.
    float yawMap = -p.yaw;                          // clockwise from north
    auto dirPt = [&](float ang, float len) -> Vec2 {
        // ang radians clockwise from "up"
        return Vec2(cxMap + std::sin(ang) * len, cyMap - std::cos(ang) * len);
    };
    Vec2 tip = dirPt(yawMap, 10*s);
    Vec2 baseC = dirPt(yawMap + 3.14159265f, 6*s);
    Vec2 left = Vec2(tip.x + (baseC.x - tip.x) * 0.0f, 0);
    (void)left;
    // Base corners are perpendicular to the facing direction.
    float fx = std::sin(yawMap), fy = -std::cos(yawMap);      // forward in screen space
    float rx2 = -fy, ry2 = fx;                                 // right (screen space)
    Vec2 b0(baseC.x - rx2 * 5.0f*s, baseC.y - ry2 * 5.0f*s);
    Vec2 b1(baseC.x + rx2 * 5.0f*s, baseC.y + ry2 * 5.0f*s);
    float ymin = std::min(tip.y, std::min(b0.y, b1.y));
    float ymax = std::max(tip.y, std::max(b0.y, b1.y));
    int rowStep = std::max(1, int(s));
    for (float y = ymin; y <= ymax; y += float(rowStep)) {
        float yc = y + 0.5f * rowStep;
        // Edge intersection helper: x where the segment (a->b) crosses scanline yc.
        auto edgeX = [&](Vec2 a, Vec2 b, bool& ok) -> float {
            float dy = b.y - a.y;
            if (std::abs(dy) < 1e-4f) { ok = false; return 0; }
            float t = (yc - a.y) / dy;
            if (t < -0.02f || t > 1.02f) { ok = false; return 0; }
            ok = true;
            return a.x + (b.x - a.x) * t;
        };
        float xs[3]; int xn = 0; bool ok;
        float x1 = edgeX(tip, b0, ok); if (ok) xs[xn++] = x1;
        float x2 = edgeX(b0, b1, ok); if (ok) xs[xn++] = x2;
        float x3 = edgeX(b1, tip, ok); if (ok) xs[xn++] = x3;
        if (xn < 2) continue;
        float lo = xs[0], hi = xs[0];
        for (int k = 1; k < xn; ++k) { lo = std::min(lo, xs[k]); hi = std::max(hi, xs[k]); }
        if (hi > lo) r.drawRect2D(lo, y, hi - lo, float(rowStep), accent);
    }
    // North marker: the highlighted north indicator is the contrast colour (orange), the
    // same accent used for the game icon. It sits in the top-left of the panel (the map
    // rotates the indicator on the compass strip, the panel itself stays north-up).
    Color north(0.98f, 0.55f, 0.12f);
    r.drawRect2D(mx, my, 20*s, 20*s, Color(0.02f,0.03f,0.04f,0.85f));
    text.drawCentered(r, mx + 10*s, my + 3*s, "N", 13*s, north, true);
    // Scale bar (10 m) with a small label, plus the panel border and sector tag.
    float barW = 10.0f * ppm;
    float sbY = my + ms - 10*s;
    r.drawRect2D(mx + 6*s, sbY, barW, 2*s, Color(0.80f,0.88f,0.82f,0.9f));
    r.drawRect2D(mx + 6*s, sbY - 4*s, 1.5f*s, 6*s, Color(0.80f,0.88f,0.82f,0.9f));
    r.drawRect2D(mx + 6*s + barW - 1.5f*s, sbY - 4*s, 1.5f*s, 6*s, Color(0.80f,0.88f,0.82f,0.9f));
    // Panel footer strip: sector tag, clear of map geometry.
    r.drawRect2D(mx, my + ms - 22*s, ms, 22*s, Color(0.02f,0.03f,0.04f,0.80f));
    text.draw(r, mx + 6*s, my + ms - 18*s, "SECTOR // 2082", 10*s, dim, false);
    r.drawRectOutline2D(mx, my, ms, ms, Color(0.45f,0.65f,0.55f,0.65f), 1*s);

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
        float tw = text.measure("TARGETS  00 / 00", 13*s) + 14*s;
        r.drawRect2D(mx + ms + 12*s, my, tw, 24*s, Color(0.02f,0.03f,0.04f,0.72f));
        text.draw(r, mx + ms + 19*s, my + 5*s, "TARGETS  " + std::to_string(world.targetsHit()) + " / " + std::to_string(world.targetCount()), 13*s, accent);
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
