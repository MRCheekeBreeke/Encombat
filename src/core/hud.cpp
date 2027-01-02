#include "hud.hpp"
#include "game.hpp"
#include "renderer.hpp"
#include "text.hpp"
#include "texture.hpp"
#include "world.hpp"
#include "weapons.hpp"

namespace enc {

// One tick of the compass tape: `i` -3..3 picks the cardinal bearing that many steps from
// the one nearest to the current heading. The view direction is (-sin yaw, 0, -cos yaw),
// so yaw 0 looks NORTH (-Z; +X is east and screen-right on the north-up minimap) and a
// mouse that turns the view RIGHT decreases yaw. Compass bearings therefore grow against
// yaw: heading = -yaw (0=N, 90=E, 180=S, 270=W). The old strip fed +yaw straight in as the
// heading, so a right turn slid the tape the wrong way and parked W in the centre where E
// belonged. A bearing larger than the heading now sits to the RIGHT of the centre marker.
// `diff` is wrapped into (-180, 180] so the tape is continuous across the N seam.
HUD::CompassMark HUD::compassMark(float yawRad, int i) {
    static const char* dirs[] = {"N","NE","E","SE","S","SW","W","NW"};
    const float heading = -glm::degrees(yawRad);
    float base = std::round(heading / 45.0f) * 45.0f;
    float degrees = base + i * 45.0f;
    int idx = ((int(std::round(degrees / 45.0f)) % 8) + 8) % 8;
    float diff = degrees - heading;
    while (diff > 180.0f) diff -= 360.0f;
    while (diff < -180.0f) diff += 360.0f;
    return CompassMark{heading, idx, dirs[idx], diff};
}

void HUD::render(Renderer& r, Text& text, TextureManager& tex,
                 const Player& p, const World& world, const WeaponLibrary& lib,
                 const std::string& prompt, float now) {
    if (!visible_) return;                    // cl_hud 0
    float W = float(r.width()), H = float(r.height());
    float s = H / 720.0f * scale_;            // cl_hudscale
    Color white(0.92f, 0.95f, 0.96f);
    Color accent(0.55f, 0.85f, 0.30f);   // MW3 lime accent
    Color dim(0.55f, 0.60f, 0.62f, 0.75f);

    // Compass strip (top center)
    float cx = W * 0.5f;
    float yawDeg = glm::degrees(p.yaw);
    r.drawRect2D(cx - 240*s, 0, 480*s, 30*s, Color(0.02f,0.03f,0.04f,0.55f));
    r.drawRect2D(cx - 240*s, 30*s, 480*s, 1*s, Color(0.7f,0.85f,0.65f,0.35f));
    // Compass strip. The view direction is (-sin yaw, 0, -cos yaw), so yaw 0 looks NORTH
    // (-Z; +X is east and screen-right on the north-up minimap) and a mouse that turns the
    // view RIGHT decreases yaw. Compass bearings therefore grow against yaw:
    // heading = -yaw (0=N, 90=E, 180=S, 270=W). The old strip fed +yaw straight in as the
    // heading, so a right turn slid the tape the wrong way and parked W in the centre where
    // E belonged. A bearing larger than the current heading now sits to the RIGHT of the
    // centre marker: facing N puts E on the right, facing NE puts N on the left, E on the
    // right. Bearing labels come from the wrapped bearing itself, so the tape is continuous
    // across the N (0/360) seam instead of jumping.
    for (int i = -3; i <= 3; ++i) {
        // The 8 cardinal bearings around the one nearest to the current heading.
        CompassMark m = compassMark(p.yaw, i);
        float x = cx + m.diff * 3.2f * s;
        if (x > cx - 230*s && x < cx + 230*s) {
            text.drawCentered(r, x, 6*s, m.name, 14*s, m.index == 0 ? accent : white, false);
            r.drawRect2D(x - 0.5f*s, 24*s, 1*s, 6*s, Color(0.8f,0.9f,0.8f,0.5f));
        }
    }
    r.drawRect2D(cx - 1*s, 20*s, 2*s, 12*s, accent);

    // ------------------------------------------------------------------ minimap
    // North-up tactical panel:
    //  * real terrain shading from the level heightfield (hillshade + low->high colour ramp)
    //  * structural footprints with rotation (blueprint-style fill + outline), height-weighted
    //  * props, live grenades, targets, ground weapons
    //  * the player as a canvas-coloured chevron with a view cone; off-map items clamp to
    //    the panel edge with a marker
    //  * scale bar adapts to the visible range, grid lines every 25 m
    float mx = 24*s, my = 24*s, ms = 176*s;
    r.drawRect2D(mx, my, ms, ms, Color(0.030f,0.045f,0.055f,0.88f));
    float cxMap = mx + ms * 0.5f, cyMap = my + ms * 0.5f;
    const Level& lv = world.level();
    float halfExtent = 39.0f;
    if (lv.hasBounds) {
        float span = std::max(lv.boundsMax.x - lv.boundsMin.x, lv.boundsMax.z - lv.boundsMin.z) * 0.55f;
        halfExtent = std::min(std::max(halfExtent, span), 210.0f);
    }
    float ppm = (ms * 0.5f) / halfExtent;
    auto toMap = [&](float wx, float wz) -> Vec2 {
        // North (-Z) is up: +Z (south) increases screen Y, +X (east) increases screen X.
        return Vec2(cxMap + (wx - p.pos.x) * ppm, cyMap + (wz - p.pos.z) * ppm);
    };
    auto inPanel = [&](float x, float y) { return x > mx + 2*s && x < mx + ms - 2*s && y > my + 2*s && y < my + ms - 2*s; };

    // World -> sampleable height / hillshade, used for terrain tinting.
    const Terrain& ter = world.terrain();
    auto worldHalfAt = [&](float wx, float wz) -> float { return halfExtent; };

    // --- terrain shading: sample the heightfield on a coarse grid of pixels and paint it
    // with a colour ramp + hillshade. Resolution ~ms/22 cells.
    if (ter.present) {
        int cells = 22;
        float cs = (halfExtent * 2.0f) / float(cells);
        float px = ms / float(cells);
        float hMin = 1e9f, hMax = -1e9f;
        for (int iy = 0; iy <= cells; ++iy) for (int ix = 0; ix <= cells; ++ix) {
            float wx = p.pos.x - halfExtent + (ix + 0.5f) * cs;
            float wz = p.pos.z - halfExtent + (iy + 0.5f) * cs;
            float h = ter.heightAt(wx, wz);
            if (h > -1e8f) { hMin = std::min(hMin, h); hMax = std::max(hMax, h); }
        }
        if (hMax - hMin < 0.5f) { hMin = 0; hMax = 1; }
        const Color lo(0.065f, 0.105f, 0.095f, 1.0f);
        const Color hi(0.205f, 0.235f, 0.165f, 1.0f);
        Vec3 lightDir = glm::normalize(Vec3(-0.55f, 0.72f, -0.42f)); // NW sun
        for (int iy = 0; iy < cells; ++iy) for (int ix = 0; ix < cells; ++ix) {
            float wx = p.pos.x - halfExtent + (ix + 0.5f) * cs;
            float wz = p.pos.z - halfExtent + (iy + 0.5f) * cs;
            float h = ter.heightAt(wx, wz);
            if (h < -1e8f) continue;
            Vec3 n = ter.normalAt(wx, wz);
            float sh = clampf(0.35f + 0.65f * glm::dot(n, lightDir), 0.15f, 1.0f);
            float t = (h - hMin) / (hMax - hMin);
            Color c = Color(lo.r * (1.0f - t) + hi.r * t, lo.g * (1.0f - t) + hi.g * t,
                            lo.b * (1.0f - t) + hi.b * t, 1.0f);
            c.r *= sh; c.g *= sh; c.b *= sh; c.a = 1.0f;
            // clip cell to the panel interior
            float x0 = std::max(mx + 1*s, cxMap + (wx - p.pos.x - cs * 0.5f) * ppm);
            float y0 = std::max(my + 1*s, cyMap + (wz - p.pos.z - cs * 0.5f) * ppm);
            float x1 = std::min(mx + ms - 1*s, cxMap + (wx - p.pos.x + cs * 0.5f) * ppm);
            float y1 = std::min(my + ms - 1*s, cyMap + (wz - p.pos.z + cs * 0.5f) * ppm);
            if (x1 > x0 && y1 > y0) r.drawRect2D(x0, y0, x1 - x0 + 0.5f, y1 - y0 + 0.5f, c);
        }
    }

    // --- 25 m grid lines (subtle) for distance reading
    {
        float gridStep = 25.0f * ppm;
        if (gridStep > 6*s) {
            float ox = cxMap - std::fmod(p.pos.x, 25.0f) * ppm;
            float oy = cyMap - std::fmod(p.pos.z, 25.0f) * ppm;
            for (float x = ox; x < mx + ms; x += gridStep)
                if (x > mx + 1*s) r.drawRect2D(x, my + 1*s, 1*s, ms - 2*s, Color(0.55f, 0.72f, 0.65f, 0.07f));
            for (float y = oy; y < my + ms; y += gridStep)
                if (y > my + 1*s) r.drawRect2D(mx + 1*s, y, ms - 2*s, 1*s, Color(0.55f, 0.72f, 0.65f, 0.07f));
        }
    }

    // --- structure footprints, rotation-aware, with outline + interior hatch
    auto drawFootprint = [&](const Vec3& pos, const Vec3& size, float yaw, const Color& fill, const Color& line) {
        float hx = size.x * 0.5f, hz = size.z * 0.5f;
        float cy = std::cos(yaw), sy = std::sin(yaw);
        auto P = [&](float lx, float lz) -> Vec2 {
            float wx = pos.x + lx * cy + lz * sy;
            float wz = pos.z - lx * sy + lz * cy;
            return toMap(wx, wz);
        };
        Vec2 q[4] = {P(-hx,-hz), P(hx,-hz), P(hx,hz), P(-hx,hz)};
        // cull when the whole quad is off the panel
        float minx = q[0].x, maxx = q[0].x, miny = q[0].y, maxy = q[0].y;
        for (int i = 1; i < 4; ++i) {
            minx = std::min(minx, q[i].x); maxx = std::max(maxx, q[i].x);
            miny = std::min(miny, q[i].y); maxy = std::max(maxy, q[i].y);
        }
        if (maxx < mx || minx > mx + ms || maxy < my || miny > my + ms) return;
        r.drawPoly2D(q, 4, fill);
        for (int i = 0; i < 4; ++i) {
            Vec2 a = q[i], b = q[(i + 1) % 4];
            float len = glm::length(b - a);
            if (len < 0.5f) continue;
            // one axis-aligned-ish segment: thin rect via 4-point polygon
            Vec2 d = (b - a) / len, n(-d.y * 0.5f * s, d.x * 0.5f * s);
            Vec2 seg[4] = {a + n, b + n, b - n, a - n};
            r.drawPoly2D(seg, 4, line);
        }
    };
    for (auto& b : lv.boxes) {
        if (!b.solid || !b.visible) continue;             // invisible boundary walls
        if (b.size.y < 0.55f) continue;                  // floors, ground slabs, kerbs
        if (b.size.y > 30.0f) continue;                  // skyline / backdrop scenery
        float foot = std::max(b.size.x, b.size.z);
        if (foot > 60.0f) continue;                      // aprons
        // Small scatter (tree trunks, canopies, bushes, boulders, barrels) is drawn as a
        // small dot coloured by material instead of an outlined footprint: outlines on
        // hundreds of trees turned the forest map into unreadable noise.
        if (foot < 4.5f) {
            Vec2 q = toMap(b.pos.x, b.pos.z);
            if (!inPanel(q.x, q.y)) continue;
            bool foliage = b.texture.find("forest_ground") != std::string::npos ||
                           b.texture.find("grass") != std::string::npos;
            bool wood = b.texture.find("wood") != std::string::npos;
            Color c = foliage ? Color(0.20f, 0.42f, 0.22f, 0.62f)
                    : wood    ? Color(0.42f, 0.32f, 0.20f, 0.62f)
                              : Color(0.42f, 0.46f, 0.44f, 0.55f);
            float r2 = clampf(foot * ppm * 0.6f, 1.6f * s, 4.5f * s);
            r.drawRect2D(q.x - r2, q.y - r2, r2 * 2.0f, r2 * 2.0f, c);
            continue;
        }
        // Height-weighted palette: tall = brighter walls, low cover = dimmer.
        float t = clampf((b.size.y - 0.55f) / 10.0f, 0.0f, 1.0f);
        Color fill = Color(0.30f + 0.12f * t, 0.42f + 0.13f * t, 0.36f + 0.12f * t, 0.50f + 0.22f * t);
        drawFootprint(b.pos, b.size, b.yaw, fill, Color(0.62f, 0.80f, 0.68f, 0.55f));
    }

    // --- targets, ground weapons, live grenades
    for (auto& t : lv.targets) {
        Vec2 q = toMap(t.pos.x, t.pos.z);
        if (!inPanel(q.x, q.y)) continue;
        Color c = t.hit ? Color(0.55f, 0.55f, 0.55f, 0.8f) : Color(1.0f, 0.35f, 0.28f, 0.95f);
        r.drawRect2D(q.x - 2.5f*s, q.y - 2.5f*s, 5*s, 5*s, c);
        r.drawRect2D(q.x - 1*s, q.y - 1*s, 2*s, 2*s, Color(0.05f,0.06f,0.06f,0.9f));
    }
    // Game declares g_groundWeapons as std::vector<GroundWeapon>* (game.hpp). This used to be
    // a locally re-declared look-alike struct with a different object layout; adding fields
    // to GroundWeapon made the two definitions diverge and walking the vector crashed.
    extern std::vector<GroundWeapon>* g_groundWeapons;
    if (g_groundWeapons) {
        for (auto& gw : *g_groundWeapons) {
            if (!gw.active) continue;
            Vec2 q = toMap(gw.weapon.pos.x, gw.weapon.pos.z);
            if (!inPanel(q.x, q.y)) continue;
            Vec2 tri[3] = {Vec2(q.x, q.y - 3.5f*s), Vec2(q.x + 3.0f*s, q.y + 2.5f*s), Vec2(q.x - 3.0f*s, q.y + 2.5f*s)};
            r.drawPoly2D(tri, 3, Color(0.85f, 0.72f, 0.30f, 0.85f));
        }
    }
    extern std::vector<Grenade>* g_grenades;
    if (g_grenades) {
        for (auto& gr : *g_grenades) {
            Vec2 q = toMap(gr.pos.x, gr.pos.z);
            if (!inPanel(q.x, q.y)) continue;
            float pulse = 2.0f + 1.5f * std::sin(float(now) * 14.0f);
            Color c = gr.flash ? Color(0.85f, 0.9f, 1.0f, 0.95f) : Color(1.0f, 0.55f, 0.2f, 0.95f);
            r.drawRect2D(q.x - pulse*s, q.y - pulse*s, pulse*2*s, pulse*2*s, c);
        }
    }

    // --- player: view cone + chevron (canvas-coloured so it never blends with the map)
    {
        // View direction on the north-up map: yaw 0 looks north (-Z, up).
        float a = -p.yaw;                       // clockwise from up
        Vec2 fwd2(std::sin(a), -std::cos(a));
        Vec2 right2(-fwd2.y, fwd2.x);
        Vec2 c0(cxMap, cyMap);
        // cone
        float coneHalf = 0.42f, coneLen = 46*s * (p.ads ? 1.4f : 1.0f);
        Vec2 cone[3] = {c0, toMap(p.pos.x + (fwd2.x * std::cos(-coneHalf) - fwd2.y * std::sin(-coneHalf)) * halfExtent,
                                   p.pos.z + (fwd2.y * std::cos(-coneHalf) + fwd2.x * std::sin(-coneHalf)) * halfExtent),
                            toMap(p.pos.x + (fwd2.x * std::cos(coneHalf) - fwd2.y * std::sin(coneHalf)) * halfExtent,
                                   p.pos.z + (fwd2.y * std::cos(coneHalf) + fwd2.x * std::sin(coneHalf)) * halfExtent)};
        (void)coneLen;
        // clip the cone to the panel rectangle by clamping its two far points
        for (int k = 1; k < 3; ++k) {
            cone[k].x = clampf(cone[k].x, mx + 2*s, mx + ms - 2*s);
            cone[k].y = clampf(cone[k].y, my + 2*s, my + ms - 2*s);
        }
        r.drawPoly2D(cone, 3, Color(0.55f, 0.85f, 0.30f, 0.09f));
        Vec2 tip = c0 + fwd2 * 10.5f*s;
        Vec2 bl = c0 - fwd2 * 6.5f*s - right2 * 5.5f*s;
        Vec2 br = c0 - fwd2 * 6.5f*s + right2 * 5.5f*s;
        Vec2 notch = c0 - fwd2 * 3.0f*s;
        Vec2 chev[4] = {tip, br, notch, bl};
        r.drawPoly2D(chev, 4, Color(0.02f, 0.03f, 0.03f, 0.95f));       // dark outline pass
        Vec2 t2 = c0 + fwd2 * 9.0f*s;
        Vec2 l2 = c0 - fwd2 * 5.0f*s - right2 * 4.2f*s;
        Vec2 r2 = c0 - fwd2 * 5.0f*s + right2 * 4.2f*s;
        Vec2 n2 = c0 - fwd2 * 2.5f*s;
        Vec2 chev2[4] = {t2, r2, n2, l2};
        r.drawPoly2D(chev2, 4, accent);
    }

    // --- north marker (top-left of the panel, orange = contrast accent)
    Color north(0.98f, 0.55f, 0.12f);
    r.drawRect2D(mx, my, 18*s, 18*s, Color(0.02f,0.03f,0.04f,0.88f));
    text.drawCentered(r, mx + 9*s, my + 2*s, "N", 12*s, north, true);

    // --- scale bar: choose a round distance that fits ~1/3 of the panel
    {
        float meters = 10.0f;
        for (float cand : {5.0f, 10.0f, 25.0f, 50.0f, 100.0f, 200.0f}) {
            if (cand * ppm <= ms * 0.42f) meters = cand;
        }
        float barW = meters * ppm;
        float sbY = my + ms - 12*s;
        r.drawRect2D(mx + 7*s, sbY, barW, 2*s, Color(0.80f,0.88f,0.82f,0.9f));
        r.drawRect2D(mx + 7*s, sbY - 4*s, 1.5f*s, 6*s, Color(0.80f,0.88f,0.82f,0.9f));
        r.drawRect2D(mx + 7*s + barW - 1.5f*s, sbY - 4*s, 1.5f*s, 6*s, Color(0.80f,0.88f,0.82f,0.9f));
        std::string label = (meters >= 1.0f ? std::to_string(int(meters)) + " m" : "");
        text.draw(r, mx + 7*s + barW + 5*s, sbY - 5*s, label, 9*s, dim, false);
    }
    // --- footer strip: sector tag + map name
    r.drawRect2D(mx, my + ms - 24*s, ms, 24*s, Color(0.02f,0.03f,0.04f,0.82f));
    std::string tag = lv.name.empty() ? std::string("SECTOR // 2082") : lv.name;
    text.draw(r, mx + 6*s, my + ms - 20*s, tag, 10*s, dim, false);
    r.drawRectOutline2D(mx, my, ms, ms, Color(0.45f,0.65f,0.55f,0.65f), 1*s);

    // ------------------------------------------------------------------ scope overlay
    // Looking through a magnified optic: black mask with a circular lens port, a fine
    // duplex reticle and a brightness vignette. The player's FOV already carries the zoom.
    const bool scoped = p.scopeActive(lib);
    if (scoped) {
        float cyc = H * 0.5f;
        float R = H * 0.42f;                      // lens radius
        // Black mask around the lens as a fan of triangles from a ring point to far away,
        // so the circle stays clear and only the outside is covered. Opacity ramps up with
        // distance from the lens so the eye reads a soft rubber eyepiece.
        const int segs = 72;
        const float far = std::hypot(W, H) * 1.2f;
        for (int pass = 0; pass < 3; ++pass) {
            float t0 = pass / 3.0f, t1 = (pass + 1) / 3.0f;
            float inR = R + (far - R) * t0;
            float outR = R + (far - R) * t1;
            Color mask(0.008f, 0.010f, 0.012f, 0.55f + 0.16f * pass);
            for (int i = 0; i < segs; ++i) {
                float a0 = (float(i) / segs) * 6.2831853f;
                float a1 = (float(i + 1) / segs) * 6.2831853f;
                Vec2 p0(cx + std::cos(a0) * inR,  cyc + std::sin(a0) * inR);
                Vec2 p1(cx + std::cos(a1) * inR,  cyc + std::sin(a1) * inR);
                Vec2 p2(cx + std::cos(a1) * outR, cyc + std::sin(a1) * outR);
                Vec2 p3(cx + std::cos(a0) * outR, cyc + std::sin(a0) * outR);
                Vec2 q[2][3] = { {p0, p1, p2}, {p0, p2, p3} };
                for (int k = 0; k < 2; ++k) r.drawPoly2D(q[k], 3, mask);
            }
        }
        // Thin metal rim at the lens edge.
        Color rim(0.05f, 0.055f, 0.05f, 0.95f);
        for (int i = 0; i < segs; ++i) {
            float a0 = (float(i) / segs) * 6.2831853f;
            float a1 = (float(i + 1) / segs) * 6.2831853f;
            Vec2 p0(cx + std::cos(a0) * (R - 5*s), cyc + std::sin(a0) * (R - 5*s));
            Vec2 p1(cx + std::cos(a1) * (R - 5*s), cyc + std::sin(a1) * (R - 5*s));
            Vec2 p2(cx + std::cos(a1) * R, cyc + std::sin(a1) * R);
            Vec2 p3(cx + std::cos(a0) * R, cyc + std::sin(a0) * R);
            Vec2 q[2][3] = { {p0, p1, p2}, {p0, p2, p3} };
            for (int k = 0; k < 2; ++k) r.drawPoly2D(q[k], 3, rim);
        }
        // Duplex reticle: thin cross lines with a centre gap, thick outer posts, mil dots.
        Color ret(0.06f, 0.07f, 0.06f, 0.92f);
        float inner = 18 * s, thick = 2 * s, thin = 1 * s;
        r.drawRect2D(cx - R, cyc - thick * 0.5f, R - inner, thick, ret);
        r.drawRect2D(cx + inner, cyc - thick * 0.5f, R - inner, thick, ret);
        r.drawRect2D(cx - inner, cyc - thin * 0.5f, inner * 0.45f, thin, ret);
        r.drawRect2D(cx + inner * 0.55f, cyc - thin * 0.5f, inner * 0.45f, thin, ret);
        r.drawRect2D(cx - thick * 0.5f, cyc - R, thick, R - inner, ret);
        r.drawRect2D(cx - thick * 0.5f, cyc + inner, thick, R - inner, ret);
        r.drawRect2D(cx - thin * 0.5f, cyc - inner, thin, inner * 0.45f, ret);
        r.drawRect2D(cx - thin * 0.5f, cyc + inner * 0.55f, thin, inner * 0.45f, ret);
        for (int k = 1; k <= 4; ++k) {
            float off = k * 16 * s;
            r.drawRect2D(cx - off - 1.5f*s, cyc - 1.5f*s, 3*s, 3*s, ret);
            r.drawRect2D(cx + off - 1.5f*s, cyc - 1.5f*s, 3*s, 3*s, ret);
            r.drawRect2D(cx - 1.5f*s, cyc + off - 1.5f*s, 3*s, 3*s, ret);
        }
        // Magnification readout tucked into the lens bottom.
        std::string magTxt = "x" + std::to_string(int(std::round(p.scopeZoom() + 0.01f)));
        text.drawCentered(r, cx, cyc + R - 34*s, magTxt, 13*s, Color(0.75f, 0.85f, 0.70f, 0.9f), true);
    }

    // Crosshair (dynamic spread) — hipfire only; ADS replaces it with the sights/reticle.
    WeaponInstance* w = const_cast<Player*>(&p)->active();
    const WeaponDef* d = w ? lib.get(w->defName) : nullptr;
    float spread = (d ? (p.ads ? d->adsSpread : d->spread) : 0.01f) * 900.0f * s;
    float gap = clampf(spread, 4*s, 26*s) + (p.sprinting ? 10*s : 0);
    float len = 7*s;
    Color ch = p.ads ? Color(accent.r,accent.g,accent.b,0.7f) : Color(0.9f,0.95f,0.9f,0.85f);
    if (!crosshair_) {                      // cl_crosshair 0: no hip crosshair, no ADS dot
    } else if (!p.ads) {
        r.drawRect2D(cx - gap - len, H*0.5f - 1*s, len, 2*s, ch);
        r.drawRect2D(cx + gap, H*0.5f - 1*s, len, 2*s, ch);
        r.drawRect2D(cx - 1*s, H*0.5f - gap - len, 2*s, len, ch);
        r.drawRect2D(cx - 1*s, H*0.5f + gap, 2*s, len, ch);
    } else if (!scoped) {
        // Aiming through irons / a 1x window: a small centre dot marks the sight line.
        r.drawRect2D(cx - 1.5f*s, H*0.5f - 1.5f*s, 3*s, 3*s, Color(1, 1, 1, 0.85f));
    }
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

    // Ammo block (bottom right) — HUD no health bar. Layout (top to bottom):
    //   module strip ("3 MODULE ...")  -> weapon name strip -> big magazine counter + /reserve
    // Every strip has its own band so nothing overlaps (the old block drew the name on
    // top of the counter and the attachment list over the reserve line).
    float rx = W - 26*s, by = H - 26*s;
    float blkX = rx - 210*s, blkW = 210*s;
    float nameY = by - 112*s, nameH = 20*s;    // weapon name strip
    float gridY = by - 84*s,  gridH = 58*s;    // counter strip
    r.drawRect2D(blkX, gridY, blkW, gridH, Color(0.02f,0.03f,0.04f,0.5f));
    r.drawRect2D(blkX, gridY, 3*s, gridH, accent);
    if (w && d) {
        r.drawRect2D(blkX, nameY, blkW, nameH, Color(0.02f,0.03f,0.04f,0.55f));
        text.drawRight(r, rx - 10*s, nameY + 3*s, d->name, 12*s, white);
        std::string mag = std::to_string(w->magAmmo);
        int res = p.reserve.find(d->ammoName) != p.reserve.end() ? p.reserve.find(d->ammoName)->second : 0;
        text.drawRight(r, rx - 10*s, gridY + 2*s, mag, 36*s, w->magAmmo <= d->magSize/4 ? Color(1,0.45f,0.3f) : white);
        text.drawRight(r, rx - 10*s, gridY + gridH - 18*s, "/ " + std::to_string(res), 13*s, dim);
        if (p.reloading) text.draw(r, blkX + 10*s, gridY + 8*s, "RELOADING", 11*s, accent);

        // --- underbarrel module strip (key "3"): tells the player whether the trigger
        // fires the host weapon or the fitted underbarrel module, plus module ammo pips.
        const AttachmentDef* mod = p.underbarrelModule(lib);
        float byy = nameY - 26*s, bh = 22*s;
        r.drawRect2D(blkX, byy, blkW, bh, Color(0.02f,0.03f,0.04f,0.55f));
        if (!mod) {
            r.drawRect2D(blkX, byy, 3*s, bh, Color(0.35f,0.38f,0.40f,0.8f));
            text.draw(r, blkX + 9*s, byy + 5*s, "3  MODULE", 9*s, dim, false);
            text.drawRight(r, rx - 10*s, byy + 5*s, "NOT FITTED", 9*s, dim, false);
        } else {
            std::string kind = mod->underbarrel == "shotgun" ? "SHOTGUN" :
                               (mod->underbarrel == "grenade" ? "GRENADE 40MM" : "FLAMETHROWER");
            bool on = p.underbarrelActive;
            r.drawRect2D(blkX, byy, 3*s, bh, on ? accent : Color(0.55f, 0.62f, 0.58f, 0.8f));
            text.draw(r, blkX + 9*s, byy + 5*s, on ? "3  MODULE [ACTIVE]" : "3  MODULE", 9*s, on ? accent : dim, false);
            text.drawRight(r, rx - 10*s, byy + 5*s, kind, 9*s, on ? white : dim);
            int cap = p.moduleCap > 0 ? p.moduleCap : (mod->underbarrel == "shotgun" ? 4 :
                      (mod->underbarrel == "grenade" ? 2 : 100));
            const char* resNm = mod->underbarrel == "shotgun" ? "12ga" :
                                (mod->underbarrel == "grenade" ? "40mm" : "flamer");
            auto rit = p.reserve.find(resNm);
            int pool = rit != p.reserve.end() ? rit->second : 0;
            // Module magazine: numeric rounds on the right, pip bar (max 12 pips) inside the band.
            int pips = cap > 12 ? 12 : cap;
            float fill = cap > 0 ? float(p.wModuleAmmo) / float(cap) : 0.0f;
            for (int i = 0; i < pips; ++i) {
                float frac = clampf(fill * float(pips) - float(i), 0.0f, 1.0f);
                Color pc(0.28f, 0.32f, 0.30f, 0.9f);
                Color on2 = on ? accent : Color(0.72f, 0.78f, 0.74f, 0.95f);
                if (p.moduleReloading) on2 = Color(1.0f, 0.82f, 0.35f, 0.95f);
                r.drawRect2D(blkX + 9*s + i * 9*s + 96*s, byy + 16*s, 7*s, 3*s, pc);
                if (frac > 0.01f) r.drawRect2D(blkX + 9*s + i * 9*s + 96*s, byy + 16*s, 7*s * frac, 3*s, on2);
            }
            std::string mtxt = std::to_string(p.wModuleAmmo) + " / " + std::to_string(pool);
            if (p.moduleReloading) mtxt = "RELOADING";
            text.drawRight(r, rx - 10*s, byy + 13*s, mtxt, 9*s,
                           p.moduleReloading ? Color(1.0f, 0.82f, 0.35f) :
                           (p.wModuleAmmo <= 0 ? Color(1, 0.45f, 0.3f) : (on ? white : dim)));
        }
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
