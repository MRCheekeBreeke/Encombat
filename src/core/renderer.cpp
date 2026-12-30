#include "renderer.hpp"
#include "log.hpp"
#include "texture.hpp"
#include "globals.hpp"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <cstring>
#if defined(_WIN32)
  #include <windows.h>
  #include <GL/gl.h>
#else
  #include <GL/gl.h>
#endif

namespace enc {

Mat4 Camera::view() const {
    Mat4 m = glm::identity<Mat4>();
    m = glm::rotate(m, -yaw, Vec3(0, 1, 0));
    m = glm::rotate(m, -pitch, Vec3(1, 0, 0));
    m = glm::translate(m, -pos);
    return m;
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
uniform mat4 uModel, uView, uProj;
uniform vec4 uTint;
out vec2 vUV; out vec3 vNorm; out vec4 vTint; out vec3 vWorldPos;
void main(){
  vUV=aUV; vNorm=normalize(mat3(uModel)*aNorm); vTint=uTint;
  vec4 wp = uModel * vec4(aPos,1.0);
  vWorldPos = wp.xyz;
  gl_Position=uProj*uView*wp;
})";
static const char* FS3D = R"(
#version 330 core
in vec2 vUV; in vec3 vNorm; in vec4 vTint;
uniform sampler2D uTex; uniform bool uTextured;
uniform vec3 uLightDir; uniform vec3 uLightColor; uniform vec3 uCamPos;
uniform vec3 uFogColor; uniform vec2 uFogRange;
out vec4 frag;
void main(){
  vec4 c = uTextured ? texture(uTex, vUV) : vec4(1.0);
  vec3 n = normalize(vNorm);
  float diff = max(dot(n, normalize(uLightDir)), 0.0);
  float hemi = 0.5 + 0.5*n.y;
  vec3 col = c.rgb * vTint.rgb * (0.34 + 0.50*diff + 0.22*hemi) * uLightColor;
  // fresnel rim based on the actual fragment-to-camera direction
  vec3 viewDir = normalize(uCamPos - vWorldPos);
  float fres = pow(1.0 - max(dot(n, viewDir), 0.0), 3.0);
  col += fres * 0.08 * vTint.rgb;
  float fogT = clamp((length(uCamPos - vWorldPos) - uFogRange.x) / max(0.001, uFogRange.y - uFogRange.x), 0.0, 1.0);
  col = mix(col, uFogColor, fogT);
  frag = vec4(col, c.a * vTint.a);
})";
static const char* VS2D = R"(
#version 330 core
layout(location=0) in vec2 aPos;
layout(location=1) in vec2 aUV;
uniform vec2 uRes;
out vec2 vUV;
void main(){
  vUV=aUV;
  vec2 ndc = (aPos / uRes) * 2.0 - 1.0;
  gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
})";
static const char* FS2D = R"(
#version 330 core
in vec2 vUV;
uniform sampler2D uTex; uniform bool uTextured;
uniform vec4 uColor; uniform vec4 uColor2; uniform bool uGradient;
out vec4 frag;
void main(){
  vec4 c = uTextured ? texture(uTex, vUV) : vec4(1.0);
  vec4 col = uGradient ? mix(uColor, uColor2, vUV.y) : uColor;
  frag = vec4(c.rgb * col.rgb, c.a * col.a);
})";

static unsigned compileShader(int type, const char* src) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    int ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[1024]; glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
        LOGE(std::string("shader compile: ") + buf);
    }
    return s;
}
static unsigned makeProgram(const char* vs, const char* fs) {
    unsigned v = compileShader(GL_VERTEX_SHADER, vs);
    unsigned f = compileShader(GL_FRAGMENT_SHADER, fs);
    unsigned p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p);
    int ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char buf[1024]; glGetProgramInfoLog(p, sizeof(buf), nullptr, buf); LOGE(std::string("program link: ") + buf); }
    glDeleteShader(v); glDeleteShader(f);
    return p;
}

bool Renderer::init(bool software) {
    software_ = software;
    if (software) {
        fb_.resize(size_t(w_) * h_ * 4, 255);
        zbuf_.assign(size_t(w_) * h_, 1.0f);
        LOGI("Renderer initialised (software framebuffer " + std::to_string(w_) + "x" + std::to_string(h_) + ")");
        return true;
    }
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0.05f, 0.05f, 0.06f, 1.0f);
    setupShaders();
    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glGenBuffers(1, &vbo_);
    glGenBuffers(1, &ebo_);
    glGenBuffers(1, &uvbuf_);
    glGenBuffers(1, &nbuf_);
    LOGI("Renderer initialised (OpenGL " + std::string((const char*)glGetString(GL_VERSION)) + ")");
    return true;
}

void Renderer::setupShaders() {
    prog3D_ = makeProgram(VS3D, FS3D);
    prog2D_ = makeProgram(VS2D, FS2D);
}

void Renderer::resize(int w, int h) {
    w_ = w; h_ = h;
    if (software_) { fb_.resize(size_t(w_) * h_ * 4, 255); zbuf_.resize(size_t(w_) * h_, 1.0f); }
    else glViewport(0, 0, w, h);
}

void Renderer::beginFrame(const Color& clear) {
    stats_ = RenderStats{};
    if (software_) { cpuClear(clear); return; }
    glClearColor(clear.r, clear.g, clear.b, clear.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (nightVision_) { glClearColor(0.0f, 0.15f, 0.0f, 1.0f); glClear(GL_COLOR_BUFFER_BIT); }
    if (damageFlash_ > 0.001f) {
        glClearColor(damageFlash_ * 0.6f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
}

void Renderer::endFrame() {
    if (software_) {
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
        if (nightVision_) {
            post([](float& r, float& g, float& b, int, int) {
                float lum = 0.30f * r + 0.59f * g + 0.11f * b;
                lum = clampf(lum * 2.6f + 0.04f, 0.0f, 1.0f);
                r = lum * 0.28f; g = lum * 0.92f; b = lum * 0.30f;
            });
        }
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
    if (vignette_ > 0.001f) {
        // cheap vignette: dark border rects
        float m = vignette_ * 0.25f;
        drawRect2D(0, 0, w_, h_ * m, Color(0,0,0,0.5f));
        drawRect2D(0, h_ * (1-m), w_, h_ * m, Color(0,0,0,0.5f));
        drawRect2D(0, 0, w_ * m, h_, Color(0,0,0,0.5f));
        drawRect2D(w_ * (1-m), 0, w_ * m, h_, Color(0,0,0,0.5f));
    }
}

void Renderer::setCamera(const Camera& cam) { cam_ = cam; }

void Renderer::drawMesh(const float* verts, int vertCount, const float* uvs, const float* normals,
                        const Mat4& model, const Color& tint, unsigned texId, bool textured) {
    if (vertCount <= 0) return;
    if (software_) {
        Mat4 view = cam_.view();
        Mat4 proj = cam_.proj(float(w_) / float(h_));
        Mat4 mv = view * model;
        Mat3 nrmMat = Mat3(mv);
        Vec3 lightDir = glm::normalize(Vec3(0.4f, 0.8f, 0.3f));
        // Per-vertex data in *eye space* (needed for near-plane clipping),
        // plus projected screen coords for the actual rasterisation.
        struct EyeVert { Vec4 eye; Vec2 uv; float light; };
        for (int i = 0; i + 2 < vertCount; i += 3) {
            EyeVert ev[3];
            for (int j = 0; j < 3; ++j) {
                ev[j].eye = mv * Vec4(verts[(i+j)*3], verts[(i+j)*3+1], verts[(i+j)*3+2], 1.0f);
                ev[j].uv = uvs ? Vec2(uvs[(i+j)*2], uvs[(i+j)*2+1]) : Vec2(0, 0);
                float diff = 0.78f;
                if (normals) {
                    Vec3 n = glm::normalize(nrmMat * Vec3(normals[(i+j)*3], normals[(i+j)*3+1], normals[(i+j)*3+2]));
                    float sun = std::max(glm::dot(n, lightDir), 0.0f);
                    float hemi = 0.5f + 0.5f * n.y;               // sky light from above, bounce from below
                    diff = 0.34f + 0.50f * sun + 0.22f * hemi;
                }
                ev[j].light = diff * lightScale_;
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
                }
                cpuTriangle3D(sv[0], sv[1], sv[2], textured ? texId : 0, tint);
                stats_.triangles++;
            };
            for (int k = 1; k + 1 < pn; ++k) emit(poly[0], poly[k], poly[k + 1]);
        }
        stats_.drawCalls++;
        return;
    }
    glUseProgram(prog3D_);
    Mat4 view = cam_.view();
    Mat4 proj = cam_.proj(float(w_) / float(h_));
    glUniformMatrix4fv(glGetUniformLocation(prog3D_, "uModel"), 1, GL_FALSE, &model[0][0]);
    glUniformMatrix4fv(glGetUniformLocation(prog3D_, "uView"), 1, GL_FALSE, &view[0][0]);
    glUniformMatrix4fv(glGetUniformLocation(prog3D_, "uProj"), 1, GL_FALSE, &proj[0][0]);
    glUniform4f(glGetUniformLocation(prog3D_, "uTint"), tint.r, tint.g, tint.b, tint.a);
    glUniform1i(glGetUniformLocation(prog3D_, "uTextured"), textured ? 1 : 0);
    glUniform3f(glGetUniformLocation(prog3D_, "uLightDir"), 0.4f, 0.8f, 0.3f);
    glUniform3f(glGetUniformLocation(prog3D_, "uLightColor"), 1.0f, 1.0f, 1.0f);
    glUniform3f(glGetUniformLocation(prog3D_, "uCamPos"), cam_.pos.x, cam_.pos.y, cam_.pos.z);
    if (textured && texId) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texId);
        glUniform1i(glGetUniformLocation(prog3D_, "uTex"), 0);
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
    glDrawArrays(GL_TRIANGLES, 0, vertCount);
    stats_.drawCalls++;
    stats_.triangles += vertCount / 3;
    glBindVertexArray(0);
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
    Mat4 model = glm::translate(glm::identity<Mat4>(), center);
    drawMesh(v, 36, textured ? uv : nullptr, n, model, color, texId, textured);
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
    Vec3 r = right * (w * 0.5f), u = up * (h * 0.5f);
    Vec3 p[4] = {center - r - u, center + r - u, center + r + u, center - r + u};
    float v[18] = {p[0].x,p[0].y,p[0].z, p[1].x,p[1].y,p[1].z, p[2].x,p[2].y,p[2].z,
                   p[0].x,p[0].y,p[0].z, p[2].x,p[2].y,p[2].z, p[3].x,p[3].y,p[3].z};
    float uv[12] = {0,0, 1,0, 1,1, 0,0, 1,1, 0,1};
    Vec3 nrm = glm::normalize(glm::cross(right, up));
    float n[18]; for (int i = 0; i < 6; ++i) { n[i*3]=nrm.x; n[i*3+1]=nrm.y; n[i*3+2]=nrm.z; }
    Mat4 model = glm::identity<Mat4>();
    drawMesh(v, 6, uv, n, model, color, texId, texId != 0);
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
    glUseProgram(prog2D_);
    glUniform2f(glGetUniformLocation(prog2D_, "uRes"), float(w_), float(h_));
    glUniform4f(glGetUniformLocation(prog2D_, "uColor"), color.r, color.g, color.b, color.a);
    glUniform4f(glGetUniformLocation(prog2D_, "uColor2"), color.r, color.g, color.b, color.a);
    glUniform1i(glGetUniformLocation(prog2D_, "uGradient"), 0);
    glUniform1i(glGetUniformLocation(prog2D_, "uTextured"), textured ? 1 : 0);
    if (textured && texId) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texId);
        glUniform1i(glGetUniformLocation(prog2D_, "uTex"), 0);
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
    float v[24] = {x,y,0,0, x+w,y,1,0, x+w,y+h,1,1, x,y,0,0, x+w,y+h,1,1, x,y+h,0,1};
    drawArrays2D(v, 6, color, 0, false);
}
void Renderer::drawRectOutline2D(float x, float y, float w, float h, const Color& color, float t) {
    drawRect2D(x, y, w, t, color);
    drawRect2D(x, y + h - t, w, t, color);
    drawRect2D(x, y, t, h, color);
    drawRect2D(x + w - t, y, t, h, color);
}
void Renderer::drawImage2D(float x, float y, float w, float h, unsigned texId, const Color& tint) {
    drawImageUV2D(x, y, w, h, texId, 0, 0, 1, 1, tint);
}
void Renderer::drawImageUV2D(float x, float y, float w, float h, unsigned texId,
                              float u0, float v0, float u1, float v1, const Color& tint) {
    if (software_) { cpuImage(x, y, w, h, texId, u0, v0, u1, v1, tint); stats_.drawCalls++; return; }
    float v[24] = {x,y,u0,v0, x+w,y,u1,v0, x+w,y+h,u1,v1,
                   x,y,u0,v0, x+w,y+h,u1,v1, x,y+h,u0,v1};
    drawArrays2D(v, 6, tint, texId, true);
}
void Renderer::drawGradient2D(float x, float y, float w, float h, const Color& top, const Color& bottom) {
    if (software_) { cpuGradient(x, y, w, h, top, bottom); stats_.drawCalls++; return; }
    glUseProgram(prog2D_);
    glUniform2f(glGetUniformLocation(prog2D_, "uRes"), float(w_), float(h_));
    glUniform4f(glGetUniformLocation(prog2D_, "uColor"), top.r, top.g, top.b, top.a);
    glUniform4f(glGetUniformLocation(prog2D_, "uColor2"), bottom.r, bottom.g, bottom.b, bottom.a);
    glUniform1i(glGetUniformLocation(prog2D_, "uGradient"), 1);
    glUniform1i(glGetUniformLocation(prog2D_, "uTextured"), 0);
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
    for (int py = y0; py < y1; ++py) for (int px = x0; px < x1; ++px) {
        size_t i = (size_t(py)*w_ + px)*4;
        float a = c.a;
        fb_[i]   = uint8_t(fb_[i]*(1-a) + c.r*255*a);
        fb_[i+1] = uint8_t(fb_[i+1]*(1-a) + c.g*255*a);
        fb_[i+2] = uint8_t(fb_[i+2]*(1-a) + c.b*255*a);
        fb_[i+3] = 255;
    }
}

void Renderer::cpuGradient(float x, float y, float w, float h, const Color& top, const Color& bot) {
    int x0 = std::max(0, int(x)), y0 = std::max(0, int(y));
    int x1 = std::min(w_, int(x+w)), y1 = std::min(h_, int(y+h));
    for (int py = y0; py < y1; ++py) {
        float t = (py - y) / std::max(1.0f, h);
        Color c(lerpf(top.r, bot.r, t), lerpf(top.g, bot.g, t), lerpf(top.b, bot.b, t), 1);
        for (int px = x0; px < x1; ++px) {
            size_t i = (size_t(py)*w_ + px)*4;
            fb_[i]=uint8_t(c.r*255); fb_[i+1]=uint8_t(c.g*255); fb_[i+2]=uint8_t(c.b*255); fb_[i+3]=255;
        }
    }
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

    for (int py = y0; py < y1; ++py) {
        float fv = v0 + (v1-v0) * ((py - y) / std::max(1.0f, h));
        int ty = clampf(int(fv * th), 0, th-1);
        for (int px = x0; px < x1; ++px) {
            float fu = u0 + (u1-u0) * ((px - x) / std::max(1.0f, w));
            int tx = clampf(int(fu * tw), 0, tw-1);
            size_t si = (size_t(ty)*tw + tx)*4;
            size_t di = (size_t(py)*w_ + px)*4;
            float sr = pix[si], sg = pix[si+1], sb = pix[si+2];
            float sa = pix[si+3] / 255.0f;
            // A8 glyph masks: colour comes purely from the tint, coverage from the pixel.
            if (mask) { sr = sg = sb = 255.0f; }
            float a = sa * tint.a;
            auto cl = [](float v) { return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)); };
            fb_[di]   = cl(fb_[di]  *(1-a) + sr*tint.r*a);
            fb_[di+1] = cl(fb_[di+1]*(1-a) + sg*tint.g*a);
            fb_[di+2] = cl(fb_[di+2]*(1-a) + sb*tint.b*a);
            fb_[di+3] = 255;
        }
    }
}

void Renderer::cpuTriangle3D(const SoftVert& a, const SoftVert& b, const SoftVert& c,
                             unsigned texId, const Color& tint) {
    float minx = std::max(0.0f, std::min({a.screen.x, b.screen.x, c.screen.x}));
    float maxx = std::min(float(w_ - 1), std::max({a.screen.x, b.screen.x, c.screen.x}));
    float miny = std::max(0.0f, std::min({a.screen.y, b.screen.y, c.screen.y}));
    float maxy = std::min(float(h_ - 1), std::max({a.screen.y, b.screen.y, c.screen.y}));
    if (maxx < minx || maxy < miny) return;
    float denom = (b.screen.y - c.screen.y) * (a.screen.x - c.screen.x) + (c.screen.x - b.screen.x) * (a.screen.y - c.screen.y);
    if (std::abs(denom) < 1e-7f) return;

    const uint8_t* pix = nullptr; int tw = 0, th = 0; bool mask = false;
    if (texId) {
        auto sit = softSurfaces_.find(texId);
        if (sit != softSurfaces_.end()) { pix = sit->second.px.data(); tw = sit->second.w; th = sit->second.h; mask = sit->second.alphaMask; }
        else if (g_textureManager) {
            const Texture* t = g_textureManager->info(texId);
            if (t && !t->pixels.empty()) { pix = t->pixels.data(); tw = t->width; th = t->height; }
        }
    }
    if (zbuf_.size() != size_t(w_) * h_) zbuf_.assign(size_t(w_) * h_, 1.0f);

    for (int y = int(miny); y <= int(maxy); ++y) {
        for (int x = int(minx); x <= int(maxx); ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = ((b.screen.y - c.screen.y) * (px - c.screen.x) + (c.screen.x - b.screen.x) * (py - c.screen.y)) / denom;
            float w1 = ((c.screen.y - a.screen.y) * (px - c.screen.x) + (a.screen.x - c.screen.x) * (py - c.screen.y)) / denom;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            float z = w0 * a.screen.z + w1 * b.screen.z + w2 * c.screen.z;
            if (z < 0.0f || z > 1.0f) continue;
            size_t zi = size_t(y) * w_ + x;
            if (z >= zbuf_[zi]) continue;
            zbuf_[zi] = z;
            float iw = w0 * a.iw + w1 * b.iw + w2 * c.iw;
            float light = w0 * a.light + w1 * b.light + w2 * c.light;
            float sr = 255.0f, sg = 255.0f, sb = 255.0f, sa = 1.0f;
            if (pix) {
                float u = (w0 * a.uv.x * a.iw + w1 * b.uv.x * b.iw + w2 * c.uv.x * c.iw) / iw;
                float v = (w0 * a.uv.y * a.iw + w1 * b.uv.y * b.iw + w2 * c.uv.y * c.iw) / iw;
                u -= std::floor(u); v -= std::floor(v);
                int tx = clampf(int(u * tw), 0, tw - 1), ty = clampf(int(v * th), 0, th - 1);
                size_t si = (size_t(ty) * tw + tx) * 4;
                sr = pix[si]; sg = pix[si + 1]; sb = pix[si + 2]; sa = pix[si + 3] / 255.0f;
                if (mask) { sr = sg = sb = 255.0f; }
            }
            float al = sa * tint.a;
            if (al <= 0.004f) { zbuf_[zi] = 1.0f; continue; }
            size_t di = zi * 4;
            // Distance fog (same fog colour as the level sky) for depth separation.
            float viewDist = 1.0f / std::max(1e-5f, iw);
            float fogT = clampf((viewDist - fogStart_) / (fogEnd_ - fogStart_), 0.0f, 1.0f);
            float fr = sr * tint.r * light, fg = sg * tint.g * light, fb = sb * tint.b * light;
            if (fogT > 0.001f) {
                fr = lerpf(fr, fogColor_.r * 255.0f, fogT);
                fg = lerpf(fg, fogColor_.g * 255.0f, fogT);
                fb = lerpf(fb, fogColor_.b * 255.0f, fogT);
            }
            auto cl = [](float v) { return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)); };
            fb_[di]   = cl(fb_[di]  *(1-al) + fr * al);
            fb_[di+1] = cl(fb_[di+1]*(1-al) + fg * al);
            fb_[di+2] = cl(fb_[di+2]*(1-al) + fb * al);
            fb_[di+3] = 255;
        }
    }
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

void Renderer::setNightVision(bool on) { nightVision_ = on; }
void Renderer::setDamageFlash(float a) { damageFlash_ = a; }
void Renderer::setVignette(float a) { vignette_ = a; }
void Renderer::setBlur(bool on) { blur_ = on; }
void Renderer::setFog(const Color& color, float start, float end) {
    fogColor_ = color; fogStart_ = start; fogEnd_ = std::max(end, start + 0.01f);
    if (prog3D_) {
        glUseProgram(prog3D_);
        glUniform3f(glGetUniformLocation(prog3D_, "uFogColor"), color.r, color.g, color.b);
        glUniform2f(glGetUniformLocation(prog3D_, "uFogRange"), start, end);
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
