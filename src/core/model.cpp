#include "model.hpp"
#include "texture.hpp"
#include "renderer.hpp"
#include "log.hpp"
#include <fstream>
#include <cstring>

namespace enc {

void SubMesh::prepare() {
    size_t n = verts.size();
    fPos.resize(n * 3); fNrm.resize(n * 3); fUV.resize(n * 2); fCol.resize(n * 3);
    bool vc = false;
    for (size_t i = 0; i < n; ++i) {
        const Vertex& v = verts[i];
        fPos[i*3] = v.pos.x; fPos[i*3+1] = v.pos.y; fPos[i*3+2] = v.pos.z;
        fNrm[i*3] = v.normal.x; fNrm[i*3+1] = v.normal.y; fNrm[i*3+2] = v.normal.z;
        fUV[i*2] = v.uv.x; fUV[i*2+1] = v.uv.y;
        fCol[i*3] = v.color.x; fCol[i*3+1] = v.color.y; fCol[i*3+2] = v.color.z;
        if (i > 0 && (v.color.x != verts[0].color.x || v.color.y != verts[0].color.y ||
                      v.color.z != verts[0].color.z)) vc = true;
    }
    hasVC = vc;
}

void Model::computeBounds() {
    boundsMin = Vec3(1e9f); boundsMax = Vec3(-1e9f);
    for (auto& sm : submeshes) for (auto& v : sm.verts) {
        boundsMin = glm::min(boundsMin, v.pos);
        boundsMax = glm::max(boundsMax, v.pos);
    }
    if (boundsMin.x > boundsMax.x) boundsMin = boundsMax = Vec3(0);
    Vec3 c = (boundsMin + boundsMax) * 0.5f;
    boundRadius = glm::length(boundsMax - c);
}

bool Model::sphereCull(const Vec3& pos, float scale, const std::vector<Vec4>& planes) const {
    Vec3 c = pos + Vec3(0, 0, 0);
    float r = boundRadius * scale;
    for (const auto& pl : planes) {
        float d = pl.x * c.x + pl.y * c.y + pl.z * c.z + pl.w;
        if (d < -r) return true;
    }
    return false;
}

bool ModelManager::init(const std::string& dataDir, TextureManager* tex) {
    dataDir_ = dataDir; tex_ = tex;
    archive_ = &tex->archive();
    return true;
}

bool ModelManager::loadBinary(const std::string& name, Model& m) {
    std::vector<uint8_t> raw;
    bool ok = archive_->read(name, raw);
    if (!ok) {
        std::ifstream f(dataDir_ + "/" + name, std::ios::binary);
        if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    if (raw.size() < 11 || std::memcmp(raw.data(), "ENCEMD1", 7) != 0) {
        LOGW_C("render", "bad .emd: " + name);
        return false;
    }
    size_t p = 7;
    uint32_t smCount = 0; std::memcpy(&smCount, raw.data() + p, 4); p += 4;
    m.name = name;
    for (uint32_t s = 0; s < smCount; ++s) {
        if (p + 8 > raw.size()) return false;
        uint32_t vc = 0, ic = 0;
        std::memcpy(&vc, raw.data() + p, 4); std::memcpy(&ic, raw.data() + p + 4, 4); p += 8;
        if (p + 4 > raw.size()) return false;
        uint32_t tlen = 0; std::memcpy(&tlen, raw.data() + p, 4); p += 4;
        if (p + tlen + vc * 11 * 4 + ic * 4 > raw.size()) return false;
        SubMesh sm;
        sm.texture.assign((const char*)raw.data() + p, tlen); p += tlen;
        sm.verts.resize(vc);
        for (uint32_t i = 0; i < vc; ++i) {
            const float* f = (const float*)(raw.data() + p);
            sm.verts[i] = Vertex{Vec3(f[0],f[1],f[2]), Vec3(f[3],f[4],f[5]),
                                 Vec3(f[6],f[7],0), Vec3(f[8],f[9],f[10])};
            p += 11 * 4;
        }
        sm.indices.resize(ic);
        std::memcpy(sm.indices.data(), raw.data() + p, ic * 4); p += ic * 4;
        m.submeshes.push_back(std::move(sm));
    }
    m.computeBounds();
    for (auto& sm : m.submeshes) sm.prepare();
    return true;
}

const Model* ModelManager::load(const std::string& name) {
    auto it = models_.find(name);
    if (it != models_.end()) return &it->second;
    Model m;
    if (!loadBinary(name, m)) return nullptr;
    auto [ins, _] = models_.emplace(name, std::move(m));
    return &ins->second;
}

void ModelManager::draw(const Model* m, const Mat4& model, const Color& tint) const {
    if (!m) return;
    extern Renderer* g_renderer;
    if (!g_renderer) return;
    for (auto& sm : m->submeshes) {
        int n = int(sm.verts.size());
        if (n == 0 || sm.fPos.empty()) continue;
        unsigned tex = 0;
        bool textured = !sm.texture.empty();
        if (textured && tex_) tex = tex_->get(sm.texture);
        Color c = tint;
        if (!sm.hasVC && !sm.verts.empty() && (sm.verts[0].color.r + sm.verts[0].color.g + sm.verts[0].color.b > 0.001f))
            c = Color(tint.r * sm.verts[0].color.r, tint.g * sm.verts[0].color.g, tint.b * sm.verts[0].color.b, tint.a);
        bool card = false;
        if (textured && tex) {
            const Texture* ti = tex_->info(tex);
            card = ti && ti->hasAlpha;
        }
        // Use the cached-buffer path: vertex buffers are uploaded to the GPU once per
        // submesh and reused for every instance (trees, lamps, buildings, weapons).
        g_renderer->drawMeshCached(sm.fPos.data(), n, textured ? sm.fUV.data() : nullptr, sm.fNrm.data(),
                                   sm.hasVC ? sm.fCol.data() : nullptr, model, c, tex, textured, card);
    }
}

void ModelManager::drawNamed(const std::string& name, const Mat4& model, const Color& tint) {
    draw(load(name), model, tint);
}

} // namespace enc
