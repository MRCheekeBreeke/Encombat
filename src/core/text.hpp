#pragma once
#include "common.hpp"
#include "renderer.hpp"

namespace enc {

class Text {
public:
    static constexpr int ATLAS = 2048;
    int loadFont(const std::string& path, int pixelSize = 40); // returns font slot index, -1 on failure
    void useFont(int slot) { active_ = slot; }
    int activeFont() const { return active_; }
    void draw(Renderer& r, float x, float y, const std::string& s, float size, const Color& color, bool shadow = true);
    void drawCentered(Renderer& r, float cx, float y, const std::string& s, float size, const Color& color, bool shadow = true);
    void drawRight(Renderer& r, float rx, float y, const std::string& s, float size, const Color& color, bool shadow = true);
    float measure(const std::string& s, float size) const;
    bool loaded() const { return !fonts_.empty(); }
    int fontCount() const { return int(fonts_.size()); }
private:
    struct Glyph { unsigned posPacked = 0; int w = 0, h = 0, xoff = 0, yoff = 0, adv = 0; };
    struct Font {
        std::string name;
        std::map<int, Glyph> glyphs;
        unsigned atlas = 0;        // GL texture in hardware mode, software surface id in headless mode
        int pixelSize = 40;
        // Ascender height in atlas pixels: draw() treats its y argument as the TOP of the
        // text line (all UI layout places labels by their top edge), so glyphs are shifted
        // down by the ascender from the baseline stb_truetype reports them at.
        float ascent = 30.0f;
    };
    std::vector<Font> fonts_;
    int active_ = 0;
    void buildAtlas(Font& f, const std::string& path);
};

} // namespace enc
