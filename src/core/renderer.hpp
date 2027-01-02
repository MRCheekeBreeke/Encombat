#pragma once
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include "common.hpp"
#include "camera.hpp"

namespace enc {

struct RenderStats {
    int drawCalls = 0;
    int triangles = 0;
    int textures = 0;
};

class Renderer {
public:
    bool init(bool software = false);
    bool softwareMode() const { return software_; }
    // Software (headless) renderer: auxiliary RGBA surfaces addressed by opaque ids.
    // Text atlas glyphs are A8 masks and are registered with format=1.
    unsigned registerSoftSurface(int w, int h, const uint8_t* rgba, bool alphaMask = false);
    // GL mode: wraps a driver texture name so drawImage2D()/drawMesh() can address it with
    // the same opaque id namespace the software path uses for its CPU surfaces.
    unsigned registerRawGLTexture(unsigned glId);
    // Resolves a draw-time texture handle (manager index, raw GL handle or CPU surface id)
    // into the actual GL texture name (0 when the texture has no GL object).
    unsigned glTexture(unsigned texId) const;
    void setCurrentTexture(unsigned texId) { cpuTexId_ = texId; }
    void resize(int w, int h);
    void beginFrame(const Color& clear);
    void endFrame();
    // Render passes: 0 = world (depth-tested together with the depth buffer), 1 = view model
    // (drawn over the world with a fresh depth buffer, so the weapon can never be hidden by
    // particles, decals or a wall the camera is pressed against).
    void beginPass(int id);
    void flushPass(int id);
    // Sky panorama (2:1 equirectangular) drawn as the background of the 3D pass.
    void setSky(unsigned texId) { skyTex_ = texId; }

    // 3D
    void setCamera(const Camera& cam);
    void drawMesh(const float* verts, int vertCount, const float* uvs, const float* normals,
                  const Mat4& model, const Color& tint, unsigned texId, bool textured);
    // A double-sided alpha card (foliage, banners). Same as drawMesh but the fragment shader
    // discards low-alpha texels so cards depth-test correctly instead of painting quads.
    void drawMeshCard(const float* verts, int vertCount, const float* uvs, const float* normals,
                      const Mat4& model, const Color& tint, unsigned texId, bool textured);
    // Per-vertex colour variant (optional `cols`, 3 floats per vertex): lets one .emd
    // submesh carry polymer/steel/wood tone variation instead of a single flat tint.
    void drawMeshVC(const float* verts, int vertCount, const float* uvs, const float* normals,
                    const float* cols, const Mat4& model, const Color& tint, unsigned texId, bool textured);
    // Cached variants: the caller guarantees the vertex arrays stay alive and unchanged
    // (ModelManager pre-bakes them once). On the GL path the buffers are uploaded once per
    // mesh and reused every frame, instead of 4 glBufferData calls per draw per submesh.
    // Marks `verts`/`cols` as a per-frame scratch buffer: draws that pass it bypass the
    // GPU mesh cache (the contents change every frame even though the address does not).
    void setDynamicVertexSource(const float* verts, const float* cols) { dynamicVerts_ = verts; dynamicVertsCols_ = cols; }
    void drawMeshCached(const float* verts, int vertCount, const float* uvs, const float* normals,
                        const float* cols, const Mat4& model, const Color& tint, unsigned texId,
                        bool textured, bool card);
    void drawBox(const Vec3& center, const Vec3& size, const Color& color, unsigned texId = 0, bool textured = false);
    // Box rotated around the Y axis with UVs in world units (so any rotation still tiles).
    // Used for trees/logs/rocks scattered on terrain, where axis-aligned boxes look stamped.
    void drawBoxRot(const Vec3& center, const Vec3& size, float yaw, const Color& color, unsigned texId = 0, bool textured = false);
    // Box whose three face pairs carry separate materials (wall / top / side). Faces with a
    // zero texture id fall back to the base texture; the tint applies to every face.
    struct BoxTex { unsigned side = 0, top = 0, bottom = 0; };
    void drawBoxTex(const Vec3& center, const Vec3& size, float yaw, const Color& color,
                    unsigned texId, bool textured, const BoxTex& bt, float uvScale = 0.5f);
    // Ground-projected cast shadow: a convex polygon (already in world space, slightly
    // above the ground) that only darkens the pixels it covers (multiplicative blend, no
    // depth write). Two nested hulls give a soft penumbra edge.
    void drawShadowPoly3D(const Vec3* pts, int count, float strength);
    // Convex ground polygon with a soft penumbra: a solid core at (1-strength) and a
    // feather ring that fades to full brightness. Per-vertex darkness is interpolated by
    // both rasterisers, so the edge is a gradient (no shadow map / FBO involved).
    void pushShadowPoly(const Vec3* pts, int count, float strength, float feather = 0.45f);
    // Soft ground shadow cast by a box under the key light: a screen-space quad strip that
    // darkens pixels inside the projected silhouette (cheap contact shadow, no shadow maps).
    void drawBoxGroundShadow(const Vec3& center, const Vec3& size, float yaw, float strength);
    // Built cast-shadow geometry for one object: world-space triangles whose per-vertex
    // colour is the darkness factor (core = 1-strength, penumbra fades to 1.0).  Ready to
    // be appended to the shadow batch every frame without rebuilding (scenery is static).
    struct ShadowMesh { std::vector<float> pos, shade; };
    // Builds the real silhouette of a triangle soup: every triangle is projected along the
    // key light onto the ground plane y = groundY, the union of the projections is traced
    // as an outline (marching squares), simplified, triangulated and surrounded by a
    // feathered penumbra ring.  Because the outline is the UNION, the multiply-blend
    // shadow pass darkens each pixel exactly once - a per-triangle projection would
    // multiply overlapping triangles together and turn a tree shadow into a black hole.
    static ShadowMesh buildShadowSilhouette(const float* triVerts, int vertCount, const Vec3& toSun,
                                            float groundY, float strength, float feather,
                                            int resolution = 24);
    // Appends a pre-built silhouette to the open shadow batch (call inside beginShadowBatch
    // / flushShadowBatch).
    void pushShadowMesh(const ShadowMesh& m);
    // Box in an arbitrary parent space (model matrix), e.g. an attachment rigidly attached to
    // the weapon view model: it follows every rotation of the weapon and the camera.
    void drawBoxModel(const Vec3& localCenter, const Vec3& size, const Mat4& model, const Color& color,
                      unsigned texId = 0, bool textured = false);
    void drawLine(const Vec3& a, const Vec3& b, const Color& color);
    void drawQuad3D(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h, const Color& color, unsigned texId = 0);
    // Sub-rectangle of a billboard (u0,v0)-(u1,v1): lets particles pick a cell out of an
    // atlas (smoke/fire/dust variant sheets) instead of repeating one sprite for every puff.
    void drawQuad3DUV(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h,
                      float u0, float v0, float u1, float v1, const Color& color, unsigned texId);
    // Additive billboard (fire, sparks, muzzle flash): drawn with GL_ONE, GL_ONE so hot
    // effects brighten what is behind them.  In the software path it blends the same way.
    void drawQuad3DAdd(const Vec3& center, const Vec3& right, const Vec3& up, float w, float h,
                       float u0, float v0, float u1, float v1, const Color& color, unsigned texId);
    // 3D billboard rotation (roll in radians) around the view axis: wind-tumbled smoke.
    static void billboardAxes(const Vec3& center, float roll, const Vec3& camRight, const Vec3& camUp, Vec3& outR, Vec3& outU);
    // Current camera and its 6 frustum planes (for scenery culling).
    const Camera& camera() const { return cam_; }
    void frustumPlanes(std::vector<Vec4>& planes) const;
    // Batched shadow quads: all ground shadows of a frame are accumulated and submitted as
    // one draw call instead of two per object (hundreds of draw calls saved per frame).
    void beginShadowBatch();
    void flushShadowBatch();
    bool shadowBatchPending() const;
    // Diagnostics for tests: number of shadow vertices queued and the darkness gradient
    // they carry (min/max of the per-vertex shade).  A soft shadow has shade 1.0 on its
    // feather ring and (1-strength) on the core, so max - min > 0.05.
    int shadowBatchVertexCount() const { return int(shadowBatchCol_.size() / 3); }
    void shadowBatchShadeRange(float& lo, float& hi) const;
    // Static geometry batch: while open, drawBox/drawBoxTex/drawBoxRot append their
    // world-space vertices into per-texture buckets instead of issuing a draw per face, and
    // flushGeoBatch() submits one draw per bucket. A city block has ~420 boxes (6 faces
    // each): the old path issued ~2500 draws, every one re-uploading its vertex buffers
    // (glBufferData(GL_DYNAMIC_DRAW) in GL; a fresh view/projection pair on the CPU).
    void beginGeoBatch();
    void flushGeoBatch();
    bool geoBatchPending() const { return !geoBatch_.empty(); }

    // 2D overlay (screen space, pixels)
    void drawRect2D(float x, float y, float w, float h, const Color& color);
    void drawRectOutline2D(float x, float y, float w, float h, const Color& color, float thickness = 1.0f);
    void drawImage2D(float x, float y, float w, float h, unsigned texId, const Color& tint = Color(1,1,1,1));
    void drawImageUV2D(float x, float y, float w, float h, unsigned texId,
                       float u0, float v0, float u1, float v1, const Color& tint = Color(1,1,1,1));
    void drawGradient2D(float x, float y, float w, float h, const Color& top, const Color& bottom);
    void drawGradientH2D(float x, float y, float w, float h, const Color& left, const Color& right);
    // Batched 2D: while open, drawRect2D/drawImageUV2D/drawPoly2D/drawRectOutline2D append
    // quads into one vertex buffer (per-vertex colour) and flushBatches2D() submits one draw
    // per texture. The HUD and the menus are hundreds of glyph quads - one draw call per
    // glyph and one glBufferData per glyph before.
    void beginBatch2D();
    void flushBatches2D();
    // Filled convex polygon in screen space (minimap shapes, rotated footprints, arrows).
    void drawPoly2D(const Vec2* pts, int count, const Color& color);

    // post / fx
    void setNightVision(bool on);
    void setDamageFlash(float amount);
    // r_gamma: output gamma multiplier (1.0 = authored look), applied in the software
    // framebuffer post pass; the GL path has no gamma uniform, so it scales the fog/sky tint.
    void setGamma(float g) { gamma_ = std::max(0.4f, std::min(3.0f, g)); }
    float gamma() const { return gamma_; }
    // r_wireframe: draw triangle edges instead of filled interiors (software path; the GL
    // headless API has no glPolygonMode, so GL falls back to a faint edge overlay).
    void setWireframe(bool on) { wireframe_ = on; }
    bool wireframe() const { return wireframe_; }
    // r_drawdistance: 0 = automatic (level fog range), otherwise the far cull distance in
    // metres. World decos/bodies/shadow batches use farDistance() as their cull radius.
    void setDrawDistance(float metres) { drawDistance_ = std::max(0.0f, metres); }
    float drawDistance() const { return drawDistance_; }
    // Effective cull distance for the current frame: draw distance if set, otherwise the
    // caller's fallback (the level's fog end).
    float farDistance(float fallback) const { return drawDistance_ > 0.0f ? drawDistance_ : fallback; }
    // r_nvg_gain: brightness multiplier for night vision (1 = default phosphor gain).
    void setNightVisionGain(float g) { nvgGain_ = std::max(0.1f, std::min(4.0f, g)); }
    float nightVisionGain() const { return nvgGain_; }
    // Drops every cached GL mesh (VAO/VBO) - call when the model set is rebuilt or the map
    // is unloaded so the address-keyed cache never grows during a long session.
    void clearMeshCache();
    size_t meshCacheSize() const { return meshCache_.size(); }
    // r_models: when off, ModelManager draws nothing (still returns cached pointers).
    void setModelsVisible(bool on) { modelsVisible_ = on; }
    bool modelsVisible() const { return modelsVisible_; }
    // mat_* material knobs: fog on/off, relief (bump) shading, texture detail reduction
    // (picmip 0..3 = keep every 1/2/4/8-th texel in the software sampler) and fullbright.
    void setFogEnabled(bool on);
    bool fogEnabled() const { return fogEnabled_; }
    void setBumpMap(bool on);
    bool bumpMap() const { return bumpMap_; }
    void setPicmip(int level);
    int picmip() const { return picmip_; }
    void setFullbright(bool on);
    bool fullbright() const { return fullbright_; }
    void setVignette(float amount);
    void setBlur(bool on);
    void setFog(const Color& color, float start, float end);
    // mat_fullbright overrides the key light scale: the setter still records the level's
    // own value so switching fullbright back off restores the night/day lighting.
    void setLightScale(float s) { rawLightScale_ = s; lightScale_ = fullbright_ ? 1.0f : s; }
    // Direction TOWARDS the key light (the sun / moon). Drives the diffuse term in both
    // renderers and the geometric shadow projection (shadows stretch away from the sun).
    void setLightDir(const Vec3& d);
    Vec3 lightDir() const { return lightDir_; }
    // Point lights for the current frame: the nearest few are kept (fixed slots, no heap
    // work in the draw path) and summed on top of the key/fill/ambient model in both the
    // GL fragment shader and the software per-vertex lighting.
    void setPointLights(const std::vector<Vec4>& posRadius, const std::vector<Vec3>& color);
    static constexpr int kMaxPointLights = 8;

    RenderStats stats() const { return stats_; }
    // Frustum of the frame's camera (6 planes, normalised). Cached per frame by beginFrame;
    // callers (world deco/body culling) reuse it instead of rebuilding it per draw.
    const std::vector<Vec4>& frameFrustum() const { return frustum_; }
    // Conservative sphere test against the cached frame frustum: false = fully outside.
    bool sphereInFrame(const Vec3& center, float radius) const;
    int width() const { return w_; }
    int height() const { return h_; }
    bool screenshot(const std::string& path) const;
    // Software-mode framebuffer, top-down RGBA8 (nullptr when the GL path is active).
    const uint8_t* framebufferRGBA() const { return fb_.empty() ? nullptr : fb_.data(); }

private:
    int w_ = 1280, h_ = 720;
    // Persistent band workers for the software rasteriser (sky fill, triangle flush, and any
    // other full-frame row loop). One pool lives for the whole Renderer: spawning and joining
    // a fresh std::thread set per call was per-flush thread churn several times a frame.
    struct BandPool {
        std::vector<std::thread> workers;
        std::mutex m;
        std::condition_variable cv, done;
        std::function<void(int, int)> job;   // (y0, y1) band callback
        int bands = 0, rows = 0, bandHeight = 1;
        std::atomic<int> next{0};
        int active = 0;
        unsigned long generation = 0;
        bool stop = false;
        int threads = 0;
        void start(int n);
        void run(int bandCount, std::function<void(int, int)> fn);
        void shutdown();
        ~BandPool() { shutdown(); }
    };
    BandPool bandPool_;
    void parallelRows(int bandCount, const std::function<void(int, int)>& fn);
    Camera cam_;
    RenderStats stats_;
    unsigned prog3D_ = 0, prog2D_ = 0, progSky_ = 0, vao_ = 0, vbo_ = 0, ebo_ = 0;
    unsigned uvbuf_ = 0, nbuf_ = 0, vcbuf_ = 0;
    // Cached uniform locations. The old draw path called glGetUniformLocation with a
    // string for every uniform of every draw: in maps with thousands of boxes/models that
    // was thousands of driver string lookups per frame. Resolved once per program.
    struct CachedMesh { unsigned vao = 0, vbo = 0, uvb = 0, nb = 0, cb = 0; int count = 0; };
    // Shadow batch: per-vertex (pos3) and shade colour (3) + normal (3).
    std::vector<float> shadowBatchPos_, shadowBatchCol_, shadowBatchNrm_;
    bool shadowBatchOpen_ = false;
    // Static geometry batch: world-space vertices bucketed by texture (see beginGeoBatch).
    struct GeoBucket { std::vector<float> pos, uv, nrm, col; };
    std::map<unsigned, GeoBucket> geoBatch_;
    bool geoBatchOpen_ = false;
    bool appendGeoBatch(const float* v, int vcount, const float* uv, const float* nrm,
                        const Color& tint, unsigned texId, bool textured);
    // 2D batch: ONE vertex stream of x,y,u,v,r,g,b,a (8 floats per vertex) plus an ordered
    // list of runs (texture, first vertex, vertex count). Consecutive quads of the same
    // texture merge into one run, so the draw order stays exactly the submission order (the
    // UI layers panels under text under panels) while the whole HUD costs a handful of draws
    // and a single buffer upload instead of one upload+draw per glyph.
    std::vector<float> batch2DVerts_;
    // kind: 0 = raw triangles (poly fan), 1 = textured quad (image/glyph), 2 = flat rect quad.
    // The software path replays each op through the same per-primitive functions with the
    // ORIGINAL x/y/w/h and UVs (stored alongside, because (x+w)-x is not exactly w in float),
    // so the batched output is bit-identical to the immediate one; GL draws the runs directly.
    struct Run2D { unsigned tex = 0; int first = 0, count = 0; int kind = 0; };
    std::vector<Run2D> batch2DRuns_;
    struct Quad2D { float x, y, w, h, u0, v0, u1, v1; };
    std::vector<Quad2D> batch2DQuads_;    // one entry per 6-vertex quad (kind 1 / 2)
    bool batch2DOpen_ = false;
    unsigned batch2DVao_ = 0, batch2DVbo_ = 0;
    bool appendBatch2D(const float* verts, int count, const Color& color, unsigned texId, bool textured, int kind = 0);
    void appendQuad2D(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                      const Color& color, unsigned texId, bool textured, int kind);
    // GL vertex-buffer cache for model submeshes, keyed by the vertex array address. The
    // key is only valid while the owning Model stays in ModelManager::models_ (a std::map,
    // so existing Model objects never move when a new one is inserted). When the model set
    // is cleared or rebuilt (map unload/reload in the same session), the stale pointers are
    // dropped with Renderer::clearMeshCache() so the cache cannot grow without bound across
    // a long login session that loads many maps.
    std::map<const void*, CachedMesh> meshCache_;
    // Address of the per-frame scratch buffer used for skinned meshes (never cached).
    const float* dynamicVerts_ = nullptr;
    const float* dynamicVertsCols_ = nullptr;
    const CachedMesh& cachedMesh(const float* verts, int vertCount, const float* uvs, const float* normals, const float* cols);
    struct U3D { int model=-1, view=-1, proj=-1, tint=-1, useVC=-1, textured=-1, tex=-1, lightDir=-1,
                 lightColor=-1, camPos=-1, fogColor=-1, fogRange=-1, card=-1, nightGain=-1,
                 fogOn=-1, bumpMap=-1, shadow=-1;
                 int lightCount=-1; int lightPos[kMaxPointLights] = {-1,-1,-1,-1,-1,-1,-1,-1};
                 int lightCol[kMaxPointLights] = {-1,-1,-1,-1,-1,-1,-1,-1}; } u3d_;
    // Point lights uploaded for the current frame (xyz position, w radius; colour already
    // multiplied by intensity).
    int pointLightCount_ = 0;
    Vec4 pointLightPos_[kMaxPointLights];
    Vec3 pointLightCol_[kMaxPointLights];
    Vec3 lightDir_{0.4f, 0.8f, 0.3f};
    void uploadPointLightsGL();
    struct U2D { int res=-1, color=-1, color2=-1, gradient=-1, textured=-1, tex=-1, useVC=-1; } u2d_;
    struct USky { int invVP=-1, tint=-1, horizon=-1, camPos=-1, sky=-1, nightGain=-1; } usky_;
    bool uniformsResolved_ = false;
    void resolveUniforms();
    void applyNightVisionPost();
    int nvgFrame_ = 0;
    std::vector<Vec4> frustum_;
    // View-projection matrices cached once per frame (the old code recomputed the view and
    // the projection for every single draw call).
    Mat4 viewMat_ = Mat4(1.0f), projMat_ = Mat4(1.0f);
    bool viewValid_ = false;
    bool glStatesCached_ = false;
    bool nightVision_ = false;
    float gamma_ = 1.0f;
    bool wireframe_ = false;
    float drawDistance_ = 0.0f;
    float nvgGain_ = 1.0f;
    bool modelsVisible_ = true;
    float rawLightScale_ = 1.0f;
    bool fogEnabled_ = true, bumpMap_ = true, fullbright_ = false;
    int picmip_ = 0, picmipMask_ = 0;
    float damageFlash_ = 0, vignette_ = 0;
    bool blur_ = false;
    bool software_ = false;
    Color fogColor_{0.55f, 0.62f, 0.70f};
    float fogStart_ = 25.0f, fogEnd_ = 140.0f;
    unsigned skyTex_ = 0;
    unsigned makeProgram(const char* vs, const char* fs, bool& linked);
    int pass_ = 0;
    bool decalSky_ = false;
    void cpuSky(const Color& clear);
    void cpuBlitSky(const uint8_t* sky, int sw, int sh);
    float lightScale_ = 1.0f;
    std::vector<uint8_t> fb_;
    struct SoftSurface { int w = 0, h = 0; bool alphaMask = false; std::vector<uint8_t> px; };
    std::map<unsigned, SoftSurface> softSurfaces_;
    std::map<unsigned, unsigned> rawGL_;
    unsigned nextRawId_ = 0x90000000u;
    unsigned cpuTexId_ = 0;
    unsigned nextSoftId_ = 0x80000000u;
    bool setupShaders();
    void drawArrays2D(const float* verts, int count, const Color& color, unsigned texId, bool textured);
    void cpuClear(const Color& c);
    void cpuRect(float x, float y, float w, float h, const Color& c);
    void cpuGradient(float x, float y, float w, float h, const Color& a, const Color& b);
    void cpuGradientH(float x, float y, float w, float h, const Color& left, const Color& right);
    void cpuImage(float x, float y, float w, float h, unsigned texId,
                  float u0, float v0, float u1, float v1, const Color& tint);
    void cpuTriangle(const Vec2& a, const Vec2& b, const Vec2& c, const Color& col);
    // Perspective-correct, depth-tested, textured shaded triangle for the software path.
    struct SoftVert { Vec3 screen; float iw = 1; Vec2 uv; float light = 1; Vec3 nrm{0,0,0}; Vec3 col{1,1,1}; };
    struct SoftTri {
        SoftVert v[3];
        const uint8_t* pix = nullptr;
        int tw = 0, th = 0;
        bool mask = false;
        bool hasAlpha = false;
        bool opaque = false;
        bool shadow = false;      // multiply-only slab (no depth write, never occludes)
        bool twoSided = false;    // card: alpha-blended, thin geometry, softened shade
        bool additive = false;    // fire / sparks / flash: blend += instead of alpha mix
        bool wire = false;        // r_wireframe: draw the edges only
        int pass = 0;
        Color tint;
    };
    bool shadowPass_ = false;
    bool twoSidedNext_ = false;   // set by drawMeshCard() for the following drawMesh call
    bool additiveNext_ = false;   // set by drawQuad3DAdd() for the following drawMesh call
    const float* vcNext_ = nullptr;   // per-vertex colours for the following drawMesh call
    // Software path: pick the surface for a triangle and fill in its sampling state.
    void bindSurface(SoftTri& t, unsigned texId) const;
    // 3D triangles are queued during a frame and rasterised band-parallel in endFrame().
    void queueTriangle3D(const SoftVert& a, const SoftVert& b, const SoftVert& c,
                         unsigned texId, const Color& tint);
    void rasterizeTri(const SoftTri& t, int yFrom, int yTo);
    void flushTriangles();
    std::vector<SoftTri> tris_;
    std::vector<float> zbuf_;
};

} // namespace enc
