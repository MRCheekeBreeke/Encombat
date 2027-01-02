#include "renderer.hpp"
#include "log.hpp"
#include "texture.hpp"
#include "globals.hpp"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <cstring>
#include <thread>
#include <atomic>
#include "GL/gl_api.h"

namespace enc {

// Gamma lift used by the software rasteriser: out = 255 * (v/255)^0.86, matching the GL
// shader. It used to be three std::pow() calls PER PIXEL (the single hottest spot of the
// CPU renderer); a 2048-entry table over [0, 510] with linear interpolation is visually
// identical (error below one 8-bit step) and costs two loads instead of a transcendental.
struct GammaTable {
    static constexpr int N = 16384;
    float v[N + 1];
    GammaTable() {
        for (int i = 0; i <= N; ++i) {
            float u = float(i) * (2.0f / float(N));   // u in [0, 2]  (input / 255)
            v[i] = 255.0f * std::pow(u, 0.86f);
        }
    }
};
// 64 KiB, built once on first use (was three libm pow() calls PER PIXEL in the rasteriser).
static const GammaTable& gammaTable() {
    static const GammaTable t;
    return t;
}
static inline float gammaLift(float x) {
    if (x <= 0.0f) return 0.0f;
    const GammaTable& g = gammaTable();
    const float t = x * (float(GammaTable::N) / 510.0f);   // 510 == 255 * 2.0 (table domain)
    // Over-range inputs (bright light terms) clamp to the table end: the table covers
    // 0..510 already and a pow() fallback here was a hidden transcendental on hot pixels.
    if (t >= float(GammaTable::N)) return g.v[GammaTable::N];
    const int i = int(t);
    const float f = t - float(i);
    return g.v[i] + (g.v[i + 1] - g.v[i]) * f;
}

// Fast atan2 (minimax polynomial on [-1,1], error < 1e-5 rad). The sky panorama filler
// calls atan2 twice per pixel; the libm call dominated the sky pass.
static inline float fastAtan2(float y, float x) {
    const float ax = std::abs(x), ay = std::abs(y);
    if (ax == 0.0f && ay == 0.0f) return 0.0f;
    const float z = (ay <= ax) ? (ay / ax) : (ax / ay);
    const float z2 = z * z;
    float r = z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f + z2 * (-0.0851330f + z2 * 0.0208351f))));
    if (ay > ax) r = 1.5707963f - r;
    if (x < 0.0f) r = 3.14159265f - r;
    return (y < 0.0f) ? -r : r;
}

// asin lookup over [-1, 1] with linear interpolation: the sky panorama filler calls asin
// once per pixel and the libm call is ~10 ns, more than the rest of the pixel work.
struct AsinTable {
    static constexpr int N = 4096;
    float v[N + 2];
    AsinTable() {
        for (int i = 0; i <= N + 1; ++i) {
            float y = -1.0f + 2.0f * float(i) / float(N);
            if (y > 1.0f) y = 1.0f;
            v[i] = std::asin(y);
        }
    }
};
static inline float fastAsin(float y) {
    static const AsinTable t;
    if (y <= -1.0f) return -1.5707963f;
    if (y >= 1.0f) return 1.5707963f;
    const float f = (y + 1.0f) * (float(AsinTable::N) * 0.5f);
    const int i = int(f);
    return t.v[i] + (t.v[i + 1] - t.v[i]) * (f - float(i));
}

static const float kEdgeEps = 1.0e-4f;
// Linear eye depth from the interpolated 1/w (iw). Same clamp as before (1e-5 floor).
static inline float ivIw(float /*unused*/, float iw) { return 1.0f / (iw > 1e-5f ? iw : 1e-5f); }

Mat4 Camera::view() const {
    // Yaw is applied first in world space, pitch second around the camera's *local* X axis:
    //   view = Rx(-pitch) * Ry(-yaw) * T(-pos)
    // (The old order Ry * Rx rotated pitch around the world X axis, which turned into roll
    //  whenever yaw was near +-90 degrees and inverted pitch at yaw = 180 degrees.)
    Mat4 yawM = glm::rotate(glm::identity<Mat4>(), -yaw, Vec3(0, 1, 0));
    Mat4 pitchM = glm::rotate(glm::identity<Mat4>(), -pitch, Vec3(1, 0, 0));
    return pitchM * yawM * glm::translate(glm::identity<Mat4>(), -pos);
}
Mat4 Camera::proj(float aspect) const {
    return glm::perspective(glm::radians(fov), aspect, 0.05f, 2000.0f);
}
Vec3 Camera::forward() const {
    return Vec3(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
}
Vec3 Camera::right() const {
    return Vec3(std::cos(yaw), 0, -std::sin(yaw));
}

static const char* VS3D = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec2 aUV;
layout(location=2) in vec3 aNorm;
layout(location=3) in vec3 aCol;
uniform mat4 uModel, uView, uProj;
uniform vec4 uTint;
uniform float uUseVC;
out vec2 vUV; out vec3 vNorm; out vec4 vTint; out vec3 vWorldPos;
void main(){
  vUV=aUV; vNorm=normalize(mat3(uModel)*aNorm);
  vTint = (uUseVC > 0.5) ? vec4(uTint.rgb * aCol, uTint.a) : uTint;
  vec4 wp = uModel * vec4(aPos,1.0);
  vWorldPos = wp.xyz;
  gl_Position=uProj*uView*wp;
})";
static const char* FS3D_DEFAULT = R"(
#version 330 core
in vec2 vUV; in vec3 vNorm; in vec4 vTint; in vec3 vWorldPos;
uniform sampler2D uTex; uniform bool uTextured;
uniform vec3 uLightDir; uniform vec3 uLightColor; uniform vec3 uCamPos;
uniform vec3 uFogColor; uniform vec2 uFogRange;
uniform float uFogOn;       // mat_fog: 0 skips the fog blend
uniform float uBumpMap;     // mat_bumpmap: 0 disables the light-space relief term
uniform float uCard;
uniform int uLightCount;
uniform vec4 uLightPos[8];   // xyz = position, w = radius
uniform vec3 uLightCol[8];   // colour * intensity
// Night vision: an image intensifier is a MONOCHROME (P43 phosphor) device fed by a
// near-IR-weighted sensor, not a green tint over a colour image. The light term is
// replaced by a gain-scaled, weighted luminance; a phosphor LUT is applied last.
uniform float uNightGain;   // 0 = NVG off, 1 = NVG on
uniform float uShadow;      // 1 = ground-shadow pass (multiply by the interpolated vTint)
out vec4 frag;
void main(){
  vec4 c = uTextured ? texture(uTex, vUV) : vec4(1.0);
  // Ground-shadow pass: the vertex tint carries the shadow darkness (1 = no shadow,
  // 0.6 = 60% of the light left). Interpolated per pixel, so a soft penumbra is a real
  // gradient instead of the flat slab the old constant-tint pass produced.
  if (uShadow > 0.5) { frag = vec4(vTint.rgb, 1.0); return; }
  // Alpha-card mode (foliage, nets): cut the quad to the sprite silhouette.
  if (uCard > 0.5 && c.a < 0.45) discard;
  if (uCard > 0.5) c.a = 1.0;
  // Un-normaled draws (normals == null) leave the attribute at (0,0,0): fall back to a
  // default up normal instead of a NaN normalize.
  float nl = length(vNorm);
  vec3 n = nl > 1e-4 ? vNorm / nl : vec3(0.0, 1.0, 0.0);
  // Light-space relief: compare the texel against its neighbours in the direction the key
  // light comes from, and tilt the normal by that gradient. Flat-quad worlds gain surface
  // depth without needing per-vertex normals baked into the geometry.
  float bump = 0.0;
  if (uTextured) {
    float g0 = dot(texture(uTex, vUV).rgb, vec3(0.299, 0.587, 0.114));
    vec2 ldir = normalize(vec2(0.4, 0.3) - vec2(0.5));
    float g1 = dot(texture(uTex, vUV + ldir * (1.0 / 256.0)).rgb, vec3(0.299, 0.587, 0.114));
    bump = (g0 - g1) * 2.6 * uBumpMap;
  }
  vec3 nb = normalize(n + vec3(0.9, 0.9, 0.25) * bump);
  float diff = max(dot(nb, normalize(uLightDir)), 0.0);
  float fill = max(dot(n, normalize(vec3(-0.55, 0.25, -0.65))), 0.0);
  float hemi = 0.5 + 0.5*n.y;
  // Key light + cool fill light + hemisphere ambient: vertical faces read instead of
  // dropping to near black. A gentle 0.86 gamma lift opens the mid tones.
  vec3 col = c.rgb * vTint.rgb * (0.30 + 0.42*diff + 0.21*fill + 0.28*hemi) * uLightColor;
  // Point lights: N.L with a smooth distance falloff (zero at the light's radius), added
  // after the base term so a lamp pool can locally overpower the night ambient.
  for (int i = 0; i < 8; ++i) {
    if (i >= uLightCount) break;
    vec3 toL = uLightPos[i].xyz - vWorldPos;
    float dist = length(toL);
    float rad = max(uLightPos[i].w, 0.05);
    if (dist < rad) {
      float att = 1.0 - dist / rad;
      att *= att;
      float nl = max(dot(n, toL / max(dist, 0.001)), 0.0);
      col += c.rgb * vTint.rgb * uLightCol[i] * (nl * att);
    }
  }
  col = pow(max(col, vec3(0.0)), vec3(0.86));
  // fresnel rim based on the actual fragment-to-camera direction
  vec3 viewDir = normalize(uCamPos - vWorldPos);
  float fres = pow(1.0 - max(dot(n, viewDir), 0.0), 3.0);
  col += fres * 0.08 * vTint.rgb;
  float fogT = clamp((length(uCamPos - vWorldPos) - uFogRange.x) / max(0.001, uFogRange.y - uFogRange.x), 0.0, 1.0);
  col = mix(col, uFogColor, fogT * uFogOn);
  if (uNightGain > 0.5) {
    // NIR-weighted sensor response (leaves, fabric and skin reflect IR strongly), then an
    // intensifier stage: gain -> soft shoulder (no hard clipping) -> phosphor P43 curve.
    float y = dot(col, vec3(0.38, 0.50, 0.12));
    float e = 1.0 - exp(-y * 2.6);
    float g = pow(e, 0.80);
    col = vec3(g * 0.34, g * 0.96, g * 0.42);
  }
  frag = vec4(col, c.a * vTint.a);
})";
static const char* VS2D = R"(
#version 330 core
layout(location=0) in vec2 aPos;
layout(location=1) in vec2 aUV;
layout(location=2) in vec4 aCol;
uniform vec2 uRes;
out vec2 vUV;
out vec4 vCol;
void main(){
  vUV=aUV; vCol=aCol;
  vec2 ndc = (aPos / uRes) * 2.0 - 1.0;
  gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
})";
static const char* FS2D = R"(
#version 330 core
in vec2 vUV;
in vec4 vCol;
uniform sampler2D uTex; uniform bool uTextured;
uniform vec4 uColor; uniform vec4 uColor2; uniform int uGradient;
uniform float uUseVC;
out vec4 frag;
void main(){
  vec4 c = uTextured ? texture(uTex, vUV) : vec4(1.0);
  // uUseVC: batched 2D geometry carries its colour per vertex (so one draw can hold
  // glyphs/rects of many colours); the immediate path keeps the uColor/uColor2 uniforms.
  vec4 col = (uUseVC > 0.5) ? vCol : uColor;
  // uGradient: 0 = flat, 1 = vertical (top -> bottom), 2 = horizontal (left -> right).
  if (uGradient == 1) col = mix(uColor, uColor2, vUV.y);
  else if (uGradient == 2) col = mix(uColor, uColor2, vUV.x);
  frag = vec4(c.rgb * col.rgb, c.a * col.a);
})";

// Sky panorama: full-screen quad sampling an equirectangular texture by view direction.
static const char* VS_SKY = R"(
#version 330 core
layout(location=0) in vec2 aPos;
out vec2 vNdc;
void main(){ vNdc = aPos; gl_Position = vec4(aPos, 1.0, 1.0); }
)";
static const char* FS_SKY = R"(
#version 330 core
in vec2 vNdc;
uniform sampler2D uSky;
uniform mat4 uInvVP;
uniform vec3 uCamPos;
uniform vec3 uTint;
uniform float uHorizon;
uniform float uNightGain;
out vec4 frag;
void main(){
  vec4 p = uInvVP * vec4(vNdc, 1.0, 1.0);
  // The far-plane point is in world space: the view direction is the vector from the
  // camera to it (without subtracting uCamPos the panorama would slide as the player moves).
  vec3 dir = normalize(p.xyz / p.w - uCamPos);
  float u = atan(dir.x, -dir.z) / 6.2831853 + 0.5;
  float v = clamp(0.5 - asin(clamp(dir.y, -1.0, 1.0)) / 3.14159265, 0.0, 1.0);
  vec3 c = texture(uSky, vec2(u, v)).rgb * uTint;
  // Fade the bottom half into the horizon colour so the panorama seam is invisible.
  c = mix(c, uTint * 0.72, smoothstep(0.55, 1.0, v) * uHorizon);
  if (uNightGain > 0.5) {
    // Night sky through a gated intensifier: the sky is dim NIR, so it reads as a dark
    // grey-green field with the brighter cloud structure retained (no flat green wash).
    float y = dot(c, vec3(0.38, 0.50, 0.12));
    float e = 1.0 - exp(-y * 2.2);
    float g = pow(e, 0.85);
    c = vec3(g * 0.30, g * 0.88, g * 0.38);
  }
  frag = vec4(c, 1.0);
}
)";

// GLSL cross-compiler for the handful of syntax differences between desktop GLSL 3.30 and
// WebGL2 (GLSL ES 3.00): strip `layout(location=N)` attributes, switch on the ES precision
// preamble, simplify the texture() bias form. Kept tiny on purpose; drivers that accept
// 3.30 directly use the source unmodified, so this only takes effect when the first
// compile of the stock shader fails with "version '330'" on an ES-only driver.
static std::string glslToES(const std::string& src) {
    // ES 3.00 keeps layout(location=N) on vertex inputs; only the #version line and the
    // mandatory default precision qualifiers differ from desktop 3.30. The source may start
    // with whitespace (raw string literal newline), so look for #version past it.
    size_t p = src.find_first_not_of(" \t\r\n");
    std::string out = src;
    if (p != std::string::npos && src.compare(p, 8, "#version") == 0) {
        size_t nl = src.find('\n', p);
        out = "#version 300 es\nprecision highp float;\nprecision highp int;\n" +
              (nl == std::string::npos ? std::string() : src.substr(nl + 1));
    } else {
        out = "#version 300 es\nprecision highp float;\nprecision highp int;\n" + src;
    }
    return out;
}

// Compiles one stage. Returns 0 when compilation fails and stores the driver log in `log`
// so the caller decides whether to retry (GLSL ES cross-compile) before reporting it.
static unsigned compileShader(int type, const char* src, std::string& log) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    int ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048]; buf[0] = 0;
        glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
        log = buf;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

unsigned Renderer::makeProgram(const char* vs, const char* fs, bool& linked) {
    // First try the shaders as-is (desktop GLSL 3.30). If a stage fails, retry once with the
    // source cross-compiled to GLSL ES 3.00: a few drivers expose a 3.3 core context but only
    // accept ES shaders inside it (ANGLE-style wrappers, some Intel/VM drivers).
    // A program is only returned when BOTH stages compiled and linked - the old code kept
    // going after a compile error and produced a program id that rendered nothing.
    std::string logV, logF;
    unsigned v = compileShader(GL_VERTEX_SHADER, vs, logV);
    unsigned f = compileShader(GL_FRAGMENT_SHADER, fs, logF);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        LOGC_W("render", "shader compile failed, retrying as GLSL ES 3.00: " + (logV.empty() ? logF : logV));
        std::string esV = glslToES(vs), esF = glslToES(fs);
        logV.clear(); logF.clear();
        v = compileShader(GL_VERTEX_SHADER, esV.c_str(), logV);
        f = compileShader(GL_FRAGMENT_SHADER, esF.c_str(), logF);
        if (!v || !f) {
            if (v) glDeleteShader(v);
            if (f) glDeleteShader(f);
            LOGC_E("render", "shader compile: " + (logV.empty() ? logF : logV));
            linked = false;
            return 0;
        }
    }
    unsigned p = glCreateProgram();
    if (!p) { glDeleteShader(v); glDeleteShader(f); linked = false; return 0; }
    glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p);
    int ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[2048]; buf[0] = 0;
        glGetProgramInfoLog(p, sizeof(buf), nullptr, buf);
        LOGC_E("render", std::string("program link: ") + buf);
        linked = false;
        glDeleteProgram(p);
        p = 0;
    }
    glDeleteShader(v); glDeleteShader(f);
    return p;
}

bool Renderer::init(bool software) {
    software_ = software;
    if (software) {
        fb_.resize(size_t(w_) * h_ * 4, 255);
        zbuf_.assign(size_t(w_) * h_, 1.0f);
        LOGC_I("render", "renderer initialised (software framebuffer " + std::to_string(w_) + "x" + std::to_string(h_) + ")");
        return true;
    }
    glEnable(GL_DEPTH_TEST);
    // No back-face culling: the software rasteriser is two-sided and the box/model meshes
    // use mixed winding, so culling would silently drop half of every box.
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0.05f, 0.05f, 0.06f, 1.0f);
    if (!setupShaders()) { LOGC_E("render", "shader setup failed - OpenGL path unusable"); return false; }
    // Non-zero default fog for the GL path: uninitialised uFogRange (0,0) makes the shader
    // treat every fragment as fully fogged with uFogColor = black.
    glUseProgram(prog3D_);
    glUniform3f(u3d_.fogColor, fogColor_.r, fogColor_.g, fogColor_.b);
    glUniform2f(u3d_.fogRange, fogStart_, fogEnd_);
    glUniform1f(u3d_.fogOn, fogEnabled_ ? 1.0f : 0.0f);
    glUniform1f(u3d_.bumpMap, bumpMap_ ? 1.0f : 0.0f);
    glUniform3f(u3d_.lightColor, 1.0f, 1.0f, 1.0f);
    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glGenBuffers(1, &vbo_);
    glGenBuffers(1, &ebo_);
    glGenBuffers(1, &uvbuf_);
    glGenBuffers(1, &nbuf_);
    glGenBuffers(1, &vcbuf_);
    const char* ver = (const char*)glGetString(GL_VERSION);
    LOGC_I("render", "renderer initialised (OpenGL " + std::string(ver ? ver : "unknown") + ")");
    return true;
}

bool Renderer::setupShaders() {
    bool ok = true;
    prog3D_ = makeProgram(VS3D, FS3D_DEFAULT, ok);
    bool ok2 = true;
    prog2D_ = makeProgram(VS2D, FS2D, ok2);
    if (!ok || !ok2 || prog3D_ == 0 || prog2D_ == 0) return false;
    bool ok3 = true;
    progSky_ = makeProgram(VS_SKY, FS_SKY, ok3);
    if (!ok3 || progSky_ == 0) LOGC_W("render", "sky panorama shader failed; falling back to the sky colour");
    resolveUniforms();
    return true;
}

void Renderer::resolveUniforms() {
    if (prog3D_) {
        u3d_.model = glGetUniformLocation(prog3D_, "uModel");
        u3d_.view = glGetUniformLocation(prog3D_, "uView");
        u3d_.proj = glGetUniformLocation(prog3D_, "uProj");
        u3d_.tint = glGetUniformLocation(prog3D_, "uTint");
        u3d_.useVC = glGetUniformLocation(prog3D_, "uUseVC");
        u3d_.textured = glGetUniformLocation(prog3D_, "uTextured");
        u3d_.tex = glGetUniformLocation(prog3D_, "uTex");
        u3d_.lightDir = glGetUniformLocation(prog3D_, "uLightDir");
        u3d_.lightColor = glGetUniformLocation(prog3D_, "uLightColor");
        u3d_.camPos = glGetUniformLocation(prog3D_, "uCamPos");
        u3d_.fogColor = glGetUniformLocation(prog3D_, "uFogColor");
        u3d_.fogRange = glGetUniformLocation(prog3D_, "uFogRange");
        u3d_.card = glGetUniformLocation(prog3D_, "uCard");
        u3d_.nightGain = glGetUniformLocation(prog3D_, "uNightGain");
        u3d_.fogOn = glGetUniformLocation(prog3D_, "uFogOn");
        u3d_.bumpMap = glGetUniformLocation(prog3D_, "uBumpMap");
        u3d_.shadow = glGetUniformLocation(prog3D_, "uShadow");
        u3d_.lightCount = glGetUniformLocation(prog3D_, "uLightCount");
        for (int i = 0; i < kMaxPointLights; ++i) {
            std::string pn = "uLightPos[" + std::to_string(i) + "]";
            std::string cn = "uLightCol[" + std::to_string(i) + "]";
            u3d_.lightPos[i] = glGetUniformLocation(prog3D_, pn.c_str());
            u3d_.lightCol[i] = glGetUniformLocation(prog3D_, cn.c_str());
        }
    }
    if (prog2D_) {
        u2d_.res = glGetUniformLocation(prog2D_, "uRes");
        u2d_.color = glGetUniformLocation(prog2D_, "uColor");
        u2d_.color2 = glGetUniformLocation(prog2D_, "uColor2");
        u2d_.gradient = glGetUniformLocation(prog2D_, "uGradient");
        u2d_.textured = glGetUniformLocation(prog2D_, "uTextured");
        u2d_.tex = glGetUniformLocation(prog2D_, "uTex");
        u2d_.useVC = glGetUniformLocation(prog2D_, "uUseVC");
    }
    if (progSky_) {
        usky_.invVP = glGetUniformLocation(progSky_, "uInvVP");
        usky_.tint = glGetUniformLocation(progSky_, "uTint");
        usky_.horizon = glGetUniformLocation(progSky_, "uHorizon");
        usky_.camPos = glGetUniformLocation(progSky_, "uCamPos");
        usky_.sky = glGetUniformLocation(progSky_, "uSky");
        usky_.nightGain = glGetUniformLocation(progSky_, "uNightGain");
    }
    uniformsResolved_ = true;
}

void Renderer::resize(int w, int h) {
    w_ = w; h_ = h;
    if (software_) { fb_.resize(size_t(w_) * h_ * 4, 255); zbuf_.resize(size_t(w_) * h_, 1.0f); }
    else glViewport(0, 0, w, h);
}

void Renderer::beginFrame(const Color& clear) {
    stats_ = RenderStats{};
    pass_ = 0;
    tris_.clear();
    frustumPlanes(frustum_);
    if (software_) { cpuSky(clear); return; }
    glClearColor(clear.r, clear.g, clear.b, clear.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // Cache the view/projection matrices for the whole frame: the previous code rebuilt
    // both (including the perspective call) for every draw call.
    viewMat_ = cam_.view();
    projMat_ = cam_.proj(float(w_) / float(std::max(1, h_)));
    viewValid_ = true;
    frustumPlanes(frustum_);
    if (skyTex_ && progSky_) {
        // Draw the panorama first with depth writes off.
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        {
            glUseProgram(progSky_);
            Mat4 invVP = glm::inverse(cam_.proj(float(w_) / float(std::max(1, h_))) * cam_.view());
            glUniformMatrix4fv(usky_.invVP, 1, GL_FALSE, &invVP[0][0]);
            glUniform3f(usky_.tint, lightScale_ < 0.5f ? 0.30f : 1.0f,
                        lightScale_ < 0.5f ? 0.34f : 1.0f, lightScale_ < 0.5f ? 0.42f : 1.0f);
            glUniform1f(usky_.horizon, 1.0f);
            glUniform1f(usky_.nightGain, nightVision_ ? 1.0f : 0.0f);
            glUniform3f(usky_.camPos, cam_.pos.x, cam_.pos.y, cam_.pos.z);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, glTexture(skyTex_));
            glUniform1i(usky_.sky, 0);
            static const float quad[] = { -1,-1, 1,-1, 1,1, -1,-1, 1,1, -1,1 };
            glBindVertexArray(vao_);
            glBindBuffer(GL_ARRAY_BUFFER, vbo_);
            glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
            glDisableVertexAttribArray(1);
            glDisableVertexAttribArray(2);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glBindVertexArray(0);
            glUseProgram(prog3D_);
        }
    }
    // The 2D overlay pass leaves depth testing disabled, so it is always restored here
    // (not only when a sky panorama was drawn): otherwise a map without skyTex would render
    // the world with no depth test at all.
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::cpuSky(const Color& clear) {
    // The clear+sky pass writes every pixel of the frame. When a panorama is available it
    // is the ONLY write needed (the old code first filled the frame with the vertical
    // gradient and then overwrote all of it with the panorama - a full-frame pass wasted).
    const Texture* sky = nullptr;
    if (skyTex_ && g_textureManager) sky = g_textureManager->info(skyTex_);
    const bool haveSky = sky && !sky->pixels.empty() && sky->width > 0 && sky->height > 0;
    decalSky_ = haveSky;
    if (!haveSky) {
        // Vertical gradient fallback (used when the level has no sky panorama).
        uint8_t r = uint8_t(clear.r*255), g = uint8_t(clear.g*255), b = uint8_t(clear.b*255), a = uint8_t(clear.a*255);
        for (int y = 0; y < h_; ++y) {
            float t = float(y) / std::max(1, h_ - 1);
            float k = 0.86f + 0.20f * t;   // darken zenith, lift horizon
            uint8_t rr = uint8_t(std::min(255.0f, r * k)), gg = uint8_t(std::min(255.0f, g * k)), bb = uint8_t(std::min(255.0f, b * k));
            uint8_t* row = fb_.data() + size_t(y) * w_ * 4;
            for (int x = 0; x < w_; ++x) {
                row[x*4]=rr; row[x*4+1]=gg; row[x*4+2]=bb; row[x*4+3]=a;
            }
        }
        std::fill(zbuf_.begin(), zbuf_.end(), 1.0f);
        return;
    }
    const int sw = sky->width, sh = sky->height;
    const uint8_t* sp = sky->pixels.data();
    const float aspect = float(w_) / float(std::max(1, h_));
    const float fovY = glm::radians(cam_.fov);
    const float tanY = std::tan(fovY * 0.5f);
    const float tanX = tanY * aspect;
    const float yaw = cam_.yaw, pitch = cam_.pitch;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp2 = std::sin(pitch);
    const Vec3 fwd(-sy * cp, sp2, -cy * cp);
    const Vec3 right(cy, 0, -sy);
    // right x fwd is already the true screen-up vector (yaw 0 / pitch 0 gives +Y).
    // The old `* -1.0f` flipped it, which painted every sky panorama upside down: the
    // ground-haze half of the pano landed above the horizon and all day skies read as a
    // flat beige band at eye level.
    const Vec3 up = glm::cross(right, fwd);
    const float nightTint = lightScale_ < 0.5f ? 0.30f : 1.0f;
    const float horizonFade = 0.72f * nightTint;
    // Per-row loop body: identical pixels to the single-threaded version, the row split is
    // Per-row pixel work: the horizontal ray direction is linear in x (one add + one
    // normalise per pixel), the vertical terms are built once per row. The old loop
    // recomputed the whole direction from scratch for every pixel.
    auto rowFn = [&](int y0, int y1) {
        const float invW = 2.0f / float(w_);
        const float x0 = invW * 0.5f - 1.0f;
        for (int y = y0; y < y1; ++y) {
            const float ndcY = 1.0f - 2.0f * (y + 0.5f) / float(h_);
            Vec3 dir = fwd + up * (ndcY * tanY) + right * (x0 * tanX);
            const Vec3 rowStep = right * (invW * tanX);
            uint8_t* row = fb_.data() + size_t(y) * w_ * 4;
            for (int x = 0; x < w_; ++x) {
                const Vec3 n = dir * (1.0f / std::sqrt(glm::dot(dir, dir)));
                dir += rowStep;
                // fastAtan2 + a polynomial asin: the libm atan2/asin pair per pixel was the
                // bulk of the sky pass cost.
                float u = fastAtan2(n.x, -n.z) * 0.15915494f + 0.5f;
                float v = 0.5f - fastAsin(n.y) * 0.31830989f;
                int tx = int(u * sw); if (tx < 0) tx = 0; else if (tx >= sw) tx = sw - 1;
                int ty = int(v * sh); if (ty < 0) ty = 0; else if (ty >= sh) ty = sh - 1;
                const uint8_t* pxs = sp + (size_t(ty) * sw + tx) * 4;
                float fr = pxs[0] * nightTint, fg = pxs[1] * nightTint, fb2 = pxs[2] * nightTint;
                // Fade the lower hemisphere into the horizon colour.
                float t = clampf((v - 0.55f) / 0.45f, 0.0f, 1.0f);
                if (t > 0.0f) {
                    fr = lerpf(fr, horizonFade * 255.0f, t);
                    fg = lerpf(fg, horizonFade * 255.0f, t);
                    fb2 = lerpf(fb2, horizonFade * 255.0f, t);
                }
                row[x*4]   = uint8_t(clampf(fr, 0.0f, 255.0f));
                row[x*4+1] = uint8_t(clampf(fg, 0.0f, 255.0f));
                row[x*4+2] = uint8_t(clampf(fb2, 0.0f, 255.0f));
                row[x*4+3] = 255;
                if (nightVision_) {
                    float lum = 0.30f * row[x*4] + 0.59f * row[x*4+1] + 0.11f * row[x*4+2];
                    row[x*4]   = uint8_t(clampf(lum * 0.28f, 0.0f, 255.0f));
                    row[x*4+1] = uint8_t(clampf(lum * 0.92f, 0.0f, 255.0f));
                    row[x*4+2] = uint8_t(clampf(lum * 0.30f, 0.0f, 255.0f));
                }
            }
        }
    };
    // Band-parallel fill through the persistent pool: rows are disjoint, output is
    // identical to the sequential loop.
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;
    const int threads = int(std::min<unsigned>(hw, 8u));
    parallelRows(threads <= 1 || h_ < 64 ? 1 : threads * 2, rowFn);
    std::fill(zbuf_.begin(), zbuf_.end(), 1.0f);
}

void Renderer::beginPass(int id) {
    pass_ = id;
    if (software_) {
        flushTriangles();
        if (id == 1) std::fill(zbuf_.begin(), zbuf_.end(), 1.0f);
        return;
    }
    if (id == 0) {
        glEnable(GL_DEPTH_TEST);
    } else {
        // View model: fresh depth buffer so it always sits in front of the world, but keep
        // a real depth range so the gun's own parts still occlude each other correctly.
        glEnable(GL_DEPTH_TEST);
        glClear(GL_DEPTH_BUFFER_BIT);
    }
}

void Renderer::flushPass(int id) {
    if (shadowBatchOpen_ && !shadowBatchPos_.empty()) flushShadowBatch();
    if (software_) { flushTriangles(); return; }
    (void)id;
}

bool Renderer::sphereInFrame(const Vec3& c, float r) const {
    if (frustum_.empty()) return true;
    for (const auto& pl : frustum_)
        if (pl.x * c.x + pl.y * c.y + pl.z * c.z + pl.w < -r) return false;
    return true;
}

void Renderer::frustumPlanes(std::vector<Vec4>& planes) const {
    planes.clear();
    Mat4 vp = cam_.proj(float(w_) / float(std::max(1, h_))) * cam_.view();
    auto row = [&](int r) { return Vec4(vp[0][r], vp[1][r], vp[2][r], vp[3][r]); };
    Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    // Gribb-Hartmann extraction gives planes whose normals are NOT unit length: the near
    // plane's normal is 2.0 long and the far plane's 0.00005.  sphereInFrame() compares
    //   n.p + d < -r
    // which is only a valid distance test for |n| == 1: an unnormalised plane turns the
    // radius margin into a different number per side, so a sphere that was clearly on
    // screen got culled as soon as it crossed the far/near plane (the cars in the city
    // block disappeared piece by piece as the camera turned).  Normalise every plane.
    auto add = [&](Vec4 pl) {
        float l = std::sqrt(pl.x * pl.x + pl.y * pl.y + pl.z * pl.z);
        if (l > 1e-12f) pl /= l;
        planes.push_back(pl);
    };
    add(r3 + r0);  // left
    add(r3 - r0);  // right
    add(r3 + r1);  // bottom
    add(r3 - r1);  // top
    add(r3 + r2);  // near
    add(r3 - r2);  // far
}

// Night vision post process (software path). A real image intensifier is a monochrome
// (P43 green phosphor) tube fed by a near-IR-biased sensor: it lifts the darkest tones with
// an automatic gain control, blooms around light sources and adds its own tube noise and
// circular vignette. The previous code was a flat green multiply over the colour image,
// which looked like a green filter - this runs the actual luminance through the sensor.
void Renderer::applyNightVisionPost() {
    const int w = w_, h = h_;
    if (w <= 0 || h <= 0) return;
    std::vector<float> lum(size_t(w) * h);
    // 1. NIR-weighted luminance + auto gain (the tube's AGC rides the scene brightness).
    double sum = 0.0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t(y) * w + x) * 4;
            float r = fb_[i] * (1.0f / 255.0f), g = fb_[i+1] * (1.0f / 255.0f), b = fb_[i+2] * (1.0f / 255.0f);
            float yv = 0.38f * r + 0.50f * g + 0.12f * b;   // IR-biased sensor response
            lum[size_t(y) * w + x] = yv;
            sum += yv;
        }
    }
    float mean = float(sum / double(w * h));
    // Auto gain control done the way a tube does it: find the scene's black point and median
    // from a luminance histogram, lift the black point to true black and scale so the median
    // lands on mid grey. That keeps the night sky dark (it sits below the median) instead of
    // washing the whole frame into flat green.
    int hist[64] = {0};
    for (size_t k = 0; k < lum.size(); ++k) {
        int b = int(clampf(lum[k], 0.0f, 0.999f) * 64.0f);
        hist[b]++;
    }
    const float total = float(w * h);
    float acc = 0.0f, blackPt = 0.0f, median = 0.3f;
    bool haveBlack = false, haveMed = false;
    for (int b = 0; b < 64; ++b) {
        acc += hist[b];
        float frac = acc / total;
        if (!haveBlack && frac > 0.08f) { blackPt = float(b) / 64.0f; haveBlack = true; }
        if (!haveMed && frac > 0.55f) { median = float(b) / 64.0f; haveMed = true; }
    }
    blackPt = std::max(blackPt - 0.012f, 0.0f);        // keep a little shadow texture
    float span = std::max(median - blackPt, 0.015f);
    float gain = clampf(0.58f / span, 0.8f, 9.0f) * nvgGain_;
    (void)mean;
    // 2. Halation: light sources bleed through the tube's fibre-optic plate. A cheap box
    //    blur of the bright end of the range, added back with a warm-green tint.
    std::vector<float> bloom(size_t(w) * h, 0.0f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float v = std::max(lum[size_t(y) * w + x] - blackPt, 0.0f) * gain;
            v = 1.0f - std::exp(-v * 1.35f);
            bloom[size_t(y) * w + x] = v > 0.62f ? (v - 0.62f) : 0.0f;
        }
    }
    // separable box blur, radius scaled to the frame so it looks the same at any resolution
    const int rad = std::max(2, w / 160);
    std::vector<float> tmp(size_t(w) * h, 0.0f);
    for (int y = 0; y < h; ++y) {
        float acc = 0.0f;
        for (int x = -rad; x <= rad; ++x) acc += bloom[size_t(y) * w + std::min(std::max(x, 0), w - 1)];
        for (int x = 0; x < w; ++x) {
            tmp[size_t(y) * w + x] = acc / float(2 * rad + 1);
            int xa = std::min(x + rad + 1, w - 1), xb = std::max(x - rad, 0);
            acc += bloom[size_t(y) * w + xa] - bloom[size_t(y) * w + xb];
        }
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int yy = -rad; yy <= rad; ++yy)
                acc += tmp[size_t(std::min(std::max(y + yy, 0), h - 1)) * w + x];
            bloom[size_t(y) * w + x] = acc / float(2 * rad + 1);
        }
    }
    // 3. Compose: gain -> soft shoulder -> phosphor curve, plus bloom, shot noise, tube edge.
    uint32_t rng = 0x1234567u + uint32_t(nvgFrame_++) * 2654435761u;
    auto rnd = [&rng]() -> float {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return float(rng & 0xFFFFFFu) / float(0xFFFFFFu);
    };
    const float cw = w * 0.5f, chh = h * 0.5f;
    const float invR = 1.0f / std::max(cw, chh);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t p = size_t(y) * w + x;
            float v = std::max(lum[p] - blackPt, 0.0f) * gain;
            v = 1.0f - std::exp(-v * 1.35f);            // soft shoulder, no hard clip
            v = std::pow(clampf(v, 0.0f, 1.0f), 0.90f); // phosphor screen gamma
            v = clampf((v - 0.5f) * 1.22f + 0.5f, 0.0f, 1.0f);   // tube contrast
            v += bloom[p] * 0.50f;                       // halation
            // shot noise: strongest in the shadows where the tube runs at max gain
            float n = (rnd() - 0.5f) * (0.055f + 0.05f * (1.0f - v));
            v = clampf(v + n, 0.0f, 1.0f);
            // circular tube vignette + slightly dark edge (fibre plate falloff)
            float dx = (x - cw) * invR, dy = (y - chh) * invR;
            float d = std::sqrt(dx * dx + dy * dy);
            float vg = 1.0f - clampf((d - 0.55f) * 1.05f, 0.0f, 1.0f);
            v *= (0.30f + 0.70f * vg);
            size_t i = p * 4;
            // P43 phosphor: dominant 545 nm green with a small blue-green pedestal
            fb_[i]     = uint8_t(clampf(v * 0.30f, 0.0f, 1.0f) * 255.0f);
            fb_[i + 1] = uint8_t(clampf(v * 0.97f, 0.0f, 1.0f) * 255.0f);
            fb_[i + 2] = uint8_t(clampf(v * 0.42f, 0.0f, 1.0f) * 255.0f);
            fb_[i + 3] = 255;
        }
    }
}

void Renderer::endFrame() {
    if (software_) {
        flushTriangles();
        if (std::abs(gamma_ - 1.0f) > 0.001f) {
            // r_gamma: one table multiply over the finished software frame. >1 brightens
            // midtones (pow(v, 1/g) with g > 1), <1 deepens them.
            const float inv = 1.0f / gamma_;
            static float lut[256];
            static float lutFor = 0.0f;
            if (lutFor != inv) {
                for (int i = 0; i < 256; ++i) lut[i] = 255.0f * std::pow(i / 255.0f, inv);
                lutFor = inv;
            }
            for (size_t i = 0; i < fb_.size(); i += 4) {
                fb_[i]   = uint8_t(lut[fb_[i]]);
                fb_[i+1] = uint8_t(lut[fb_[i+1]]);
                fb_[i+2] = uint8_t(lut[fb_[i+2]]);
            }
        }
        auto post = [&](auto&& fn) {
            for (int y = 0; y < h_; ++y) for (int x = 0; x < w_; ++x) {
                size_t i = (size_t(y) * w_ + x) * 4;
                float r = fb_[i] / 255.0f, g = fb_[i+1] / 255.0f, b = fb_[i+2] / 255.0f;
                fn(r, g, b, x, y);
                fb_[i] = uint8_t(clampf(r, 0.0f, 1.0f) * 255.0f);
                fb_[i+1] = uint8_t(clampf(g, 0.0f, 1.0f) * 255.0f);
                fb_[i+2] = uint8_t(clampf(b, 0.0f, 1.0f) * 255.0f);
                fb_[i+3] = 255;
            }
        };
        if (nightVision_) applyNightVisionPost();
        if (damageFlash_ > 0.001f) {
            float df = damageFlash_;
            post([df](float& r, float& g, float& b, int, int) {
                r = r * (1.0f - df * 0.45f) + df * 0.55f;
                g *= 1.0f - df * 0.72f;
                b *= 1.0f - df * 0.72f;
            });
        }
        if (vignette_ > 0.001f) {
            float vg = vignette_;
            int cw = std::max(1, w_ / 2), ch = std::max(1, h_ / 2);
            post([vg, cw, ch](float& r, float& g, float& b, int x, int y) {
                float dx = (x - cw) / float(cw), dy = (y - ch) / float(ch);
                float d = std::sqrt(dx * dx + dy * dy);
                float k = 1.0f - clampf((d - 0.65f) * 1.6f, 0.0f, 1.0f) * vg * 0.75f;
                r *= k; g *= k; b *= k;
            });
        }
        return;
    }
    if (damageFlash_ > 0.001f) {
        drawRect2D(0, 0, float(w_), float(h_), Color(0.75f, 0.02f, 0.02f, std::min(0.75f, damageFlash_ * 0.7f)));
    }
    if (vignette_ > 0.001f) {
        // cheap vignette: dark border rects
        float m = vignette_ * 0.25f;
        drawRect2D(0, 0, w_, h_ * m, Color(0,0,0,0.5f));
        drawRect2D(0, h_ * (1-m), w_, h_ * m, Color(0,0,0,0.5f));
        drawRect2D(0, 0, w_ * m, h_, Color(0,0,0,0.5f));
        drawRect2D(w_ * (1-m), 0, w_ * m, h_, Color(0,0,0,0.5f));
    }
    glDisable(GL_DEPTH_TEST);
}

void Renderer::setCamera(const Camera& cam) { cam_ = cam; viewValid_ = false; }

void Renderer::setLightDir(const Vec3& d) {
    float l = glm::length(d);
    lightDir_ = l > 1e-5f ? d / l : Vec3(0.4f, 0.8f, 0.3f);
}

void Renderer::setPointLights(const std::vector<Vec4>& posRadius, const std::vector<Vec3>& color) {
    int n = int(std::min<size_t>(kMaxPointLights, std::min(posRadius.size(), color.size())));
    pointLightCount_ = n;
    for (int i = 0; i < n; ++i) {
        pointLightPos_[i] = posRadius[size_t(i)];
        pointLightCol_[i] = color[size_t(i)];
    }
}

void Renderer::uploadPointLightsGL() {
    if (!prog3D_ || u3d_.lightCount < 0) return;
    glUniform1i(u3d_.lightCount, pointLightCount_);
    for (int i = 0; i < pointLightCount_; ++i) {
        glUniform4f(u3d_.lightPos[i], pointLightPos_[i].x, pointLightPos_[i].y, pointLightPos_[i].z,
                    pointLightPos_[i].w);
        glUniform3f(u3d_.lightCol[i], pointLightCol_[i].x, pointLightCol_[i].y, pointLightCol_[i].z);
    }
}

void Renderer::drawMeshVC(const float* verts, int vertCount, const float* uvs, const float* normals,
                          const float* cols, const Mat4& model, const Color& tint, unsigned texId, bool textured) {
    vcNext_ = cols;
    drawMesh(verts, vertCount, uvs, normals, model, tint, texId, textured);
    vcNext_ = nullptr;
}

void Renderer::drawMesh(const float* verts, int vertCount, const float* uvs, const float* normals,
                        const Mat4& model, const Color& tint, unsigned texId, bool textured) {
    if (vertCount <= 0) return;
    bool card = twoSidedNext_;
    twoSidedNext_ = false;
    bool additive = additiveNext_;
    additiveNext_ = false;
    const float* vc = vcNext_;
    vcNext_ = nullptr;
    if (software_) {
        Mat4 view = cam_.view();
        Mat4 proj = cam_.proj(float(w_) / float(h_));
        Mat4 mv = view * model;
        Mat3 nrmMat = Mat3(mv);
        Vec3 lightDir = lightDir_;
        Vec3 fillDir = glm::normalize(Vec3(-0.55f, 0.25f, -0.65f));
        // Per-vertex data in *eye space* (needed for near-plane clipping),
        // plus projected screen coords for the actual rasterisation.
        struct EyeVert { Vec4 eye; Vec2 uv; float light; Vec3 nrm; Vec3 col{1,1,1}; };
        for (int i = 0; i + 2 < vertCount; i += 3) {
            EyeVert ev[3];
            for (int j = 0; j < 3; ++j) {
                ev[j].eye = mv * Vec4(verts[(i+j)*3], verts[(i+j)*3+1], verts[(i+j)*3+2], 1.0f);
                ev[j].uv = uvs ? Vec2(uvs[(i+j)*2], uvs[(i+j)*2+1]) : Vec2(0, 0);
                float diff = 0.78f;
                ev[j].nrm = Vec3(0, 0, 0);
                if (vc) ev[j].col = Vec3(vc[(i+j)*3], vc[(i+j)*3+1], vc[(i+j)*3+2]);
                if (normals) {
                    Vec3 n = glm::normalize(nrmMat * Vec3(normals[(i+j)*3], normals[(i+j)*3+1], normals[(i+j)*3+2]));
                    ev[j].nrm = n;
                    float sun = std::max(glm::dot(n, lightDir), 0.0f);
                    float fill = std::max(glm::dot(n, fillDir), 0.0f);
                    float hemi = 0.5f + 0.5f * n.y;               // sky light from above, bounce from below
                    if (card) {
                        // Foliage cards: soften the directional term so billboards never
                        // flash dark when their plane turns edge-on to the sun.
                        sun = sun * 0.55f + 0.25f;
                        fill = fill * 0.5f + 0.15f;
                    }
                    diff = 0.30f + 0.42f * sun + 0.21f * fill + 0.28f * hemi;
                }
                // Point lights: shade the vertex with the sum of the nearest lamps, using the
                // model-space normal on the way to world space (the old model had no point
                // lights at all, so a lamp head was only a bright box with no pool under it).
                float pl = 0.0f;
                if (pointLightCount_ > 0 && normals) {
                    Vec3 wp = Vec3(model * Vec4(verts[(i+j)*3], verts[(i+j)*3+1], verts[(i+j)*3+2], 1.0f));
                    Vec3 wn = glm::normalize(Mat3(model) * Vec3(normals[(i+j)*3], normals[(i+j)*3+1], normals[(i+j)*3+2]));
                    for (int li = 0; li < pointLightCount_; ++li) {
                        Vec3 d = Vec3(pointLightPos_[li]) - wp;
                        float dist = glm::length(d);
                        float rad = std::max(0.05f, pointLightPos_[li].w);
                        if (dist >= rad) continue;
                        float att = 1.0f - dist / rad;
                        att *= att;
                        float nl = std::max(0.0f, glm::dot(wn, d / std::max(dist, 0.001f)));
                        float lum = pointLightCol_[li].x * 0.30f + pointLightCol_[li].y * 0.59f + pointLightCol_[li].z * 0.11f;
                        pl += nl * att * lum;
                    }
                }
                ev[j].light = (diff * lightScale_ + pl);
            }
            // Clip the triangle against the near plane z = -NEAR in eye space
            // (OpenGL eye space looks down -Z). Keeps geometry that straddles the camera.
            const float NEAR_Z = -0.08f;
            auto inside = [&](const EyeVert& v) { return v.eye.z <= NEAR_Z; };
            EyeVert poly[4]; int pn = 0;
            for (int j = 0; j < 3; ++j) {
                const EyeVert& a = ev[j];
                const EyeVert& b = ev[(j + 1) % 3];
                bool ia = inside(a), ib = inside(b);
                if (ia) poly[pn++] = a;
                if (ia != ib) {
                    float t = (NEAR_Z - a.eye.z) / (b.eye.z - a.eye.z);
                    EyeVert c;
                    c.eye = a.eye + (b.eye - a.eye) * t;
                    c.uv = a.uv + (b.uv - a.uv) * t;
                    c.light = a.light + (b.light - a.light) * t;
                    poly[pn++] = c;
                }
            }
            if (pn < 3) continue;
            auto emit = [&](const EyeVert& a, const EyeVert& b, const EyeVert& c) {
                SoftVert sv[3];
                const EyeVert* src[3] = {&a, &b, &c};
                for (int k = 0; k < 3; ++k) {
                    Vec4 p = src[k]->eye;
                    Vec4 c4 = proj * p;
                    float iw = 1.0f / std::max(1e-4f, -p.z);
                    sv[k].iw = iw;
                    sv[k].screen = Vec3((c4.x / c4.w * 0.5f + 0.5f) * w_, (1.0f - (c4.y / c4.w * 0.5f + 0.5f)) * h_, c4.z / c4.w);
                    sv[k].uv = src[k]->uv;
                    sv[k].light = src[k]->light;
                    sv[k].nrm = src[k]->nrm;
                    sv[k].col = src[k]->col;
                }
                queueTriangle3D(sv[0], sv[1], sv[2], textured ? texId : 0, tint);
                if (card && !tris_.empty()) tris_.back().twoSided = true;
                if (additive && !tris_.empty()) tris_.back().additive = true;
                stats_.triangles++;
            };
            for (int k = 1; k + 1 < pn; ++k) emit(poly[0], poly[k], poly[k + 1]);
        }
        stats_.drawCalls++;
        return;
    }
    glUseProgram(prog3D_);
    glUniform1f(u3d_.card, card ? 1.0f : 0.0f);
    glUniform1f(u3d_.shadow, shadowPass_ ? 1.0f : 0.0f);
    glUniform1f(u3d_.nightGain, nightVision_ ? 1.0f : 0.0f);
    glUniform1f(u3d_.useVC, vc ? 1.0f : 0.0f);
    if (additive) {
        glBlendFunc(GL_ONE, GL_ONE);
        glDepthMask(GL_FALSE);
    }
    if (shadowPass_) {
        // Shadows must still be depth-tested against the already-rendered scene: the old
        // code disabled the depth test so ground shadows were painted over walls and
        // obstacles in front of them (visible through buildings). Keep GL_LESS, only drop
        // the depth write and multiply the destination colour.
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    }
    if (!viewValid_) {
        viewMat_ = cam_.view();
        projMat_ = cam_.proj(float(w_) / float(std::max(1, h_)));
        viewValid_ = true;
    }
    const Mat4& view = viewMat_;
    const Mat4& proj = projMat_;
    glUniformMatrix4fv(u3d_.model, 1, GL_FALSE, &model[0][0]);
    glUniformMatrix4fv(u3d_.view, 1, GL_FALSE, &view[0][0]);
    glUniformMatrix4fv(u3d_.proj, 1, GL_FALSE, &proj[0][0]);
    glUniform4f(u3d_.tint, tint.r, tint.g, tint.b, tint.a);
    unsigned gid = textured ? glTexture(texId) : 0;
    glUniform1i(u3d_.textured, gid ? 1 : 0);
    glUniform1i(u3d_.tex, 0);
    glUniform3f(u3d_.lightDir, lightDir_.x, lightDir_.y, lightDir_.z);
    glUniform3f(u3d_.lightColor, lightScale_, lightScale_, lightScale_);
    uploadPointLightsGL();
    glUniform3f(u3d_.camPos, cam_.pos.x, cam_.pos.y, cam_.pos.z);
    if (gid) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gid);
    }
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), verts, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    if (uvs) {
        glBindBuffer(GL_ARRAY_BUFFER, uvbuf_);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 2 * sizeof(float), uvs, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    } else {
        glDisableVertexAttribArray(1);
    }
    if (normals) {
        glBindBuffer(GL_ARRAY_BUFFER, nbuf_);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), normals, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    } else {
        glDisableVertexAttribArray(2);
    }
    if (vc) {
        glBindBuffer(GL_ARRAY_BUFFER, vcbuf_);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), vc, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    } else {
        glDisableVertexAttribArray(3);
    }
    glDrawArrays(GL_TRIANGLES, 0, vertCount);
    stats_.drawCalls++;
    stats_.triangles += vertCount / 3;
    glBindVertexArray(0);
    if (additive) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_TRUE);
    }
    if (shadowPass_) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
    }
}

void Renderer::clearMeshCache() {
    if (!software_) {
        for (auto& kv : meshCache_) {
            CachedMesh& cm = kv.second;
            if (cm.vao) glDeleteVertexArrays(1, &cm.vao);
            if (cm.vbo) glDeleteBuffers(1, &cm.vbo);
            if (cm.uvb) glDeleteBuffers(1, &cm.uvb);
            if (cm.nb) glDeleteBuffers(1, &cm.nb);
            if (cm.cb) glDeleteBuffers(1, &cm.cb);
        }
    }
    meshCache_.clear();
}

const Renderer::CachedMesh& Renderer::cachedMesh(const float* verts, int vertCount, const float* uvs,
                                                 const float* normals, const float* cols) {
    auto it = meshCache_.find((const void*)verts);
    if (it != meshCache_.end()) return it->second;
    CachedMesh cm;
    cm.count = vertCount;
    glGenVertexArrays(1, &cm.vao);
    glBindVertexArray(cm.vao);
    glGenBuffers(1, &cm.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, cm.vbo);
    glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    if (uvs) {
        glGenBuffers(1, &cm.uvb);
        glBindBuffer(GL_ARRAY_BUFFER, cm.uvb);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 2 * sizeof(float), uvs, GL_STATIC_DRAW);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    }
    if (normals) {
        glGenBuffers(1, &cm.nb);
        glBindBuffer(GL_ARRAY_BUFFER, cm.nb);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), normals, GL_STATIC_DRAW);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    }
    if (cols) {
        glGenBuffers(1, &cm.cb);
        glBindBuffer(GL_ARRAY_BUFFER, cm.cb);
        glBufferData(GL_ARRAY_BUFFER, vertCount * 3 * sizeof(float), cols, GL_STATIC_DRAW);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    }
    glBindVertexArray(0);
    auto ins = meshCache_.emplace((const void*)verts, cm);
    return ins.first->second;
}

void Renderer::drawMeshCached(const float* verts, int vertCount, const float* uvs, const float* normals,
                              const float* cols, const Mat4& model, const Color& tint, unsigned texId,
                              bool textured, bool card) {
    if (vertCount <= 0) return;
    if (software_) {
        // Software path: the generic path does the CPU projection/queueing (it also handles
        // the two-sided card flag, which only exists in the software rasteriser).
        if (cols) drawMeshVC(verts, vertCount, uvs, normals, cols, model, tint, texId, textured);
        else if (card) drawMeshCard(verts, vertCount, uvs, normals, model, tint, texId, textured);
        else drawMesh(verts, vertCount, uvs, normals, model, tint, texId, textured);
        return;
    }
    // GL + cached: bind the pre-uploaded VAO and draw with uniforms only. This used to run
    // only for card (foliage) draws - the old condition read `software_ || !card`, so every
    // non-card model (vehicles, lamps, mountains, guns) fell back to the generic path and
    // re-uploaded its vertex arrays with glBufferData(GL_DYNAMIC_DRAW) on every draw, every
    // frame: thousands of buffer uploads per frame in dense maps.
    // Skinned meshes are rebuilt into ModelManager's scratch buffers every frame, so the
    // vertex pointer is the SAME address while its contents change.  Caching by address
    // would freeze the first pose on the GPU (and the cache lookup is pointless work);
    // those draws take the streaming path below instead.
    if (cols == dynamicVertsCols_ && dynamicVerts_ != nullptr && verts == dynamicVerts_) {
        drawMesh(verts, vertCount, uvs, normals, model, tint, texId, textured);
        return;
    }
    const CachedMesh& cm = cachedMesh(verts, vertCount, uvs, normals, cols);
    glUseProgram(prog3D_);
    glUniform1f(u3d_.card, card ? 1.0f : 0.0f);
    glUniform1f(u3d_.nightGain, nightVision_ ? 1.0f : 0.0f);
    glUniform1f(u3d_.useVC, cols ? 1.0f : 0.0f);
    if (!viewValid_) {
        viewMat_ = cam_.view();
        projMat_ = cam_.proj(float(w_) / float(std::max(1, h_)));
        viewValid_ = true;
    }
    glUniformMatrix4fv(u3d_.model, 1, GL_FALSE, &model[0][0]);
    glUniformMatrix4fv(u3d_.view, 1, GL_FALSE, &viewMat_[0][0]);
    glUniformMatrix4fv(u3d_.proj, 1, GL_FALSE, &projMat_[0][0]);
    glUniform4f(u3d_.tint, tint.r, tint.g, tint.b, tint.a);
    unsigned gid = textured ? glTexture(texId) : 0;
    glUniform1i(u3d_.textured, gid ? 1 : 0);
    glUniform1i(u3d_.tex, 0);
    glUniform3f(u3d_.lightDir, lightDir_.x, lightDir_.y, lightDir_.z);
    glUniform3f(u3d_.lightColor, lightScale_, lightScale_, lightScale_);
    uploadPointLightsGL();
    glUniform3f(u3d_.camPos, cam_.pos.x, cam_.pos.y, cam_.pos.z);
    if (gid) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gid);
    }
    glBindVertexArray(cm.vao);
    glDrawArrays(GL_TRIANGLES, 0, vertCount);
    stats_.drawCalls++;
    stats_.triangles += vertCount / 3;
    glBindVertexArray(0);
}

void Renderer::drawMeshCard(const float* verts, int vertCount, const float* uvs, const float* normals,
                            const Mat4& model, const Color& tint, unsigned texId, bool textured) {
    twoSidedNext_ = true;
    drawMesh(verts, vertCount, uvs, normals, model, tint, texId, textured);
    twoSidedNext_ = false;
}

bool Renderer::appendGeoBatch(const float* v, int vcount, const float* uv, const float* nrm,
                              const Color& tint, unsigned texId, bool textured) {
    // Only opaque static geometry is batched: an alpha-blended or additive draw has to keep
    // its own ordering, so the caller falls back to an immediate draw for those.
    if (!geoBatchOpen_ || tint.a < 0.999f || shadowPass_ || twoSidedNext_ || additiveNext_) return false;
    GeoBucket& b = geoBatch_[textured ? texId : 0u];
    b.pos.insert(b.pos.end(), v, v + vcount * 3);
    if (uv) b.uv.insert(b.uv.end(), uv, uv + vcount * 2);
    else b.uv.insert(b.uv.end(), vcount * 2, 0.0f);
    if (nrm) b.nrm.insert(b.nrm.end(), nrm, nrm + vcount * 3);
    else b.nrm.insert(b.nrm.end(), vcount * 3, 0.0f);
    // Per-vertex colour carries the tint, so one bucket (one texture) can hold boxes of
    // different tints in a single draw.
    for (int i = 0; i < vcount; ++i) {
        b.col.push_back(tint.r); b.col.push_back(tint.g); b.col.push_back(tint.b);
    }
    return true;
}

void Renderer::beginGeoBatch() {
    geoBatch_.clear();
    geoBatchOpen_ = true;
}

void Renderer::flushGeoBatch() {
    geoBatchOpen_ = false;
    if (geoBatch_.empty()) return;
    // Submit one draw per texture bucket. Per-vertex colours hold each box's tint, so the
    // bucket does not have to split on tint - the old path issued one draw per BOX FACE.
    for (auto& [texId, b] : geoBatch_) {
        int vc = int(b.pos.size() / 3);
        if (vc < 3) continue;
        Mat4 identity = glm::identity<Mat4>();
        Color white(1, 1, 1, 1);
        bool textured = texId != 0;
        drawMeshVC(b.pos.data(), vc, textured ? b.uv.data() : nullptr, b.nrm.data(),
                   b.col.data(), identity, white, texId, textured);
    }
    geoBatch_.clear();
}

void Renderer::drawBox(const Vec3& center, const Vec3& size, const Color& color, unsigned texId, bool textured) {
    float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    float v[36 * 3] = {
        -hx,-hy,-hz,  hx,-hy,-hz,  hx, hy,-hz,  -hx,-hy,-hz,  hx, hy,-hz, -hx, hy,-hz,
        -hx,-hy, hz,  hx,-hy, hz,  hx, hy, hz,  -hx,-hy, hz,  hx, hy, hz, -hx, hy, hz,
        -hx,-hy,-hz,  hx,-hy,-hz,  hx,-hy, hz,  -hx,-hy,-hz,  hx,-hy, hz, -hx,-hy, hz,
        -hx, hy,-hz,  hx, hy,-hz,  hx, hy, hz,  -hx, hy,-hz,  hx, hy, hz, -hx, hy, hz,
        -hx,-hy,-hz, -hx, hy,-hz, -hx, hy, hz,  -hx,-hy,-hz, -hx, hy, hz, -hx,-hy, hz,
         hx,-hy,-hz,  hx, hy,-hz,  hx, hy, hz,   hx,-hy,-hz,  hx, hy, hz,  hx,-hy, hz,
    };
    float n[36 * 3] = {
        0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1,
        0,0, 1, 0,0, 1, 0,0, 1, 0,0, 1, 0,0, 1, 0,0, 1,
        0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0,
        0, 1,0, 0, 1,0, 0, 1,0, 0, 1,0, 0, 1,0, 0, 1,0,
        -1,0,0, -1,0,0, -1,0,0, -1,0,0, -1,0,0, -1,0,0,
         1,0,0,  1,0,0,  1,0,0,  1,0,0,  1,0,0,  1,0,0,
    };
    float uv[36 * 2] = {
        0,0, size.x,0, size.x,size.y, 0,0, size.x,size.y, 0,size.y,
        0,0, size.x,0, size.x,size.y, 0,0, size.x,size.y, 0,size.y,
        0,0, size.x,0, size.x,size.z, 0,0, size.x,size.z, 0,size.z,
        0,0, size.x,0, size.x,size.z, 0,0, size.x,size.z, 0,size.z,
        0,0, size.z,0, size.z,size.y, 0,0, size.z,size.y, 0,size.y,
        0,0, size.z,0, size.z,size.y, 0,0, size.z,size.y, 0,size.y,
    };
    for (int i = 0; i < 36 * 2; ++i) uv[i] *= 0.5f;
    if (geoBatchOpen_) {
        // The batch is world-space: add the translation to the local corner offsets here.
        for (int i = 0; i < 36; ++i) {
            v[i * 3] += center.x; v[i * 3 + 1] += center.y; v[i * 3 + 2] += center.z;
        }
        if (appendGeoBatch(v, 36, textured ? uv : nullptr, n, color, texId, textured)) return;
        Mat4 model = glm::identity<Mat4>();
        drawMesh(v, 36, textured ? uv : nullptr, n, model, color, texId, textured);
        return;
    }
    Mat4 model = glm::translate(glm::identity<Mat4>(), center);
    drawMesh(v, 36, textured ? uv : nullptr, n, model, color, texId, textured);
}

void Renderer::drawBoxTex(const Vec3& center, const Vec3& size, float yaw, const Color& color,
                          unsigned texId, bool textured, const BoxTex& bt, float uvk) {
    float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float cr = std::cos(yaw), sr = std::sin(yaw);
    auto P = [&](float x, float y, float z) -> Vec3 {
        return center + Vec3(x * cr + z * sr, y, -x * sr + z * cr);
    };
    // World-space planar UVs: every face maps through the two world axes perpendicular to
    // its normal, so facades tiles continuously across neighbouring boxes (window grids
    // line up between wall segments instead of restarting per box).
    bool txS = textured, txT = textured, txB = textured;
    if (textured) {
        if (bt.side) txS = true;
        if (bt.top) txT = true;
        if (bt.bottom) txB = true;
    }
    unsigned tS = bt.side ? bt.side : texId;
    unsigned tT = bt.top ? bt.top : texId;
    unsigned tB = bt.bottom ? bt.bottom : texId;
    auto emit = [&](Vec3 n, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, unsigned t, bool tx) {
        float v[18] = {p0.x,p0.y,p0.z, p1.x,p1.y,p1.z, p2.x,p2.y,p2.z,
                       p0.x,p0.y,p0.z, p2.x,p2.y,p2.z, p3.x,p3.y,p3.z};
        float uv[12];
        Vec3 ps[4] = {p0, p1, p2, p3};
        for (int i = 0; i < 4; ++i) {
            // Choose the planar projection by the dominant normal axis.
            float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
            float u, vv;
            if (ay >= ax && ay >= az) { u = ps[i].x * uvk; vv = ps[i].z * uvk; }
            else if (ax >= az)        { u = ps[i].z * uvk; vv = -ps[i].y * uvk; }
            else                      { u = ps[i].x * uvk; vv = -ps[i].y * uvk; }
            uv[i*2] = u; uv[i*2+1] = vv;
        }
        float uv6[12] = {uv[0],uv[1], uv[2],uv[3], uv[4],uv[5], uv[0],uv[1], uv[4],uv[5], uv[6],uv[7]};
        float nn[18]; for (int i = 0; i < 6; ++i) { nn[i*3]=n.x; nn[i*3+1]=n.y; nn[i*3+2]=n.z; }
        if (geoBatchOpen_ && appendGeoBatch(v, 6, tx ? uv6 : nullptr, nn, color, t, tx)) return;
        Mat4 model = glm::identity<Mat4>();
        drawMesh(v, 6, tx ? uv6 : nullptr, nn, model, color, t, tx);
    };
    Vec3 nF = Vec3(sr, 0, cr), nR = Vec3(cr, 0, -sr);
    emit(-nF, P(-hx,-hy,-hz), P(hx,-hy,-hz), P(hx,hy,-hz), P(-hx,hy,-hz), tS, txS);
    emit( nF, P(-hx,-hy, hz), P(hx,-hy, hz), P(hx,hy, hz), P(-hx,hy, hz), tS, txS);
    emit(Vec3(0,-1,0), P(-hx,-hy,-hz), P(hx,-hy,-hz), P(hx,-hy,hz), P(-hx,-hy,hz), tB, txB);
    emit(Vec3(0, 1,0), P(-hx, hy,-hz), P(hx, hy,-hz), P(hx, hy,hz), P(-hx, hy,hz), tT, txT);
    emit(-nR, P(-hx,-hy,-hz), P(-hx,hy,-hz), P(-hx,hy,hz), P(-hx,-hy,hz), tS, txS);
    emit( nR, P( hx,-hy,-hz), P( hx,hy,-hz), P( hx,hy,hz), P( hx,-hy,hz), tS, txS);
}

void Renderer::beginShadowBatch() {
    shadowBatchPos_.clear(); shadowBatchCol_.clear(); shadowBatchNrm_.clear();
    shadowBatchOpen_ = true;
}

void Renderer::flushShadowBatch() {
    shadowBatchOpen_ = false;
    int vertCount = int(shadowBatchPos_.size() / 3);
    if (vertCount < 3) { shadowBatchPos_.clear(); shadowBatchCol_.clear(); shadowBatchNrm_.clear(); return; }
    // One submission for every ground shadow of the frame: shadowPass_ makes it a
    // multiply-only blend with no depth write, and per-vertex colours carry each object's
    // own darkness so a single tint no longer forces a draw call per shadow.
    Mat4 model = glm::identity<Mat4>();
    shadowPass_ = true;
    if (software_) {
        // Software path: queue triangles like the GL path so they rasterise in the same
        // depth-sorted batch as the rest of the world pass.
        drawMeshVC(shadowBatchPos_.data(), vertCount, nullptr, shadowBatchNrm_.data(),
                   shadowBatchCol_.data(), model, Color(1, 1, 1, 1), 0, false);
    } else {
        drawMeshVC(shadowBatchPos_.data(), vertCount, nullptr, shadowBatchNrm_.data(),
                   shadowBatchCol_.data(), model, Color(1, 1, 1, 1), 0, false);
    }
    shadowPass_ = false;
    shadowBatchPos_.clear(); shadowBatchCol_.clear(); shadowBatchNrm_.clear();
}

void Renderer::pushShadowPoly(const Vec3* pts, int count, float strength, float feather) {
    if (!pts || count < 3 || strength <= 0.004f) return;
    if (!shadowBatchOpen_) beginShadowBatch();
    const float k = std::max(0.0f, std::min(1.0f, 1.0f - strength));
    // Centroid: the core fan and the feather ring both radiate from it.
    Vec3 c(0.0f);
    for (int i = 0; i < count; ++i) c += pts[i];
    c /= float(count);
    auto post = [&](const Vec3& p, float shade) {
        shadowBatchPos_.push_back(p.x); shadowBatchPos_.push_back(p.y); shadowBatchPos_.push_back(p.z);
        shadowBatchCol_.push_back(shade); shadowBatchCol_.push_back(shade); shadowBatchCol_.push_back(shade);
        shadowBatchNrm_.push_back(0.0f); shadowBatchNrm_.push_back(1.0f); shadowBatchNrm_.push_back(0.0f);
    };
    // 1) Solid core: fan from the centroid, every vertex at the same darkness.
    for (int i = 0; i < count; ++i) {
        post(c, k); post(pts[i], k); post(pts[(i + 1) % count], k);
    }
    // 2) Feather: a ring from the core silhouette to an outward-offset copy whose vertices
    //    carry shade 1.0 (no shadow).  The rasterisers interpolate the vertex colour, so the
    //    penumbra is a real gradient; no shadow map, no FBO, works on both paths.
    if (feather > 0.001f) {
        auto outer = [&](const Vec3& p) {
            Vec3 d = p - c;
            float l = std::sqrt(d.x * d.x + d.z * d.z);
            if (l < 1e-4f) return p + Vec3(0.0f, 0.0f, feather);
            float s2 = (l + feather) / l;
            return Vec3(c.x + d.x * s2, p.y, c.z + d.z * s2);
        };
        for (int i = 0; i < count; ++i) {
            const Vec3& a = pts[i];
            const Vec3& b = pts[(i + 1) % count];
            Vec3 ao = outer(a), bo = outer(b);
            post(a, k); post(b, k); post(bo, 1.0f);
            post(a, k); post(bo, 1.0f); post(ao, 1.0f);
        }
    }
}

void Renderer::drawBoxGroundShadow(const Vec3& center, const Vec3& size, float yaw, float strength) {
    // Soft ground shadow for a box (or a round blob for trees/lamps) under the key light:
    // a core footprint pushed away from the light by an amount proportional to the height,
    // plus a feather ring that fades to full brightness.  The old two nested FLAT quads
    // read as a hard dark rectangle under everything.
    if (strength <= 0.01f) return;
    if (!shadowBatchOpen_) beginShadowBatch();
    const float hx = size.x * 0.5f, hz = size.z * 0.5f;
    const float cr = std::cos(yaw), sr = std::sin(yaw);
    const float groundY = center.y - size.y * 0.5f + 0.04f;
    const float L = 0.8f;
    const float ox = -0.4f / L, oz = -0.3f / L;
    const float reach = std::min(size.y, 12.0f) * 0.55f;
    const float push = reach * 0.62f;
    const float ax = ox * push, az = oz * push;
    Vec3 q[4];
    const float sx[4] = {-hx, hx, hx, -hx};
    const float sz[4] = {-hz, -hz, hz, hz};
    for (int i = 0; i < 4; ++i)
        q[i] = Vec3(center.x + sx[i] * cr + sz[i] * sr + ax, groundY,
                    center.z - sx[i] * sr + sz[i] * cr + az);
    // Feather scales with the footprint so a small crate does not bleed a huge halo.
    const float feather = std::max(0.18f, std::min(1.6f, std::max(size.x, size.z) * 0.30f));
    pushShadowPoly(q, 4, strength, feather);
}


// --- real cast shadows: the silhouette of an arbitrary triangle soup --------------------
// The old tree / bush / lamp shadows were a soft BOX blob under the model
// (drawBoxGroundShadow with a fixed radius), so a conifer cast a square puddle and a lamp
// post cast a circle: the classic "flat blob shadow".  What is built here is the object's
// own outline: every triangle is projected along the key light onto the ground plane, the
// UNION of the projections is rasterised into a small occupancy grid in ground XZ, the grid
// is blurred (that is the penumbra) and turned into a shaded quad mesh whose per-vertex
// darkness = 1 - strength * field.
//
// Why the union matters: the shadow batch multiplies the framebuffer (GL_ZERO,
// GL_SRC_COLOR; the software rasteriser does dst *= sh).  Submitting one flat triangle per
// projected model triangle would multiply overlapping fragments - the four overlapping
// tiers of a conifer would darken 4x and read as a black hole, and the mesh's own front and
// back faces would darken every pixel twice.  Rasterising the union once into a field and
// shading from it gives a single, correct darkness with a real soft edge.
Renderer::ShadowMesh Renderer::buildShadowSilhouette(const float* triVerts, int vertCount,
                                                     const Vec3& toSun, float groundY,
                                                     float strength, float feather, int resolution) {
    ShadowMesh out;
    if (!triVerts || vertCount < 3 || strength <= 0.004f) return out;
    Vec3 L = toSun;
    if (L.y < 0.16f) L.y = 0.16f;                     // grazing sun: keep shadows finite
    L = glm::normalize(L);
    const float kx = -L.x / L.y, kz = -L.z / L.y;     // ground displacement per metre of height
    const int ntri = vertCount / 3;
    float minx = 1e9f, minz = 1e9f, maxx = -1e9f, maxz = -1e9f;
    std::vector<float> px(size_t(ntri) * 3), pz(size_t(ntri) * 3);
    for (int t = 0; t < ntri; ++t) {
        for (int k = 0; k < 3; ++k) {
            const float* v = triVerts + (t * 3 + k) * 3;
            float h = v[1] - groundY;
            if (h < 0.0f) h = 0.0f;                    // below the ground: clamp to the footprint
            float x = v[0] + kx * h, z = v[2] + kz * h;
            px[size_t(t) * 3 + k] = x; pz[size_t(t) * 3 + k] = z;
            minx = std::min(minx, x); maxx = std::max(maxx, x);
            minz = std::min(minz, z); maxz = std::max(maxz, z);
        }
    }
    const float spanX = maxx - minx, spanZ = maxz - minz;
    if (spanX <= 1e-4f || spanZ <= 1e-4f) return out;
    // Occupancy grid: `resolution` cells along the longer axis (the caller picks a LOD:
    // ~28 for a tree next to the camera, 10 far away).  One extra ring of empty cells on
    // every side gives the blur room to fade out before the field is sampled.
    const int R = std::max(6, std::min(64, resolution));
    const float cell = std::max(spanX, spanZ) / float(R);
    const int gx = int(std::ceil(spanX / cell)) + 3;
    const int gz = int(std::ceil(spanZ / cell)) + 3;
    const float ox = minx - 1.5f * cell, oz = minz - 1.5f * cell;
    std::vector<float> mask(size_t(gx) * gz, 0.0f);
    for (int t = 0; t < ntri; ++t) {
        float ax = px[size_t(t) * 3], az = pz[size_t(t) * 3];
        float bx = px[size_t(t) * 3 + 1], bz = pz[size_t(t) * 3 + 1];
        float cx = px[size_t(t) * 3 + 2], cz = pz[size_t(t) * 3 + 2];
        float area = (bx - ax) * (cz - az) - (bz - az) * (cx - ax);
        const float tminx = std::min(ax, std::min(bx, cx)), tmaxx = std::max(ax, std::max(bx, cx));
        const float tminz = std::min(az, std::min(bz, cz)), tmaxz = std::max(az, std::max(bz, cz));
        int ix0 = std::max(0, int((tminx - ox) / cell)), ix1 = std::min(gx - 1, int((tmaxx - ox) / cell));
        int iz0 = std::max(0, int((tminz - oz) / cell)), iz1 = std::min(gz - 1, int((tmaxz - oz) / cell));
        for (int iz = iz0; iz <= iz1; ++iz) {
            float z = oz + (iz + 0.5f) * cell;
            for (int ix = ix0; ix <= ix1; ++ix) {
                float x = ox + (ix + 0.5f) * cell;
                bool inside;
                if (std::abs(area) < 1e-10f) {
                    // Edge-on triangle: no area to test; its mid-point marks the cell so a
                    // sliver (a branch seen end-on) still contributes.
                    float mx = (tminx + tmaxx) * 0.5f, mz = (tminz + tmaxz) * 0.5f;
                    inside = (std::abs(x - mx) <= cell && std::abs(z - mz) <= cell);
                } else {
                    float w0 = ((bx - x) * (cz - z) - (bz - z) * (cx - x)) / area;
                    float w1 = ((cx - x) * (az - z) - (cz - z) * (ax - x)) / area;
                    float w2 = 1.0f - w0 - w1;
                    // Small positive slack (~0.35 cell): a cone rim or a thin trunk must not
                    // fall between two cell centres and vanish from the silhouette.
                    const float m = -0.10f;
                    inside = (w0 >= m && w1 >= m && w2 >= m);
                }
                if (inside) mask[size_t(iz) * gx + ix] = 1.0f;
            }
        }
    }
    bool any = false;
    for (float m : mask) if (m > 0.0f) { any = true; break; }
    if (!any) return out;
    // Penumbra: blur the mask with a tent kernel whose radius is the requested feather
    // (in metres, converted to cells).  Normalising by the kernel's total weight keeps a
    // fully covered neighbourhood at exactly 1.0, so the core darkness is `1 - strength`.
    int rad = int(std::round(std::max(0.04f, feather) / cell));
    rad = std::max(1, std::min(3, rad));
    // Separable tent blur in two passes (x then z): 2 * (2*rad+1) taps per cell instead of
    // (2*rad+1)^2.  `norm` accumulates the weight actually used so edge cells ("partially
    // outside the grid") are not brightened by phantom empty weights.
    auto tent = [&](float d) { return std::max(0.0f, float(rad) + 0.5f - std::abs(d)); };
    std::vector<float> tmp(mask.size(), 0.0f), blur(mask.size(), 0.0f);
    for (int iz = 0; iz < gz; ++iz) {
        for (int ix = 0; ix < gx; ++ix) {
            float acc = 0.0f, wsum = 0.0f;
            for (int d = -rad; d <= rad; ++d) {
                int jx = ix + d;
                if (jx < 0 || jx >= gx) continue;
                float w = tent(float(d));
                acc += mask[size_t(iz) * gx + jx] * w; wsum += w;
            }
            tmp[size_t(iz) * gx + ix] = wsum > 1e-6f ? acc / wsum : 0.0f;
        }
    }
    for (int iz = 0; iz < gz; ++iz) {
        for (int ix = 0; ix < gx; ++ix) {
            float acc = 0.0f, wsum = 0.0f;
            for (int d = -rad; d <= rad; ++d) {
                int jz = iz + d;
                if (jz < 0 || jz >= gz) continue;
                float w = tent(float(d));
                acc += tmp[size_t(jz) * gx + ix] * w; wsum += w;
            }
            blur[size_t(iz) * gx + ix] = wsum > 1e-6f ? acc / wsum : 0.0f;
        }
    }
    // Convert the field to a quad mesh: one quad per cell whose corner values are not all
    // zero.  Vertex shade = 1 - strength * field(corner); corners sample the cell-averaged
    // blur bilinearly, which is what makes the edge gradient continuous across quads.
    auto field = [&](int ci, int cj) -> float {
        // Bilinear sample of the blur field at grid corner (ci, cj), where the field values
        // live at cell centres -> the corner sits half a cell up-left of cell (ci, cj).
        float fx = float(ci) - 0.5f, fz = float(cj) - 0.5f;
        int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
        float tx = fx - float(x0), tz = fz - float(z0);
        auto cellAt = [&](int x, int z) -> float {
            if (x < 0 || z < 0 || x >= gx || z >= gz) return 0.0f;
            return blur[size_t(z) * gx + x];
        };
        float v00 = cellAt(x0, z0), v10 = cellAt(x0 + 1, z0);
        float v01 = cellAt(x0, z0 + 1), v11 = cellAt(x0 + 1, z0 + 1);
        return (v00 * (1 - tx) + v10 * tx) * (1 - tz) + (v01 * (1 - tx) + v11 * tx) * tz;
    };
    auto shadeOf = [&](float f) {
        return std::max(0.0f, std::min(1.0f, 1.0f - strength * f));
    };
    // Vertex field values, computed once per corner.
    std::vector<float> corner(size_t(gx + 1) * (gz + 1), 0.0f);
    float maxField = 0.0f;
    for (int j = 0; j <= gz; ++j)
        for (int i = 0; i <= gx; ++i) {
            float f = field(i, j);
            corner[size_t(j) * (gx + 1) + i] = f;
            if (f > maxField) maxField = f;
        }
    if (maxField <= 0.01f) return out;
    const float cutoff = 0.015f;                       // below this the shade change is invisible
    for (int j = 0; j < gz; ++j) {
        for (int i = 0; i < gx; ++i) {
            float f00 = corner[size_t(j) * (gx + 1) + i];
            float f10 = corner[size_t(j) * (gx + 1) + i + 1];
            float f01 = corner[size_t(j + 1) * (gx + 1) + i];
            float f11 = corner[size_t(j + 1) * (gx + 1) + i + 1];
            if (std::max(std::max(f00, f10), std::max(f01, f11)) < cutoff) continue;
            float x0 = ox + float(i) * cell, x1 = x0 + cell;
            float z0 = oz + float(j) * cell, z1 = z0 + cell;
            auto pushv = [&](float x, float z, float f) {
                out.pos.push_back(x); out.pos.push_back(groundY); out.pos.push_back(z);
                float sh = shadeOf(f);
                out.shade.push_back(sh); out.shade.push_back(sh); out.shade.push_back(sh);
            };
            pushv(x0, z0, f00); pushv(x1, z0, f10); pushv(x1, z1, f11);
            pushv(x0, z0, f00); pushv(x1, z1, f11); pushv(x0, z1, f01);
        }
    }
    return out;
}

void Renderer::pushShadowMesh(const ShadowMesh& m) {
    if (m.pos.empty()) return;
    if (!shadowBatchOpen_) beginShadowBatch();
    const size_t baseN = shadowBatchNrm_.size();
    shadowBatchPos_.insert(shadowBatchPos_.end(), m.pos.begin(), m.pos.end());
    shadowBatchCol_.insert(shadowBatchCol_.end(), m.shade.begin(), m.shade.end());
    shadowBatchNrm_.resize(baseN + m.pos.size(), 0.0f);
    for (size_t i = 1; i < m.pos.size(); i += 3) shadowBatchNrm_[baseN + i] = 1.0f;
}

bool Renderer::shadowBatchPending() const { return shadowBatchOpen_ && !shadowBatchPos_.empty(); }

void Renderer::shadowBatchShadeRange(float& lo, float& hi) const {
    lo = 1.0f; hi = 0.0f;
    for (size_t i = 0; i + 2 < shadowBatchCol_.size(); i += 3) {
        lo = std::min(lo, shadowBatchCol_[i]);
        hi = std::max(hi, shadowBatchCol_[i]);
    }
    if (shadowBatchCol_.empty()) { lo = hi = 1.0f; }
}

void Renderer::drawShadowPoly3D(const Vec3* pts, int count, float strength) {
    // Default feather: a fixed fraction of the polygon's own radius, so every call gets a
    // soft edge without changing the call sites.
    if (!pts || count < 3 || strength <= 0.01f) return;
    Vec3 c(0.0f);
    for (int i = 0; i < count; ++i) c += pts[i];
    c /= float(count);
    float r = 0.0f;
    for (int i = 0; i < count; ++i) {
        Vec3 d = pts[i] - c;
        r = std::max(r, std::sqrt(d.x * d.x + d.z * d.z));
    }
    pushShadowPoly(pts, count, strength, std::max(0.35f, r * 0.42f));
}

void Renderer::drawBoxRot(const Vec3& center, const Vec3& size, float yaw, const Color& color, unsigned texId, bool textured) {
    float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float cr = std::cos(yaw), sr = std::sin(yaw);
    // The old drawBox multiplied per-face UVs by a flat 0.5 factor, so rotating the model
    // would also rotate/skew the texture. Here UVs are in world metres scaled by the same
    // 0.5 texel-per-metre factor, which keeps arbitrary yaw tiles seamlessly.
    auto P = [&](float x, float y, float z) -> Vec3 {
        return center + Vec3(x * cr + z * sr, y, -x * sr + z * cr);
    };
    // 6 faces with local corners; winding is irrelevant (culling is disabled everywhere).
    const float uvk = 0.5f;
    auto emit = [&](Vec3 n, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, float uw, float uh) {
        float v[18] = {p0.x,p0.y,p0.z, p1.x,p1.y,p1.z, p2.x,p2.y,p2.z,
                       p0.x,p0.y,p0.z, p2.x,p2.y,p2.z, p3.x,p3.y,p3.z};
        float uv[12] = {0,0, uw*uvk,0, uw*uvk,uh*uvk, 0,0, uw*uvk,uh*uvk, 0,uh*uvk};
        float nn[18]; for (int i = 0; i < 6; ++i) { nn[i*3]=n.x; nn[i*3+1]=n.y; nn[i*3+2]=n.z; }
        Mat4 model = glm::identity<Mat4>();
        drawMesh(v, 6, textured ? uv : nullptr, nn, model, color, texId, textured);
    };
    Vec3 nF = Vec3(sr, 0, cr), nR = Vec3(cr, 0, -sr);
    emit(-nF, P(-hx,-hy,-hz), P(hx,-hy,-hz), P(hx,hy,-hz), P(-hx,hy,-hz), size.x, size.y);
    emit( nF, P(-hx,-hy, hz), P(hx,-hy, hz), P(hx,hy, hz), P(-hx,hy, hz), size.x, size.y);
    emit(Vec3(0,-1,0), P(-hx,-hy,-hz), P(hx,-hy,-hz), P(hx,-hy,hz), P(-hx,-hy,hz), size.x, size.z);
    emit(Vec3(0, 1,0), P(-hx, hy,-hz), P(hx, hy,-hz), P(hx, hy,hz), P(-hx, hy,hz), size.x, size.z);
    emit(-nR, P(-hx,-hy,-hz), P(-hx,hy,-hz), P(-hx,hy,hz), P(-hx,-hy,hz), size.z, size.y);
    emit( nR, P( hx,-hy,-hz), P( hx,hy,-hz), P( hx,hy,hz), P( hx,-hy,hz), size.z, size.y);
}

void Renderer::drawBoxModel(const Vec3& c, const Vec3& size, const Mat4& model, const Color& color,
                            unsigned texId, bool textured) {
    float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float uvk = 0.5f;
    auto emit = [&](Vec3 n, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, float uw, float uh) {
        float v[18] = {p0.x,p0.y,p0.z, p1.x,p1.y,p1.z, p2.x,p2.y,p2.z,
                       p0.x,p0.y,p0.z, p2.x,p2.y,p2.z, p3.x,p3.y,p3.z};
        float uv[12] = {0,0, uw*uvk,0, uw*uvk,uh*uvk, 0,0, uw*uvk,uh*uvk, uw*0,uh*uvk};
        float nn[18]; for (int i = 0; i < 6; ++i) { nn[i*3]=n.x; nn[i*3+1]=n.y; nn[i*3+2]=n.z; }
        drawMesh(v, 6, textured ? uv : nullptr, nn, model, color, texId, textured);
    };
    Vec3 lc = c;
    emit(Vec3(0,0,-1), lc + Vec3(-hx,-hy,-hz), lc + Vec3(hx,-hy,-hz), lc + Vec3(hx,hy,-hz), lc + Vec3(-hx,hy,-hz), size.x, size.y);
    emit(Vec3(0,0, 1), lc + Vec3(-hx,-hy, hz), lc + Vec3(hx,-hy, hz), lc + Vec3(hx,hy, hz), lc + Vec3(-hx,hy, hz), size.x, size.y);
    emit(Vec3(0,-1,0), lc + Vec3(-hx,-hy,-hz), lc + Vec3(hx,-hy,-hz), lc + Vec3(hx,-hy,hz), lc + Vec3(-hx,-hy,hz), size.x, size.z);
    emit(Vec3(0, 1,0), lc + Vec3(-hx, hy,-hz), lc + Vec3(hx, hy,-hz), lc + Vec3(hx, hy,hz), lc + Vec3(-hx, hy,hz), size.x, size.z);
    emit(Vec3(-1,0,0), lc + Vec3(-hx,-hy,-hz), lc + Vec3(-hx,hy,-hz), lc + Vec3(-hx,hy,hz), lc + Vec3(-hx,-hy,hz), size.z, size.y);
    emit(Vec3( 1,0,0), lc + Vec3( hx,-hy,-hz), lc + Vec3( hx,hy,-hz), lc + Vec3( hx,hy,hz), lc + Vec3( hx,-hy,hz), size.z, size.y);
}

void Renderer::drawLine(const Vec3& a, const Vec3& b, const Color& color) {
    // Thin camera-facing ribbon (two triangles). Previously this pushed 2 vertices
    // with GL_TRIANGLES, which rasterises nothing at all.
    Vec3 dir = b - a;
    float len = glm::length(dir);
    if (len < 1e-5f) return;
    Vec3 mid = (a + b) * 0.5f;
    Vec3 toCam = cam_.pos - mid;
    Vec3 side = glm::cross(dir, toCam);
    float sideLen = glm::length(side);
    if (sideLen < 1e-6f) side = Vec3(1, 0, 0); else side = side / sideLen;
    const float halfW = 0.012f + len * 0.0015f;   // keep distant lines visible
    Vec3 r = side * halfW;
    Vec3 p0 = a - r, p1 = a + r, p2 = b + r, p3 = b - r;
    float v[18] = {p0.x,p0.y,p0.z, p1.x,p1.y,p1.z, p2.x,p2.y,p2.z,
                   p0.x,p0.y,p0.z, p2.x,p2.y,p2.z, p3.x,p3.y,p3.z};
    Vec3 nrm = glm::normalize(toCam);
    float n[18]; for (int i = 0; i < 6; ++i) { n[i*3]=nrm.x; n[i*3+1]=nrm.y; n[i*3+2]=nrm.z; }
    Mat4 model = glm::identity<Mat4>();
    drawMesh(v, 6, nullptr, n, model, color, 0, false);
}

void Renderer::drawQuad3D(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h, const Color& color, unsigned texId) {
    drawQuad3DUV(center, right, up, w, h, 0.0f, 0.0f, 1.0f, 1.0f, color, texId);
}

void Renderer::billboardAxes(const Vec3& center, float roll, const Vec3& camRight, const Vec3& camUp, Vec3& outR, Vec3& outU) {
    (void)center;
    if (std::abs(roll) < 1e-4f) { outR = camRight; outU = camUp; return; }
    float c = std::cos(roll), s = std::sin(roll);
    outR = camRight * c + camUp * s;
    outU = camUp * c - camRight * s;
}

void Renderer::drawQuad3DUV(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h,
                            float u0, float v0, float u1, float v1, const Color& color, unsigned texId) {
    Vec3 r = right * (w * 0.5f), u = up * (h * 0.5f);
    Vec3 p[4] = {center - r - u, center + r - u, center + r + u, center - r + u};
    float v[18] = {p[0].x,p[0].y,p[0].z, p[1].x,p[1].y,p[1].z, p[2].x,p[2].y,p[2].z,
                   p[0].x,p[0].y,p[0].z, p[2].x,p[2].y,p[2].z, p[3].x,p[3].y,p[3].z};
    float uv[12] = {u0,v0, u1,v0, u1,v1, u0,v0, u1,v1, u0,v1};
    Vec3 nrm = glm::normalize(glm::cross(right, up));
    float n[18]; for (int i = 0; i < 6; ++i) { n[i*3]=nrm.x; n[i*3+1]=nrm.y; n[i*3+2]=nrm.z; }
    Mat4 model = glm::identity<Mat4>();
    drawMesh(v, 6, uv, n, model, color, texId, texId != 0);
}

void Renderer::drawQuad3DAdd(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h,
                             float u0, float v0, float u1, float v1, const Color& color, unsigned texId) {
    Vec3 r = right * (w * 0.5f), u = up * (h * 0.5f);
    Vec3 p[4] = {center - r - u, center + r - u, center + r + u, center - r + u};
    float v[18] = {p[0].x,p[0].y,p[0].z, p[1].x,p[1].y,p[1].z, p[2].x,p[2].y,p[2].z,
                   p[0].x,p[0].y,p[0].z, p[2].x,p[2].y,p[2].z, p[3].x,p[3].y,p[3].z};
    float uv[12] = {u0,v0, u1,v0, u1,v1, u0,v0, u1,v1, u0,v1};
    Vec3 nrm = glm::normalize(glm::cross(right, up));
    float n[18]; for (int i = 0; i < 6; ++i) { n[i*3]=nrm.x; n[i*3+1]=nrm.y; n[i*3+2]=nrm.z; }
    Mat4 model = glm::identity<Mat4>();
    additiveNext_ = true;
    drawMesh(v, 6, uv, n, model, color, texId, texId != 0);
    additiveNext_ = false;
}

void Renderer::beginBatch2D() {
    batch2DVerts_.clear();
    batch2DRuns_.clear();
    batch2DQuads_.clear();
    batch2DOpen_ = true;
}

void Renderer::appendQuad2D(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                            const Color& color, unsigned texId, bool textured, int kind) {
    float v[24] = {x,y,u0,v0, x+w,y,u1,v0, x+w,y+h,u1,v1,
                   x,y,u0,v0, x+w,y+h,u1,v1, x,y+h,u0,v1};
    if (!appendBatch2D(v, 6, color, texId, textured, kind)) return;
    if (kind != 0) batch2DQuads_.push_back(Quad2D{x, y, w, h, u0, v0, u1, v1});
}

bool Renderer::appendBatch2D(const float* verts, int count, const Color& color, unsigned texId, bool textured, int kind) {
    if (!batch2DOpen_) return false;
    const unsigned key = textured ? texId : 0u;
    const int first = int(batch2DVerts_.size() / 8);
    batch2DVerts_.reserve(batch2DVerts_.size() + size_t(count) * 8);
    for (int i = 0; i < count; ++i) {
        batch2DVerts_.push_back(verts[i*4]); batch2DVerts_.push_back(verts[i*4+1]);
        batch2DVerts_.push_back(verts[i*4+2]); batch2DVerts_.push_back(verts[i*4+3]);
        batch2DVerts_.push_back(color.r); batch2DVerts_.push_back(color.g);
        batch2DVerts_.push_back(color.b); batch2DVerts_.push_back(color.a);
    }
    if (!batch2DRuns_.empty()) {
        Run2D& last = batch2DRuns_.back();
        if (last.tex == key && last.kind == kind && last.first + last.count == first) {
            last.count += count;
            return true;
        }
    }
    batch2DRuns_.push_back(Run2D{key, first, count, kind});
    return true;
}

void Renderer::flushBatches2D() {
    batch2DOpen_ = false;
    if (batch2DRuns_.empty()) { batch2DVerts_.clear(); return; }
    if (software_) {
        // Replay every op through the same immediate primitive functions, so the software
        // framebuffer is bit-identical to drawing without the batch.
        size_t qi = 0;
        for (const Run2D& run : batch2DRuns_) {
            for (int v = run.first; v < run.first + run.count;) {
                const float* q = &batch2DVerts_[size_t(v) * 8];
                const Color c(q[4], q[5], q[6], q[7]);
                if (run.kind == 0) {                      // raw triangle
                    cpuTriangle(Vec2(q[0], q[1]), Vec2(q[8], q[9]), Vec2(q[16], q[17]), c);
                    stats_.drawCalls++;
                    v += 3;
                } else {
                    const Quad2D& qd = batch2DQuads_[qi++];
                    if (run.kind == 2) {
                        cpuRect(qd.x, qd.y, qd.w, qd.h, c);
                        stats_.drawCalls++;
                    } else {
                        cpuImage(qd.x, qd.y, qd.w, qd.h, run.tex, qd.u0, qd.v0, qd.u1, qd.v1, c);
                        stats_.drawCalls++;
                    }
                    v += 6;
                }
            }
        }
        batch2DVerts_.clear();
        batch2DRuns_.clear();
        batch2DQuads_.clear();
        return;
    }
    glDisable(GL_DEPTH_TEST);
    glUseProgram(prog2D_);
    glUniform2f(u2d_.res, float(w_), float(h_));
    glUniform4f(u2d_.color, 1, 1, 1, 1);
    glUniform4f(u2d_.color2, 1, 1, 1, 1);
    glUniform1i(u2d_.gradient, 0);
    glUniform1f(u2d_.useVC, 1.0f);
    glUniform1i(u2d_.tex, 0);
    if (!batch2DVao_) {
        glGenVertexArrays(1, &batch2DVao_);
        glGenBuffers(1, &batch2DVbo_);
        glBindVertexArray(batch2DVao_);
        glBindBuffer(GL_ARRAY_BUFFER, batch2DVbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(2 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(4 * sizeof(float)));
        glBindVertexArray(0);
    }
    // One upload for the whole 2D layer, then one draw per contiguous same-texture run.
    glBindVertexArray(batch2DVao_);
    glBindBuffer(GL_ARRAY_BUFFER, batch2DVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(batch2DVerts_.size() * sizeof(float)),
                 batch2DVerts_.data(), GL_DYNAMIC_DRAW);
    unsigned bound = 0;
    for (const Run2D& run : batch2DRuns_) {
        if (run.count < 3) continue;
        unsigned gid = run.tex ? glTexture(run.tex) : 0;
        if (gid != bound) {
            if (gid) { glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, gid); }
            bound = gid;
        }
        glUniform1i(u2d_.textured, gid ? 1 : 0);
        glDrawArrays(GL_TRIANGLES, run.first, run.count);
        stats_.drawCalls++;
    }
    glBindVertexArray(0);
    batch2DVerts_.clear();
    batch2DRuns_.clear();
    batch2DQuads_.clear();
}

void Renderer::drawArrays2D(const float* verts, int count, const Color& color, unsigned texId, bool textured) {
    if (software_) {
        for (int i = 0; i + 2 < count; i += 3) {
            cpuTriangle(Vec2(verts[i*4], verts[i*4+1]), Vec2(verts[(i+1)*4], verts[(i+1)*4+1]),
                        Vec2(verts[(i+2)*4], verts[(i+2)*4+1]), color);
        }
        stats_.drawCalls++;
        return;
    }
    glDisable(GL_DEPTH_TEST);
    glUseProgram(prog2D_);
    glUniform2f(u2d_.res, float(w_), float(h_));
    glUniform4f(u2d_.color, color.r, color.g, color.b, color.a);
    glUniform4f(u2d_.color2, color.r, color.g, color.b, color.a);
    glUniform1i(u2d_.gradient, 0);
    glUniform1f(u2d_.useVC, 0.0f);
    unsigned gid2 = textured ? glTexture(texId) : 0;
    glUniform1i(u2d_.textured, gid2 ? 1 : 0);
    glUniform1i(u2d_.tex, 0);
    if (gid2) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gid2);
    }
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, count * 4 * sizeof(float), verts, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glDisableVertexAttribArray(2);
    glDrawArrays(GL_TRIANGLES, 0, count);
    stats_.drawCalls++;
    glBindVertexArray(0);
}

void Renderer::drawRect2D(float x, float y, float w, float h, const Color& color) {
    if (software_) { cpuRect(x, y, w, h, color); stats_.drawCalls++; return; }
    if (batch2DOpen_) { appendQuad2D(x, y, w, h, 0, 0, 1, 1, color, 0, false, 2); return; }
    float v[24] = {x,y,0,0, x+w,y,1,0, x+w,y+h,1,1, x,y,0,0, x+w,y+h,1,1, x,y+h,0,1};
    drawArrays2D(v, 6, color, 0, false);
}
void Renderer::drawRectOutline2D(float x, float y, float w, float h, const Color& color, float t) {
    drawRect2D(x, y, w, t, color);
    drawRect2D(x, y + h - t, w, t, color);
    drawRect2D(x, y, t, h, color);
    drawRect2D(x + w - t, y, t, h, color);
}
void Renderer::drawPoly2D(const Vec2* pts, int count, const Color& color) {
    if (count < 3) return;
    // Fan triangulation (convex polygons only, which is all the minimap uses).
    if (batch2DOpen_ && !software_) {
        // Fan-triangulate the whole fan into one append (the old code submitted one draw call
        // per fan triangle). The software path stays immediate: its primitives write the
        // framebuffer directly, so deferring them would change the paint order.
        std::vector<float> fan;
        fan.reserve(size_t(count - 2) * 12);
        for (int i = 1; i + 1 < count; ++i) {
            fan.insert(fan.end(), {pts[0].x, pts[0].y, 0, 0,
                                   pts[i].x, pts[i].y, 0, 0,
                                   pts[i + 1].x, pts[i + 1].y, 0, 0});
        }
        if (appendBatch2D(fan.data(), int(fan.size() / 4), color, 0, false, 0)) return;
    }
    for (int i = 1; i + 1 < count; ++i) {
        float v[12] = {pts[0].x, pts[0].y, 0, 0,
                       pts[i].x, pts[i].y, 0, 0,
                       pts[i + 1].x, pts[i + 1].y, 0, 0};
        drawArrays2D(v, 3, color, 0, false);
    }
}

void Renderer::drawImage2D(float x, float y, float w, float h, unsigned texId, const Color& tint) {
    drawImageUV2D(x, y, w, h, texId, 0, 0, 1, 1, tint);
}
void Renderer::drawImageUV2D(float x, float y, float w, float h, unsigned texId,
                              float u0, float v0, float u1, float v1, const Color& tint) {
    if (software_) { cpuImage(x, y, w, h, texId, u0, v0, u1, v1, tint); stats_.drawCalls++; return; }
    if (batch2DOpen_) { appendQuad2D(x, y, w, h, u0, v0, u1, v1, tint, texId, true, 1); return; }
    float v[24] = {x,y,u0,v0, x+w,y,u1,v0, x+w,y+h,u1,v1,
                   x,y,u0,v0, x+w,y+h,u1,v1, x,y+h,u0,v1};
    drawArrays2D(v, 6, tint, texId, true);
}
void Renderer::drawGradient2D(float x, float y, float w, float h, const Color& top, const Color& bottom) {
    // A gradient cannot be expressed as flat per-vertex colours, so an open 2D batch is
    // flushed first and reopened after: the gradient keeps its exact place in the order.
    const bool reopen = batch2DOpen_;
    if (reopen) flushBatches2D();
    if (software_) { cpuGradient(x, y, w, h, top, bottom); stats_.drawCalls++; return; }
    glDisable(GL_DEPTH_TEST);
    glUseProgram(prog2D_);
    glUniform2f(u2d_.res, float(w_), float(h_));
    glUniform4f(u2d_.color, top.r, top.g, top.b, top.a);
    glUniform4f(u2d_.color2, bottom.r, bottom.g, bottom.b, bottom.a);
    glUniform1i(u2d_.gradient, 1);
    glUniform1f(u2d_.useVC, 0.0f);
    glUniform1i(u2d_.textured, 0);
    float v[24] = {x,y,0,0, x+w,y,1,0, x+w,y+h,1,1, x,y,0,0, x+w,y+h,1,1, x,y+h,0,1};
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(float), v, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glDisableVertexAttribArray(2);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    stats_.drawCalls++;
    glBindVertexArray(0);
    if (reopen) beginBatch2D();
}

// Horizontal gradient (left -> right): used by the loading screen's black edge fade.
void Renderer::drawGradientH2D(float x, float y, float w, float h, const Color& left, const Color& right) {
    // A gradient cannot be expressed as flat per-vertex colours, so an open 2D batch is
    // flushed first and reopened after: the gradient keeps its exact place in the order.
    const bool reopen = batch2DOpen_;
    if (reopen) flushBatches2D();
    if (software_) { cpuGradientH(x, y, w, h, left, right); stats_.drawCalls++; return; }
    glDisable(GL_DEPTH_TEST);
    glUseProgram(prog2D_);
    glUniform2f(u2d_.res, float(w_), float(h_));
    glUniform4f(u2d_.color, left.r, left.g, left.b, left.a);
    glUniform4f(u2d_.color2, right.r, right.g, right.b, right.a);
    glUniform1i(u2d_.gradient, 2);
    glUniform1f(u2d_.useVC, 0.0f);
    glUniform1i(u2d_.textured, 0);
    float v[24] = {x,y,0,0, x+w,y,1,0, x+w,y+h,1,1, x,y,0,0, x+w,y+h,1,1, x,y+h,0,1};
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(float), v, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glDisableVertexAttribArray(2);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    stats_.drawCalls++;
    glBindVertexArray(0);
    if (reopen) beginBatch2D();
}

void Renderer::cpuClear(const Color& c) {
    uint8_t r = uint8_t(c.r*255), g = uint8_t(c.g*255), b = uint8_t(c.b*255), a = uint8_t(c.a*255);
    // vertical sky gradient: slightly brighter horizon band gives depth without a skybox asset
    for (int y = 0; y < h_; ++y) {
        float t = float(y) / std::max(1, h_ - 1);
        float k = 0.86f + 0.20f * t;   // darken zenith, lift horizon
        uint8_t rr = uint8_t(std::min(255.0f, r * k)), gg = uint8_t(std::min(255.0f, g * k)), bb = uint8_t(std::min(255.0f, b * k));
        for (int x = 0; x < w_; ++x) {
            size_t i = (size_t(y) * w_ + x) * 4;
            fb_[i]=rr; fb_[i+1]=gg; fb_[i+2]=bb; fb_[i+3]=a;
        }
    }
    std::fill(zbuf_.begin(), zbuf_.end(), 1.0f);
}

void Renderer::cpuRect(float x, float y, float w, float h, const Color& c) {
    int x0 = std::max(0, int(x)), y0 = std::max(0, int(y));
    int x1 = std::min(w_, int(x+w)), y1 = std::min(h_, int(y+h));
    if (x1 <= x0 || y1 <= y0) return;
    const float a = c.a;
    if (a >= 0.999f) {
        const uint8_t r = uint8_t(clampf(c.r, 0.0f, 1.0f) * 255.0f);
        const uint8_t g = uint8_t(clampf(c.g, 0.0f, 1.0f) * 255.0f);
        const uint8_t b = uint8_t(clampf(c.b, 0.0f, 1.0f) * 255.0f);
        for (int py = y0; py < y1; ++py) {
            uint8_t* p = fb_.data() + (size_t(py) * w_ + x0) * 4;
            for (int px = x0; px < x1; ++px, p += 4) { p[0] = r; p[1] = g; p[2] = b; p[3] = 255; }
        }
        return;
    }
    const float ia = 1.0f - a, r = c.r * 255.0f * a, g = c.g * 255.0f * a, b = c.b * 255.0f * a;
    for (int py = y0; py < y1; ++py) {
        uint8_t* p = fb_.data() + (size_t(py) * w_ + x0) * 4;
        for (int px = x0; px < x1; ++px, p += 4) {
            p[0] = uint8_t(p[0] * ia + r);
            p[1] = uint8_t(p[1] * ia + g);
            p[2] = uint8_t(p[2] * ia + b);
            p[3] = 255;
        }
    }
}

void Renderer::cpuGradient(float x, float y, float w, float h, const Color& top, const Color& bot) {
    int x0 = std::max(0, int(x)), y0 = std::max(0, int(y));
    int x1 = std::min(w_, int(x+w)), y1 = std::min(h_, int(y+h));
    if (x1 <= x0 || y1 <= y0) return;
    const float invH = 1.0f / std::max(1.0f, h);
    for (int py = y0; py < y1; ++py) {
        float t = (py - y) * invH;
        uint8_t r = uint8_t(clampf(lerpf(top.r, bot.r, t), 0.0f, 1.0f) * 255.0f);
        uint8_t g = uint8_t(clampf(lerpf(top.g, bot.g, t), 0.0f, 1.0f) * 255.0f);
        uint8_t b = uint8_t(clampf(lerpf(top.b, bot.b, t), 0.0f, 1.0f) * 255.0f);
        uint8_t* p = fb_.data() + (size_t(py) * w_ + x0) * 4;
        for (int px = x0; px < x1; ++px, p += 4) { p[0] = r; p[1] = g; p[2] = b; p[3] = 255; }
    }
}

void Renderer::cpuGradientH(float x, float y, float w, float h, const Color& left, const Color& right) {
    int x0 = std::max(0, int(x)), y0 = std::max(0, int(y));
    int x1 = std::min(w_, int(x + w)), y1 = std::min(h_, int(y + h));
    if (x1 <= x0 || y1 <= y0) return;
    const float invW = 1.0f / std::max(1.0f, w);
    for (int px = x0; px < x1; ++px) {
        float t = (px - x) * invW;
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        float a = clampf(lerpf(left.a, right.a, t), 0.0f, 1.0f);
        float cr = lerpf(left.r, right.r, t), cg = lerpf(left.g, right.g, t), cb = lerpf(left.b, right.b, t);
        if (a >= 0.999f) {
            uint8_t r8 = uint8_t(clampf(cr, 0, 1) * 255.0f), g8 = uint8_t(clampf(cg, 0, 1) * 255.0f),
                    b8 = uint8_t(clampf(cb, 0, 1) * 255.0f);
            for (int py = y0; py < y1; ++py) {
                uint8_t* p = fb_.data() + (size_t(py) * w_ + px) * 4;
                p[0] = r8; p[1] = g8; p[2] = b8; p[3] = 255;
            }
        } else if (a > 0.001f) {
            float ia = 1.0f - a, sr = cr * 255.0f * a, sg = cg * 255.0f * a, sb = cb * 255.0f * a;
            for (int py = y0; py < y1; ++py) {
                uint8_t* p = fb_.data() + (size_t(py) * w_ + px) * 4;
                p[0] = uint8_t(sr + p[0] * ia);
                p[1] = uint8_t(sg + p[1] * ia);
                p[2] = uint8_t(sb + p[2] * ia);
                p[3] = 255;
            }
        }
    }
}

unsigned Renderer::registerRawGLTexture(unsigned glId) {
    unsigned id = nextRawId_++;
    rawGL_[id] = glId;
    return id;
}

unsigned Renderer::glTexture(unsigned texId) const {
    if (!texId) return 0;
    if (texId >= 0x90000000u) {
        auto it = rawGL_.find(texId);
        return it == rawGL_.end() ? 0 : it->second;
    }
    if (texId >= 0x80000000u) return 0;   // CPU-only surface, never uploaded to the driver
    if (g_textureManager) {
        const Texture* t = g_textureManager->info(texId);
        return t ? t->glId : 0;
    }
    return texId;
}

unsigned Renderer::registerSoftSurface(int w, int h, const uint8_t* rgba, bool alphaMask) {
    if (w <= 0 || h <= 0 || !rgba) return 0;
    SoftSurface s; s.w = w; s.h = h; s.alphaMask = alphaMask;
    s.px.assign(rgba, rgba + size_t(w) * h * 4);
    unsigned id = nextSoftId_++;
    softSurfaces_[id] = std::move(s);
    return id;
}

void Renderer::cpuImage(float x, float y, float w, float h, unsigned texId,
                        float u0, float v0, float u1, float v1, const Color& tint) {
    int x0 = std::max(0, int(x)), y0 = std::max(0, int(y));
    int x1 = std::min(w_, int(x+w)), y1 = std::min(h_, int(y+h));
    if (x1 <= x0 || y1 <= y0) return;

    // Resolve pixels either from the software surface table (fonts / dev PNGs) or the texture manager.
    const uint8_t* pix = nullptr; int tw = 0, th = 0; bool mask = false;
    auto sit = softSurfaces_.find(texId);
    if (sit != softSurfaces_.end()) {
        pix = sit->second.px.data(); tw = sit->second.w; th = sit->second.h; mask = sit->second.alphaMask;
    } else if (g_textureManager) {
        const Texture* t = g_textureManager->info(texId);
        if (t && !t->pixels.empty()) { pix = t->pixels.data(); tw = t->width; th = t->height; }
    }
    if (!pix) { cpuRect(x, y, w, h, tint); return; }

    const float invW = 1.0f / std::max(1.0f, w), invH = 1.0f / std::max(1.0f, h);
    const float du = (u1 - u0) * invW, dv = (v1 - v0) * invH;
    const float tR = tint.r, tG = tint.g, tB = tint.b, tA = tint.a;
    const bool opaque = (tA >= 0.999f) && !mask;
    // The source coordinate advances by a constant step per pixel, so it is kept as a
    // 16.16 fixed-point value: tx = (fx >> 16) costs no multiply (the old code did
    // int(fu * tw) per pixel, which dominated full-screen menu blits).
    const float sx = du * float(tw) * 65536.0f, sy = dv * float(th) * 65536.0f;
    const int n = x1 - x0;
    for (int py = y0; py < y1; ++py) {
        float fv = v0 + dv * (py - y);
        int ty = int(fv * th); if (ty < 0) ty = 0; else if (ty >= th) ty = th - 1;
        const uint8_t* trow = pix + size_t(ty) * tw * 4;
        float fu = u0 + du * (x0 - x);
        // 16.16 fixed point only when it fits: a full-screen 1:1 blit steps by tw*65536,
        // which would overflow the 32-bit accumulator for any texture wider than 32767 px
        // (and for 2048-wide atlases with large u spans). Fall back to float stepping then.
        const float fend = fu * float(tw) + sx * float(std::max(0, n - 1)) * (1.0f / 65536.0f);
        const bool useFixed = std::abs(sx) < 1.0e6f && std::abs(fu * float(tw)) < 1.0e6f &&
                              std::abs(fend) < 1.0e6f;
        float fu2 = fu;
        int32_t fxi = 0, fstep = 0;
        if (useFixed) {
            fxi = int32_t(fu * float(tw) * 65536.0f);
            fstep = int32_t(sx);
        }
        uint8_t* p = fb_.data() + (size_t(py) * w_ + x0) * 4;
        auto stepX = [&](int i) -> int {
            int tx;
            if (useFixed) tx = fxi >> 16;
            else { tx = int(fu2 * tw); fu2 += du; }
            if (tx < 0) tx = 0; else if (tx >= tw) tx = tw - 1;
            return tx;
        };
        if (opaque) {
            for (int i = 0; i < n; ++i, p += 4, fxi += fstep) {
                const uint8_t* s = trow + stepX(i) * 4;
                p[0] = uint8_t(s[0] * tR);
                p[1] = uint8_t(s[1] * tG);
                p[2] = uint8_t(s[2] * tB);
                p[3] = 255;
            }
        } else {
            for (int i = 0; i < n; ++i, p += 4, fxi += fstep) {
                const uint8_t* s = trow + stepX(i) * 4;
                float sa = s[3] * (1.0f / 255.0f);
                float sr = s[0], sg = s[1], sb = s[2];
                if (mask) { sr = sg = sb = 255.0f; }
                float a = sa * tA;
                float ia = 1.0f - a;
                float r = p[0] * ia + sr * tR * a;
                float g = p[1] * ia + sg * tG * a;
                float b = p[2] * ia + sb * tB * a;
                p[0] = uint8_t(r < 0 ? 0 : (r > 255 ? 255 : r));
                p[1] = uint8_t(g < 0 ? 0 : (g > 255 ? 255 : g));
                p[2] = uint8_t(b < 0 ? 0 : (b > 255 ? 255 : b));
                p[3] = 255;
            }
        }
        (void)sy;
    }
}

void Renderer::bindSurface(SoftTri& t, unsigned texId) const {
    if (!texId) return;
    auto sit = softSurfaces_.find(texId);
    if (sit != softSurfaces_.end()) {
        t.pix = sit->second.px.data(); t.tw = sit->second.w; t.th = sit->second.h;
        t.mask = sit->second.alphaMask;
    } else if (g_textureManager) {
        const Texture* tx = g_textureManager->info(texId);
        if (tx && !tx->pixels.empty()) {
            t.pix = tx->pixels.data(); t.tw = tx->width; t.th = tx->height;
            t.hasAlpha = tx->hasAlpha;
        }
    }
}

void Renderer::queueTriangle3D(const SoftVert& a, const SoftVert& b, const SoftVert& c,
                               unsigned texId, const Color& tint) {
    // Cheap early-outs so degenerate / off-screen triangles never enter the queue.
    const float minx = std::min({a.screen.x, b.screen.x, c.screen.x});
    const float maxx = std::max({a.screen.x, b.screen.x, c.screen.x});
    if (maxx < 0.0f || minx > float(w_)) return;
    const float miny = std::min({a.screen.y, b.screen.y, c.screen.y});
    const float maxy = std::max({a.screen.y, b.screen.y, c.screen.y});
    if (maxy < 0.0f || miny > float(h_)) return;
    const float denom = (b.screen.y - c.screen.y) * (a.screen.x - c.screen.x)
                      + (c.screen.x - b.screen.x) * (a.screen.y - c.screen.y);
    if (std::abs(denom) < 1e-9f) return;

    SoftTri t;
    t.v[0] = a; t.v[1] = b; t.v[2] = c;
    t.pass = pass_;
    t.wire = wireframe_;
    t.tint = Color(tint.r * a.col.x, tint.g * a.col.y, tint.b * a.col.z, tint.a);
    t.shadow = shadowPass_;
    if (shadowPass_) {
        t.v[0].light = t.v[1].light = t.v[2].light = 1.0f;
        tris_.push_back(t); return;
    }
    bindSurface(t, texId);
    const float tA = tint.a;
    t.opaque = (tA >= 0.999f) && !t.mask && (!t.pix || !t.hasAlpha);
    // A fully transparent non-textured triangle contributes nothing.
    if (!t.pix && tA <= 0.004f) return;
    tris_.push_back(t);
}

// Sub-pixel edge tolerance: the barycentric weights are stepped incrementally along a
// span (w0 += dW0dx ...), and float drift makes edge-sharing pixels fail both triangles'
// "w >= 0" test, leaving 1-px crack lines through thin geometry (the view-model forearms
// showed rows of dark dashes where background leaked through the sleeve). Accepting a
// tiny negative weight closes the cracks; overlapping pixels are resolved by the depth
// test that already guards every write.


void Renderer::rasterizeTri(const SoftTri& t, int yFrom, int yTo) {
    const SoftVert& a = t.v[0];
    const SoftVert& b = t.v[1];
    const SoftVert& c = t.v[2];
    const float minx = std::max(0.0f, std::min({a.screen.x, b.screen.x, c.screen.x}));
    const float maxx = std::min(float(w_ - 1), std::max({a.screen.x, b.screen.x, c.screen.x}));
    const float miny = std::max(float(yFrom), std::min({a.screen.y, b.screen.y, c.screen.y}));
    const float maxy = std::min(float(yTo < 0 ? (h_ - 1) : (yTo - 1)),
                                std::max({a.screen.y, b.screen.y, c.screen.y}));
    if (maxx < minx || maxy < miny) return;
    if (t.wire) {
        // r_wireframe: draw the triangle's three edges as bright lines instead of filling it.
        auto line = [&](const SoftVert& p, const SoftVert& q) {
            float dx = q.screen.x - p.screen.x, dy = q.screen.y - p.screen.y;
            int steps = int(std::min(4096.0f, std::max(std::abs(dx), std::abs(dy))));
            if (steps < 1) return;
            for (int i = 0; i <= steps; ++i) {
                float tt = float(i) / float(steps);
                int x = int(p.screen.x + dx * tt), y = int(p.screen.y + dy * tt);
                if (x < 0 || y < 0 || x >= w_ || y >= h_) continue;
                if (y < yFrom || (yTo >= 0 && y >= yTo)) continue;
                size_t zi = size_t(y) * w_ + x;
                float z = p.screen.z + (q.screen.z - p.screen.z) * tt;
                if (z < 0.0f || z > 1.0f || z >= zbuf_[zi]) continue;
                uint8_t* d = fb_.data() + zi * 4;
                d[0] = 120; d[1] = 255; d[2] = 140; d[3] = 255;
            }
        };
        line(a, b); line(b, c); line(c, a);
        return;
    }
    const float denom = (b.screen.y - c.screen.y) * (a.screen.x - c.screen.x)
                      + (c.screen.x - b.screen.x) * (a.screen.y - c.screen.y);
    if (std::abs(denom) < 1e-9f) return;

    const float invDenom = 1.0f / denom;
    const float A0 = (b.screen.y - c.screen.y) * invDenom, B0 = (c.screen.x - b.screen.x) * invDenom;
    const float A1 = (c.screen.y - a.screen.y) * invDenom, B1 = (a.screen.x - c.screen.x) * invDenom;
    const float cx = c.screen.x, cy = c.screen.y;
    // Snap the starting scanline to the band start so each band evaluates its own rows.
    const int yStart = int(miny);
    const int yEnd = int(maxy);
    if (yStart > yEnd) return;
    const float x0 = float(int(minx)) + 0.5f;
    const float y0 = float(yStart) + 0.5f;
    float w0row = A0 * (x0 - cx) + B0 * (y0 - cy);
    float w1row = A1 * (x0 - cx) + B1 * (y0 - cy);

    const float zA = a.screen.z, zB = b.screen.z, zC = c.screen.z;
    const float dW0dx = A0, dW0dy = B0, dW1dx = A1, dW1dy = B1;
    const float dZdx = (zA - zC) * dW0dx + (zB - zC) * dW1dx;
    const float dZdy = (zA - zC) * dW0dy + (zB - zC) * dW1dy;
    const float iwA = a.iw, iwB = b.iw, iwC = c.iw;
    const float dIwdx = (iwA - iwC) * dW0dx + (iwB - iwC) * dW1dx;
    const float dIwdy = (iwA - iwC) * dW0dy + (iwB - iwC) * dW1dy;
    const float lA = a.light, lB = b.light, lC = c.light;
    const float dLdx = (lA - lC) * dW0dx + (lB - lC) * dW1dx;
    const float dLdy = (lA - lC) * dW0dy + (lB - lC) * dW1dy;
    // Shadow pass: the darkness factor comes from the per-vertex colour (see flushShadowBatch)
    // and MUST be interpolated, not taken from v[0], otherwise every ground shadow stays a
    // flat slab with a hard edge (the old `tint` was constant per triangle).
    const float sA = a.col.x, sB = b.col.x, sC = c.col.x;
    const float dSdx = (sA - sC) * dW0dx + (sB - sC) * dW1dx;
    const float dSdy = (sA - sC) * dW0dy + (sB - sC) * dW1dy;
    const float uA = a.uv.x * a.iw, uB = b.uv.x * b.iw, uC = c.uv.x * c.iw;
    const float vA = a.uv.y * a.iw, vB = b.uv.y * b.iw, vC = c.uv.y * c.iw;
    const float dUdx = (uA - uC) * dW0dx + (uB - uC) * dW1dx;
    const float dUdy = (uA - uC) * dW0dy + (uB - uC) * dW1dy;
    const float dVdx = (vA - vC) * dW0dx + (vB - vC) * dW1dx;
    const float dVdy = (vA - vC) * dW0dy + (vB - vC) * dW1dy;

    float zrow = zA * w0row + zB * w1row + zC * (1.0f - w0row - w1row);
    float iwrow = iwA * w0row + iwB * w1row + iwC * (1.0f - w0row - w1row);
    float lrow = lA * w0row + lB * w1row + lC * (1.0f - w0row - w1row);
    float srow = sA * w0row + sB * w1row + sC * (1.0f - w0row - w1row);
    float urow = uA * w0row + uB * w1row + uC * (1.0f - w0row - w1row);
    float vrow = vA * w0row + vB * w1row + vC * (1.0f - w0row - w1row);

    const uint8_t* pix = t.pix;
    const int tw = t.tw, th = t.th;
    const bool mask = t.mask;
    const bool opaque = t.opaque;
    const float invFogSpan = 1.0f / (fogEnd_ - fogStart_);
    const float fogR = fogColor_.r * 255.0f, fogG = fogColor_.g * 255.0f, fogB = fogColor_.b * 255.0f;
    const bool fogOn = fogEnabled_;                 // mat_fog
    const bool relief = bumpMap_;                   // mat_bumpmap
    const float tR = t.tint.r, tG = t.tint.g, tB = t.tint.b, tA = t.tint.a;
    const int bxl = int(minx), bxr = int(maxx);

    const bool wideTri = (bxr - bxl) > 6;
    for (int y = yStart; y <= yEnd; ++y) {
        int xl = bxl, xr = bxr;
        if (wideTri) {
            // Analytic x-span in double precision (see history: float slopes lose accuracy
            // for triangles clipped against the near plane).
            const double px0 = double(bxl) + 0.5;
            const double w0r = w0row, w1r = w1row;
            const double dx0 = double(dW0dx), dx1 = double(dW1dx);
            // Pixel centres sit at xi + 0.5: an edge with weight v(x) = v0 + d*(q - px0)
            // is non-negative for q >= x (d > 0) / q <= x (d < 0), i.e. xi >= x - 0.5.
            // Using ceil(x)/floor(x) here skipped the boundary pixel on the left edge, so
            // adjacent triangles both dropped it and the frame got 1-px crack columns
            // through thin view-model geometry. Both sides are widened to be safe; the
            // per-pixel weight test below is the actual gate.
            auto clip = [&](double v, double d) {
                if (std::abs(d) < 1e-14) { if (v < 0.0) { xl = bxr + 1; } return; }
                double x = px0 - v / d;
                if (d > 0) { double cc = std::ceil(x - 0.5) - 1.0; if (cc > xl) xl = (cc > double(bxr)) ? bxr + 1 : int(cc); }
                else       { double ff = std::floor(x - 0.5) + 1.0; if (ff < xr) xr = (ff < double(bxl)) ? bxl - 1 : int(ff); }
            };
            clip(w1r, dx1);
            clip(w0r, dx0);
            clip(1.0 - w0r - w1r, -(dx0 + dx1));
            if (std::isnan(w0r) || std::isnan(w1r) || std::isnan(dx0) || std::isnan(dx1)) { xl = bxl; xr = bxr; }
        }
        if (xl <= xr) {
            const int span = xl - int(minx);
            float w0 = w0row + dW0dx * span, w1 = w1row + dW1dx * span;
            float z = zrow + dZdx * span, iw = iwrow + dIwdx * span, light = lrow + dLdx * span;
            float uu = urow + dUdx * span, vv = vrow + dVdx * span;
            float sh = srow + dSdx * span;
            size_t zi = size_t(y) * w_ + xl;
            uint8_t* dst = fb_.data() + zi * 4;
            if (t.shadow) {
                // Ground shadow: multiply what is already on screen by the interpolated
                // darkness (per-vertex colour), keep the depth buffer untouched.  The old
                // code used the flat tint of the triangle, so a shadow could only ever be a
                // uniform slab with a hard rectangular edge; the vertex gradient gives a
                // real penumbra without a shadow map or an FBO.
                for (int x = xl; x <= xr; ++x, zi++, dst += 4) {
                    float w2 = 1.0f - w0 - w1;
                    if (w0 >= -kEdgeEps && w1 >= -kEdgeEps && w2 >= -kEdgeEps && z >= 0.0f && z <= 1.0f && z < zbuf_[zi]) {
                        const float dk = sh < 0.0f ? 0.0f : (sh > 1.0f ? 1.0f : sh);
                        dst[0] = uint8_t(dst[0] * dk);
                        dst[1] = uint8_t(dst[1] * dk);
                        dst[2] = uint8_t(dst[2] * dk);
                    }
                    w0 += dW0dx; w1 += dW1dx;
                    z += dZdx; iw += dIwdx; light += dLdx; uu += dUdx; vv += dVdx;
                    sh += dSdx;
                }
            } else if (opaque) {
                // Fast path: no blending, no alpha fetch, straight opaque store.
                // The z-range check is folded into the depth test and the per-pixel state is
                // kept in locals (the old loop re-checked z >= 0 && z <= 1 and wrote through
                // zbuf_[zi] twice per pixel).
                const bool card = t.twoSided && pix;
                const float cardLight = (0.30f + 0.21f * 0.25f + 0.28f * 0.5f + 0.42f * 0.72f) * lightScale_;
                for (int x = xl; x <= xr; ++x, zi++, dst += 4) {
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 >= -kEdgeEps && w1 >= -kEdgeEps && w2 >= -kEdgeEps && z >= 0.0f && z <= 1.0f && z < zbuf_[zi]) {
                        float sr = 255.0f, sg = 255.0f, sb = 255.0f;
                        const float invIw = 1.0f / iw;
                        if (pix) {
                            float u = uu * invIw, v = vv * invIw;
                            float fu = u - float(int(u)); if (fu < 0.0f) fu += 1.0f;
                            float fv = v - float(int(v)); if (fv < 0.0f) fv += 1.0f;
                            int tx = int(fu * tw); if (tx >= tw) tx = tw - 1;
                            int ty = int(fv * th); if (ty >= th) ty = th - 1;
                            if (picmipMask_) { tx &= ~picmipMask_; ty &= ~picmipMask_; }   // mat_picmip
                            const uint8_t* s = pix + (size_t(ty) * tw + tx) * 4;
                            if (card && s[3] < 115) {
                                // Foliage card: cut out the transparent texels (same rule as
                                // the GL shader's discard).
                                w0 += dW0dx; w1 += dW1dx;
                                z += dZdx; iw += dIwdx; light += dLdx; uu += dUdx; vv += dVdx;
                                continue;
                            }
                            sr = s[0]; sg = s[1]; sb = s[2];
                        }
                        const float lightO = card ? cardLight : light;
                        float fr = sr * tR * lightO, fg = sg * tG * lightO, fb = sb * tB * lightO;
                        // Fog from the linear eye depth (1/iw): one multiply-add instead of a
                        // divide plus two clamps in the common (closer than fogStart) case.
                        const float viewDist = ivIw(1.0f, iw);
                        float fogT = fogOn ? (viewDist - fogStart_) * invFogSpan : 0.0f;
                        if (fogT > 0.001f) {
                            if (fogT > 1.0f) fogT = 1.0f;
                            fr += (fogR - fr) * fogT;
                            fg += (fogG - fg) * fogT;
                            fb += (fogB - fb) * fogT;
                        }
                        zbuf_[zi] = z;
                        // Gamma lift matching the GL shader (mid tones open up).
                        fr = gammaLift(fr);
                        fg = gammaLift(fg);
                        fb = gammaLift(fb);
                        dst[0] = uint8_t(fr < 0 ? 0 : (fr > 255 ? 255 : fr));
                        dst[1] = uint8_t(fg < 0 ? 0 : (fg > 255 ? 255 : fg));
                        dst[2] = uint8_t(fb < 0 ? 0 : (fb > 255 ? 255 : fb));
                        dst[3] = 255;
                    }
                    w0 += dW0dx; w1 += dW1dx;
                    z += dZdx; iw += dIwdx; light += dLdx; uu += dUdx; vv += dVdx;
                }
            } else {
                // Alpha-blended surface. The texture is sampled once per pixel (the old code
                // sampled it twice — once for the shade, once for the bump gradient — and
                // redid the division and the two int() wraps for both samples).
                const bool card = t.twoSided;
                const float cardLight = (0.30f + 0.21f * 0.25f + 0.28f * 0.5f + 0.42f * 0.72f) * lightScale_;
                for (int x = xl; x <= xr; ++x, zi++, dst += 4) {
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 >= -kEdgeEps && w1 >= -kEdgeEps && w2 >= -kEdgeEps && z >= 0.0f && z <= 1.0f && z < zbuf_[zi]) {
                        // NOTE: the depth write moved below the alpha fetch.  It used to
                        // happen here unconditionally AND the fully transparent texel wrote
                        // zbuf_[zi] = 1.0f, i.e. a radial decal sprite (alpha 0 around the
                        // hole) erased the depth of the wall it was lying on: everything
                        // submitted later punched through the surface around every decal.
                        float sr = 255.0f, sg = 255.0f, sb = 255.0f, sa = 1.0f;
                        float bump = 0.0f;
                        if (pix) {
                            const float invIw = 1.0f / iw;
                            float u = uu * invIw, v = vv * invIw;
                            float fu = u - float(int(u)); if (fu < 0.0f) fu += 1.0f;
                            float fv = v - float(int(v)); if (fv < 0.0f) fv += 1.0f;
                            int tx = int(fu * tw); if (tx >= tw) tx = tw - 1;
                            int ty = int(fv * th); if (ty >= th) ty = th - 1;
                            if (picmipMask_) { tx &= ~picmipMask_; ty &= ~picmipMask_; }   // mat_picmip
                            const uint8_t* s = pix + (size_t(ty) * tw + tx) * 4;
                            sr = s[0]; sg = s[1]; sb = s[2]; sa = s[3] * (1.0f / 255.0f);
                            if (mask) { sr = sg = sb = 255.0f; }
                            // Light-space relief: brightness gradient toward the key light.
                            // Foliage cards are flat billboards — a bevel there only added a
                            // second texture fetch per leaf pixel for no visual gain.
                            if (!card && !mask && relief) {
                                int tx2 = tx + 1; if (tx2 >= tw) tx2 = 0;
                                int ty2 = ty + 1; if (ty2 >= th) ty2 = 0;
                                const uint8_t* s2 = pix + (size_t(ty2) * tw + tx2) * 4;
                                float g0 = (sr * 0.299f + sg * 0.587f + sb * 0.114f);
                                float g1 = (s2[0] * 0.299f + s2[1] * 0.587f + s2[2] * 0.114f);
                                bump = (g0 - g1) * (2.6f / 255.0f);
                            }
                        }
                        const float al = sa * tA;
                        if (al <= 0.004f) {
                            // Fully transparent texel: draw nothing and touch nothing.
                        }
                        else {
                            if (!t.additive) zbuf_[zi] = z;
                            const float viewDist = ivIw(1.0f, iw);
                            float fogT = fogOn ? (viewDist - fogStart_) * invFogSpan : 0.0f;
                            if (fogT > 1.0f) fogT = 1.0f;
                            const float lightB = card ? cardLight : light * (1.0f + bump * 0.42f);
                            float fr = sr * tR * lightB, fg = sg * tG * lightB, fb = sb * tB * lightB;
                            // Gamma lift matching the GL shader (mid tones open up).
                            fr = gammaLift(fr);
                            fg = gammaLift(fg);
                            fb = gammaLift(fb);
                            if (fogT > 0.001f) {
                                if (fogT < 0.0f) fogT = 0.0f;
                                fr += (fogR - fr) * fogT;
                                fg += (fogG - fg) * fogT;
                                fb += (fogB - fb) * fogT;
                            }
                            if (t.additive) {
                                // Additive: hot effects (fire, sparks, muzzle flash) brighten
                                // whatever is behind them instead of covering it.
                                dst[0] = uint8_t(std::min(255.0f, dst[0] + fr * al));
                                dst[1] = uint8_t(std::min(255.0f, dst[1] + fg * al));
                                dst[2] = uint8_t(std::min(255.0f, dst[2] + fb * al));
                            } else if (al >= 0.996f) {
                                dst[0] = uint8_t(fr < 0 ? 0 : (fr > 255 ? 255 : fr));
                                dst[1] = uint8_t(fg < 0 ? 0 : (fg > 255 ? 255 : fg));
                                dst[2] = uint8_t(fb < 0 ? 0 : (fb > 255 ? 255 : fb));
                            } else {
                                float inv = 1.0f - al;
                                float r = dst[0] * inv + fr * al;
                                float g = dst[1] * inv + fg * al;
                                float b = dst[2] * inv + fb * al;
                                dst[0] = uint8_t(r < 0 ? 0 : (r > 255 ? 255 : r));
                                dst[1] = uint8_t(g < 0 ? 0 : (g > 255 ? 255 : g));
                                dst[2] = uint8_t(b < 0 ? 0 : (b > 255 ? 255 : b));
                            }
                            dst[3] = 255;
                        }
                    }
                    w0 += dW0dx; w1 += dW1dx;
                    z += dZdx; iw += dIwdx; light += dLdx; uu += dUdx; vv += dVdx;
                }
            }
        }
        w0row += dW0dy; w1row += dW1dy;
        zrow += dZdy; iwrow += dIwdy; lrow += dLdy; urow += dUdy; vrow += dVdy;
        srow += dSdy;
    }
}

// ---------------------------------------------------------------------------------------
// Persistent band workers
// ---------------------------------------------------------------------------------------
void Renderer::BandPool::start(int n) {
    if (n == threads) return;
    shutdown();
    threads = std::max(0, std::min(n, 32));
    workers.reserve(size_t(threads));
    for (int i = 0; i < threads; ++i) {
        workers.emplace_back([this]() {
            unsigned long seen = 0;
            for (;;) {
                {
                    std::unique_lock<std::mutex> lk(m);
                    cv.wait(lk, [&]() { return stop || generation != seen; });
                    if (stop) return;
                    seen = generation;
                }
                int b = next.fetch_add(1);
                while (b < bands) {
                    int y0 = b * bandHeight, y1 = std::min(rows, y0 + bandHeight);
                    if (y0 < y1) job(y0, y1);
                    b = next.fetch_add(1);
                }
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (--active == 0) done.notify_all();
                }
            }
        });
    }
}
void Renderer::BandPool::run(int bandCount, std::function<void(int, int)> fn) {
    job = std::move(fn);
    bands = bandCount;
    next.store(0);
    {
        std::lock_guard<std::mutex> lk(m);
        active = threads;
        ++generation;
    }
    // Wake the workers BEFORE taking bands on the calling thread: if the calling thread
    // drained the queue first, the whole pass would silently run single-threaded.
    cv.notify_all();
    int b = next.fetch_add(1);
    while (b < bands) {
        int y0 = b * bandHeight, y1 = std::min(rows, y0 + bandHeight);
        if (y0 < y1) job(y0, y1);
        b = next.fetch_add(1);
    }
    std::unique_lock<std::mutex> lk(m);
    done.wait(lk, [&]() { return active == 0; });
}
void Renderer::BandPool::shutdown() {
    if (workers.empty()) return;
    {
        std::lock_guard<std::mutex> lk(m);
        stop = true;
    }
    cv.notify_all();
    for (auto& th : workers) if (th.joinable()) th.join();
    workers.clear();
    threads = 0;
    stop = false;
}

// Runs `fn(y0, y1)` over `bandCount` horizontal bands using the worker pool (plus the
// calling thread). Falls back to one inline call for the whole height when there is
// nothing to gain (single core, tiny frame, one band).
void Renderer::parallelRows(int bandCount, const std::function<void(int, int)>& fn) {
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;
    int threads = int(std::min<unsigned>(hw, 8u));
    if (threads <= 1 || h_ < 64 || bandCount <= 1) { fn(0, h_); return; }
    bandPool_.rows = h_;
    bandPool_.bandHeight = (h_ + bandCount - 1) / bandCount;
    bandPool_.start(threads - 1);
    bandPool_.run(bandCount, fn);
}

void Renderer::flushTriangles() {
    if (tris_.empty()) return;
    if (zbuf_.size() != size_t(w_) * h_) zbuf_.assign(size_t(w_) * h_, 1.0f);
    // Band-parallel rasterisation: rows of the frame are split into horizontal bands and
    // processed by worker threads that share the triangle list read-only and write disjoint
    // framebuffer rows. Band order is preserved per pixel, so the output is bit-identical
    // to the single-threaded path.
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;
    int threads = int(std::min<unsigned>(hw, 8u));
    if (threads <= 1 || h_ < 64 || tris_.size() < 24) {
        for (const auto& t : tris_) if (t.pass == pass_) rasterizeTri(t, 0, -1);
        tris_.erase(std::remove_if(tris_.begin(), tris_.end(), [&](const SoftTri& t) { return t.pass == pass_; }), tris_.end());
        return;
    }
    const int bands = threads * 2;              // more bands than threads -> better load balance
    parallelRows(bands, [&](int y0, int y1) {
        for (const auto& t : tris_) if (t.pass == pass_) rasterizeTri(t, y0, y1);
    });
    tris_.clear();
}

void Renderer::cpuTriangle(const Vec2& a, const Vec2& b, const Vec2& c, const Color& col) {
    float minx = std::max(0.0f, std::min({a.x,b.x,c.x}));
    float maxx = std::min(float(w_-1), std::max({a.x,b.x,c.x}));
    float miny = std::max(0.0f, std::min({a.y,b.y,c.y}));
    float maxy = std::min(float(h_-1), std::max({a.y,b.y,c.y}));
    auto edge = [](const Vec2& p, const Vec2& q, float x, float y) { return (x - p.x)*(q.y - p.y) - (y - p.y)*(q.x - p.x); };
    float area = edge(a,b,c.x,c.y);
    if (std::abs(area) < 1e-5f) return;
    for (int y = int(miny); y <= int(maxy); ++y) for (int x = int(minx); x <= int(maxx); ++x) {
        float px = x + 0.5f, py = y + 0.5f;
        float e0 = edge(a,b,px,py), e1 = edge(b,c,px,py), e2 = edge(c,a,px,py);
        if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)) {
            size_t i = (size_t(y)*w_ + x)*4;
            float al = col.a;
            fb_[i]   = uint8_t(fb_[i]*(1-al) + col.r*255*al);
            fb_[i+1] = uint8_t(fb_[i+1]*(1-al) + col.g*255*al);
            fb_[i+2] = uint8_t(fb_[i+2]*(1-al) + col.b*255*al);
            fb_[i+3] = 255;
        }
    }
}

void Renderer::setFogEnabled(bool on) {
    fogEnabled_ = on;
    if (prog3D_) {
        glUseProgram(prog3D_);
        glUniform1f(u3d_.fogOn, on ? 1.0f : 0.0f);
    }
}

void Renderer::setBumpMap(bool on) {
    bumpMap_ = on;
    if (prog3D_) {
        glUseProgram(prog3D_);
        glUniform1f(u3d_.bumpMap, on ? 1.0f : 0.0f);
    }
}

void Renderer::setPicmip(int level) {
    picmip_ = std::max(0, std::min(3, level));
    picmipMask_ = (1 << picmip_) - 1;
}

void Renderer::setFullbright(bool on) {
    fullbright_ = on;
    lightScale_ = on ? 1.0f : rawLightScale_;
}

void Renderer::setNightVision(bool on) { nightVision_ = on; }
void Renderer::setDamageFlash(float a) { damageFlash_ = a; }
void Renderer::setVignette(float a) { vignette_ = a; }
void Renderer::setBlur(bool on) { blur_ = on; }
void Renderer::setFog(const Color& color, float start, float end) {
    fogColor_ = color; fogStart_ = start; fogEnd_ = std::max(end, start + 0.01f);
    if (prog3D_) {
        glUseProgram(prog3D_);
        glUniform3f(u3d_.fogColor, color.r, color.g, color.b);
        glUniform2f(u3d_.fogRange, start, end);
    }
}

bool Renderer::screenshot(const std::string& path) const {
    if (software_) return stbi_write_png(path.c_str(), w_, h_, 4, fb_.data(), w_ * 4) != 0;
    std::vector<uint8_t> top(size_t(w_) * h_ * 4);
    glReadPixels(0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, top.data());
    std::vector<uint8_t> flip(size_t(w_) * h_ * 4);
    for (int y = 0; y < h_; ++y)
        std::memcpy(flip.data() + size_t(y) * w_ * 4, top.data() + size_t(h_ - 1 - y) * w_ * 4, size_t(w_) * 4);
    int ok = stbi_write_png(path.c_str(), w_, h_, 4, flip.data(), w_ * 4);
    return ok != 0;
}

} // namespace enc
