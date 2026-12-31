#include "text.hpp"
#include "log.hpp"
#include "globals.hpp"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "GL/gl_api.h"
#include <fstream>

namespace enc {

int Text::loadFont(const std::string& path, int pixelSize) {
    Font f;
    f.name = path; f.pixelSize = pixelSize;
    buildAtlas(f, path);
    if (!f.atlas) return -1;
    fonts_.push_back(std::move(f));
    active_ = int(fonts_.size()) - 1;
    return active_;
}

static int decodeUTF8(const std::string& s, size_t i, size_t& len) {
    int cp = (unsigned char)s[i]; len = 1;
    if ((cp & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = ((cp & 0x1F) << 6) | ((unsigned char)s[i+1] & 0x3F); len = 2;
    } else if ((cp & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = ((cp & 0x0F) << 12) | (((unsigned char)s[i+1] & 0x3F) << 6) | ((unsigned char)s[i+2] & 0x3F); len = 3;
    }
    return cp;
}

void Text::buildAtlas(Font& f, const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { LOGW_C("render", "font not found: " + path); return; }
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, data.data(), 0)) { LOGW_C("render", "font init failed: " + path); return; }

    std::vector<int> cps;
    for (int c = 32; c < 127; ++c) cps.push_back(c);
    for (int c = 0x400; c <= 0x4FF; ++c) cps.push_back(c);
    cps.push_back(0x2014); cps.push_back(0x2013); cps.push_back(0x2116);
    // Punctuation used across the UI that russo-one does not carry: bullet, middle dot,
    // ellipsis, arrows, times sign, degree, quotes. Aliased to an existing glyph below.
    for (int extra : {0x2022, 0x00B7, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x00D7, 0x00B0,
                      0x2018, 0x2019, 0x201C, 0x201D, 0x00AB, 0x00BB}) cps.push_back(extra);

    int x = 1, y = 1, lineH = 0;
    std::vector<unsigned char> atlas(size_t(ATLAS) * ATLAS, 0);
    float scale = stbtt_ScaleForPixelHeight(&info, float(f.pixelSize));
    {
        int asc = 0, desc = 0, gap = 0;
        stbtt_GetFontVMetrics(&info, &asc, &desc, &gap);
        f.ascent = float(asc) * scale;
    }
    for (int cp : cps) {
        // Typographic dashes are hairline shapes in display fonts: baked into a 40 px atlas
        // and drawn at UI sizes (11-17 px) they shrink to a faint, nearly invisible smear.
        // Keep their advance but draw them analytically as a crisp bar (see draw()).
        if (cp == 0x2014 || cp == 0x2013) {
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
            Glyph g; g.adv = int(adv * scale);
            g.w = -1; g.h = -1;              // sentinel: analytic dash
            f.glyphs[cp] = g;
            continue;
        }
        int w = 0, h = 0, xoff = 0, yoff = 0;
        unsigned char* bmp = stbtt_GetCodepointBitmap(&info, scale, scale, cp, &w, &h, &xoff, &yoff);
        if (!bmp || w <= 0 || h <= 0) {
            // Whitespace / zero-size glyphs still carry an advance width (crucial for spaces).
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
            Glyph g; g.adv = int(adv * scale);
            f.glyphs[cp] = g;
            if (bmp) stbtt_FreeBitmap(bmp, nullptr);
            continue;
        }
        if (x + w + 2 > ATLAS) { x = 1; y += lineH + 2; lineH = 0; }
        if (y + h + 2 > ATLAS) { stbtt_FreeBitmap(bmp, nullptr); break; }
        for (int row = 0; row < h; ++row)
            for (int col = 0; col < w; ++col)
                atlas[size_t(y + row) * ATLAS + (x + col)] = bmp[col + row * w];
        Glyph g; g.w = w; g.h = h; g.xoff = xoff; g.yoff = yoff;
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
        g.adv = int(adv * scale);
        g.posPacked = unsigned(x | (y << 16));
        f.glyphs[cp] = g;
        x += w + 2;
        lineH = std::max(lineH, h);
        stbtt_FreeBitmap(bmp, nullptr);
    }
    // Software (headless) renderer: register the A8 glyph mask as a CPU surface and mirror it to RGBA.
    if (g_renderer && g_renderer->softwareMode()) {
        std::vector<uint8_t> rgba(size_t(ATLAS) * ATLAS * 4);
        for (size_t i = 0; i < atlas.size(); ++i) {
            rgba[i*4] = 255; rgba[i*4+1] = 255; rgba[i*4+2] = 255; rgba[i*4+3] = atlas[i];
        }
        f.atlas = g_renderer->registerSoftSurface(ATLAS, ATLAS, rgba.data(), true);
    } else {
        // RGBA atlas: white RGB with the glyph coverage in alpha. A legacy GL_ALPHA texture
        // samples as (0,0,0,alpha) in a 3.3 core shader, which painted all text black.
        std::vector<uint8_t> rgba(size_t(ATLAS) * ATLAS * 4);
        for (size_t i = 0; i < atlas.size(); ++i) {
            rgba[i*4] = 255; rgba[i*4+1] = 255; rgba[i*4+2] = 255; rgba[i*4+3] = atlas[i];
        }
        glGenTextures(1, &f.atlas);
        glBindTexture(GL_TEXTURE_2D, f.atlas);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ATLAS, ATLAS, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        // Wrap the driver name so drawImageUV2D(f.atlas) resolves it through Renderer
        // instead of being mistaken for a TextureManager index.
        if (g_renderer) f.atlas = g_renderer->registerRawGLTexture(f.atlas);
    }
    LOGI_C("render", "font loaded: " + path + " glyphs=" + std::to_string(f.glyphs.size()));
}

// Fonts in the project (and most display fonts) lack some typographic punctuation.
// Map the missing codepoints onto ASCII/glyph lookalikes so text never drops characters.
static int fallbackCodepoint(int cp) {
    switch (cp) {
        case 0x2022: return 46;                 // bullet -> '.'
        case 0x00B7: return 46;                 // middle dot -> '.'
        case 0x2026: return 46;                 // ellipsis -> '.'
        case 0x2190: return 60;                 // arrows -> '<' '^' '>' 'v'
        case 0x2191: return 94;
        case 0x2192: return 62;
        case 0x2193: return 118;
        case 0x00D7: return 120;                // times -> 'x'
        case 0x00B0: return 0x2019;             // degree -> apostrophe
        case 0x2018: case 0x2019: case 0x201C: case 0x201D: return 39;
        case 0x00AB: case 0x00BB: return 34;
        default: return cp;
    }
}

float Text::measure(const std::string& s, float size) const {
    if (fonts_.empty()) return 0;
    const Font& f = fonts_[active_];
    float w = 0, k = size / float(f.pixelSize);
    for (size_t i = 0; i < s.size(); ) {
        size_t len; int cp = decodeUTF8(s, i, len);
        auto it = f.glyphs.find(cp);
        if (it == f.glyphs.end()) it = f.glyphs.find(fallbackCodepoint(cp));
        if (it != f.glyphs.end()) w += it->second.adv * k;
        i += len;
    }
    return w;
}

void Text::draw(Renderer& r, float x, float y, const std::string& s, float size, const Color& color, bool shadow) {
    if (fonts_.empty()) return;
    const Font& f = fonts_[active_];
    float k = size / float(f.pixelSize);
    float cx = x;
    for (size_t i = 0; i < s.size(); ) {
        size_t len; int cp = decodeUTF8(s, i, len);
        auto it = f.glyphs.find(cp);
        if (it == f.glyphs.end()) it = f.glyphs.find(fallbackCodepoint(cp));
        if (it != f.glyphs.end()) {
            const Glyph& g = it->second;
            if (g.w < 0) {
                // Analytic typographic dash: a bar roughly half the cap height thick, sitting
                // at the optical middle of the line. Sharp at any size, unlike a downscaled
                // hairline bitmap.
                float barW = g.adv * k;
                float thick = std::max(1.0f, std::round(size * 0.085f));
                float barX = cx + std::round(k * 1.0f);
                float barY = std::round(y + f.ascent * k - size * 0.30f);
                float inset = (cp == 0x2013) ? barW * 0.08f : 0.0f;   // en dash is slightly shorter
                if (shadow) r.drawRect2D(barX + 1.5f, barY + 1.5f, barW - inset * 2.0f, thick, Color(0,0,0,0.7f));
                r.drawRect2D(barX, barY, barW - inset * 2.0f, thick, color);
                cx += g.adv * k;
                i += len;
                continue;
            }
            if (g.w > 0 && g.h > 0) {
                int gx = int(g.posPacked & 0xFFFF), gy = int((g.posPacked >> 16) & 0xFFFF);
                float gw = g.w * k, gh = g.h * k;
                // y is the top of the line; stb_truetype reports glyph bitmaps relative to
                // the baseline, so lift them down by the font ascender.
                float gx0 = cx + g.xoff * k, gy0 = y + (f.ascent + g.yoff) * k;
                float u0 = float(gx) / float(ATLAS), v0 = float(gy) / float(ATLAS);
                float u1 = float(gx + g.w) / float(ATLAS), v1 = float(gy + g.h) / float(ATLAS);
                if (shadow) r.drawImageUV2D(gx0 + 1.5f, gy0 + 1.5f, gw, gh, f.atlas, u0, v0, u1, v1, Color(0,0,0,0.7f));
                r.drawImageUV2D(gx0, gy0, gw, gh, f.atlas, u0, v0, u1, v1, color);
            }
            cx += g.adv * k;
        }
        i += len;
    }
}
void Text::drawCentered(Renderer& r, float cx, float y, const std::string& s, float size, const Color& color, bool shadow) {
    draw(r, cx - measure(s, size) * 0.5f, y, s, size, color, shadow);
}
void Text::drawRight(Renderer& r, float rx, float y, const std::string& s, float size, const Color& color, bool shadow) {
    draw(r, rx - measure(s, size), y, s, size, color, shadow);
}

} // namespace enc
