#include "model.hpp"
#include "texture.hpp"
#include "renderer.hpp"
#include "log.hpp"
#include <fstream>
#include <cstring>

namespace enc {

void Model::computeBounds() {
    boundsMin = Vec3(1e9f); boundsMax = Vec3(-1e9f);
    for (auto& sm : submeshes) for (auto& v : sm.verts) {
        boundsMin = glm::min(boundsMin, v.pos);
        boundsMax = glm::max(boundsMax, v.pos);
    }
    if (boundsMin.x > boundsMax.x) boundsMin = boundsMax = Vec3(0);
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
        std::vector<float> verts(n * 3), norms(n * 3), uvs(n * 2);
        for (int i = 0; i < n; ++i) {
            verts[i*3] = sm.verts[i].pos.x; verts[i*3+1] = sm.verts[i].pos.y; verts[i*3+2] = sm.verts[i].pos.z;
            norms[i*3] = sm.verts[i].normal.x; norms[i*3+1] = sm.verts[i].normal.y; norms[i*3+2] = sm.verts[i].normal.z;
            uvs[i*2] = sm.verts[i].uv.x; uvs[i*2+1] = sm.verts[i].uv.y;
        }
        unsigned tex = 0;
        bool textured = !sm.texture.empty();
        if (textured && tex_) tex = tex_->get(sm.texture);
        Color c = tint;
        // Per-vertex colours: a submesh can carry several tones (polymer / steel / wood).
        // When present they multiply the model tint; the legacy single-colour path is kept
        // for models whose vertices all share one colour.
        std::vector<float> cols(n * 3);
        bool vc = false;
        for (int i = 0; i < n; ++i) {
            cols[i*3] = sm.verts[i].color.x; cols[i*3+1] = sm.verts[i].color.y; cols[i*3+2] = sm.verts[i].color.z;
            if (sm.verts[i].color.x != sm.verts[0].color.x || sm.verts[i].color.y != sm.verts[0].color.y ||
                sm.verts[i].color.z != sm.verts[0].color.z) vc = true;
        }
        if (!vc && !sm.verts.empty() && (sm.verts[0].color.r + sm.verts[0].color.g + sm.verts[0].color.b > 0.001f))
            c = Color(tint.r * sm.verts[0].color.r, tint.g * sm.verts[0].color.g, tint.b * sm.verts[0].color.b, tint.a);
        bool card = false;
        if (textured && tex) {
            const Texture* ti = tex_->info(tex);
            card = ti && ti->hasAlpha;
        }
        if (vc) {
            g_renderer->drawMeshVC(verts.data(), n, textured ? uvs.data() : nullptr, norms.data(), cols.data(),
                                   model, c, tex, textured);
        } else if (card) {
            g_renderer->drawMeshCard(verts.data(), n, uvs.data(), norms.data(), model, c, tex, textured);
        } else {
            g_renderer->drawMesh(verts.data(), n, textured ? uvs.data() : nullptr, norms.data(), model, c, tex, textured);
        }
    }
}

void ModelManager::drawNamed(const std::string& name, const Mat4& model, const Color& tint) {
    draw(load(name), model, tint);
}

} // namespace enc
