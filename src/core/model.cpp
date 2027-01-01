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

int Model::findBone(const std::string& n) const {
    for (size_t i = 0; i < bones.size(); ++i) if (bones[i].name == n) return int(i);
    return -1;
}

const Animation* Model::findAnim(const std::string& n) const {
    for (auto& a : anims) if (a.name == n) return &a;
    return nullptr;
}

void Model::samplePose(const Animation& anim, float t, std::vector<Vec3>& outPos,
                       std::vector<Quat>& outRot) const {
    size_t nb = bones.size();
    outPos.resize(nb); outRot.resize(nb);
    for (size_t i = 0; i < nb; ++i) { outPos[i] = bones[i].restPos; outRot[i] = bones[i].restRot; }
    if (nb == 0) return;
    float dur = anim.duration;
    if (anim.loop && dur > 1e-5f) {
        t = std::fmod(t, dur);
        if (t < 0) t += dur;
    } else if (t > dur) t = dur;
    if (t < 0) t = 0;
    for (const auto& tr : anim.tracks) {
        if (tr.bone < 0 || size_t(tr.bone) >= nb || tr.keys.empty()) continue;
        const auto& k = tr.keys;
        if (t <= k.front().t) { outPos[tr.bone] = k.front().pos; outRot[tr.bone] = k.front().rot; continue; }
        if (t >= k.back().t) { outPos[tr.bone] = k.back().pos; outRot[tr.bone] = k.back().rot; continue; }
        // binary search for the segment
        size_t lo = 0, hi = k.size() - 1;
        while (hi - lo > 1) {
            size_t mid = (lo + hi) / 2;
            if (k[mid].t <= t) lo = mid; else hi = mid;
        }
        const BoneKey& a = k[lo]; const BoneKey& b = k[hi];
        float u = (b.t > a.t) ? (t - a.t) / (b.t - a.t) : 0.0f;
        outPos[tr.bone] = glm::mix(a.pos, b.pos, u);
        Quat qa = a.rot, qb = b.rot;
        if (glm::dot(qa, qb) < 0.0f) qb = -qb;
        Quat q = glm::normalize(glm::mix(qa, qb, u));
        outRot[tr.bone] = q;
    }
}

void Model::poseToWorld(const std::vector<Vec3>& pos, const std::vector<Quat>& rot,
                        std::vector<Mat4>& outWorld) const {
    size_t nb = bones.size();
    outWorld.resize(nb);
    for (size_t i = 0; i < nb; ++i) {
        Mat4 local = glm::translate(Mat4(1.0f), pos[i]) * glm::mat4_cast(rot[i]);
        if (bones[i].parent >= 0 && size_t(bones[i].parent) < i)
            outWorld[i] = outWorld[bones[i].parent] * local;
        else
            outWorld[i] = local;
    }
}

namespace {
// Reads a length-prefixed string; returns false if out of bounds.
bool readStr(const std::vector<uint8_t>& raw, size_t& p, std::string& out) {
    if (p + 4 > raw.size()) return false;
    uint32_t n = 0; std::memcpy(&n, raw.data() + p, 4); p += 4;
    if (p + n > raw.size()) return false;
    out.assign((const char*)raw.data() + p, n); p += n;
    return true;
}
} // namespace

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
    // Indexed submeshes (deduplicated vertex+index buffers from the packer) are expanded
    // back into the flat triangle lists the renderer draws, keeping the bone table aligned:
    // the SKIN block that follows indexes the deduplicated vertex list, so the expansion
    // happens right after it is read.
    auto expandIndexed = [&]() {
        for (auto& sm : m.submeshes) {
            if (sm.indices.empty() || sm.indices.size() == sm.verts.size()) continue;  // already flat
            // Indexed submeshes (deduplicated vertex block + index buffer) must be expanded
            // back to the flat triangle lists the renderer draws. The old code skipped the
            // expansion whenever there was no bone table, which silently left every SKIN-less
            // model (mountains, watchtowers, boulders, trees) with only its first
            // deduplicated vertices and an identity index list: they rendered as a cloud of
            // disconnected shards. The bone table is optional here - only carry it over when
            // it is present and aligned with the deduplicated vertex list.
            const bool hasBones = sm.boneIdx.size() == sm.verts.size();
            std::vector<Vertex> nv(sm.indices.size());
            std::vector<uint16_t> nb;
            if (hasBones) nb.resize(sm.indices.size());
            for (size_t i = 0; i < sm.indices.size(); ++i) {
                uint32_t k = sm.indices[i];
                if (k >= sm.verts.size()) k = 0;
                nv[i] = sm.verts[k];
                if (hasBones) nb[i] = sm.boneIdx[k];
            }
            sm.verts.swap(nv);
            if (hasBones) sm.boneIdx.swap(nb);
            sm.indices.resize(sm.verts.size());
            for (size_t i = 0; i < sm.indices.size(); ++i) sm.indices[i] = uint32_t(i);
        }
    };
    bool anyIndexed = false;
    for (auto& sm : m.submeshes) if (sm.indices.size() != sm.verts.size() && !sm.indices.empty()) anyIndexed = true;

    // ---- optional version-2 blocks: skeleton, skinning, animations --------------------
    if (p + 8 <= raw.size() && std::memcmp(raw.data() + p, "BONE", 4) == 0) {
        p += 4;
        uint32_t nb = 0; std::memcpy(&nb, raw.data() + p, 4); p += 4;
        m.bones.resize(nb);
        for (uint32_t b = 0; b < nb; ++b) {
            Bone& bo = m.bones[b];
            if (!readStr(raw, p, bo.name)) return false;
            if (p + 4 + 7 * 4 > raw.size()) return false;
            int32_t par = -1; std::memcpy(&par, raw.data() + p, 4); p += 4;
            bo.parent = par;
            const float* f = (const float*)(raw.data() + p); p += 7 * 4;
            bo.restPos = Vec3(f[0], f[1], f[2]);
            bo.restRot = glm::normalize(Quat(f[6], f[3], f[4], f[5]));   // stored x,y,z,w
        }
        // inverse bind matrices: bind-space world of the rest pose, inverted
        std::vector<Vec3> rp(nb); std::vector<Quat> rr(nb);
        for (uint32_t b = 0; b < nb; ++b) { rp[b] = m.bones[b].restPos; rr[b] = m.bones[b].restRot; }
        std::vector<Mat4> rw;
        m.poseToWorld(rp, rr, rw);
        for (uint32_t b = 0; b < nb; ++b) m.bones[b].inverseBind = glm::inverse(rw[b]);
        // skinning block: "SKIN" + uint32 submeshCount, then per submesh uint32 vertCount +
        // one uint16 bone index per vertex. Absent = rigid mesh bound to bone 0 if animated.
        if (p + 8 <= raw.size() && std::memcmp(raw.data() + p, "SKIN", 4) == 0) {
            p += 4;
            uint32_t nsm = 0; std::memcpy(&nsm, raw.data() + p, 4); p += 4;
            for (uint32_t s = 0; s < nsm && s < m.submeshes.size(); ++s) {
                if (p + 4 > raw.size()) return false;
                uint32_t sc = 0; std::memcpy(&sc, raw.data() + p, 4); p += 4;
                if (p + sc * 2 > raw.size()) return false;
                SubMesh& sm = m.submeshes[s];
                sm.boneIdx.resize(sc);
                if (sc) std::memcpy(sm.boneIdx.data(), raw.data() + p, sc * 2);
                p += sc * 2;
                if (sc != sm.verts.size()) sm.boneIdx.clear();   // malformed: stay static
            }
        }
    }
    if (anyIndexed) expandIndexed();
    if (p + 8 <= raw.size() && std::memcmp(raw.data() + p, "ANIM", 4) == 0) {
        p += 4;
        uint32_t na = 0; std::memcpy(&na, raw.data() + p, 4); p += 4;
        for (uint32_t a = 0; a < na; ++a) {
            Animation an;
            if (!readStr(raw, p, an.name)) return false;
            if (p + 4 + 4 + 4 > raw.size()) return false;
            std::memcpy(&an.duration, raw.data() + p, 4); p += 4;
            int32_t lp = 0; std::memcpy(&lp, raw.data() + p, 4); p += 4;
            an.loop = lp != 0;
            uint32_t nt = 0; std::memcpy(&nt, raw.data() + p, 4); p += 4;
            an.tracks.resize(nt);
            for (uint32_t ti = 0; ti < nt; ++ti) {
                BoneTrack& tr = an.tracks[ti];
                if (p + 8 > raw.size()) return false;
                int32_t bone = 0; uint32_t nk = 0;
                std::memcpy(&bone, raw.data() + p, 4); std::memcpy(&nk, raw.data() + p + 4, 4); p += 8;
                tr.bone = bone; tr.keys.resize(nk);
                for (uint32_t k = 0; k < nk; ++k) {
                    if (p + 8 * 4 > raw.size()) return false;
                    const float* f = (const float*)(raw.data() + p); p += 8 * 4;
                    tr.keys[k].t = f[0];
                    tr.keys[k].pos = Vec3(f[1], f[2], f[3]);
                    Quat q = Quat(f[7], f[4], f[5], f[6]);     // x,y,z,w
                    if (q.w < 0) q = -q;
                    tr.keys[k].rot = glm::normalize(q);
                }
            }
            m.anims.push_back(std::move(an));
        }
    }
    m.computeBounds();
    for (auto& sm : m.submeshes) sm.prepare();
    return true;
}

extern Renderer* g_renderer;
void ModelManager::clearAll() {
    models_.clear();
    if (g_renderer) g_renderer->clearMeshCache();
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
    if (!g_renderer->modelsVisible()) return;      // r_models 0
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

void ModelManager::drawPose(const Model* m, const std::vector<Mat4>& boneWorld, const Mat4& model,
                            const Color& tint) {
    if (!m) return;
    extern Renderer* g_renderer;
    if (!g_renderer) return;
    // Per-bone skinning matrix: world(bone) * inverseBind(bone) - moves a vertex from the
    // rest-pose model space into the posed model space (rigid skinning: weight 1.0).
    std::vector<Mat4> skin(boneWorld.size());
    for (size_t b = 0; b < boneWorld.size() && b < m->bones.size(); ++b)
        skin[b] = boneWorld[b] * m->bones[b].inverseBind;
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
        if (!sm.skinned() || skin.empty()) {
            g_renderer->drawMeshCached(sm.fPos.data(), n, textured ? sm.fUV.data() : nullptr, sm.fNrm.data(),
                                       sm.hasVC ? sm.fCol.data() : nullptr, model, c, tex, textured, card);
            continue;
        }
        skinPos_.resize(size_t(n) * 3);
        skinNrm_.resize(size_t(n) * 3);
        for (int i = 0; i < n; ++i) {
            uint16_t bi = sm.boneIdx[i];
            const float* p = &sm.fPos[i * 3];
            const float* nn = &sm.fNrm[i * 3];
            if (bi < skin.size()) {
                const Mat4& M = skin[bi];
                Vec4 q = M * Vec4(p[0], p[1], p[2], 1.0f);
                Vec3 nr = Mat3(M) * Vec3(nn[0], nn[1], nn[2]);
                skinPos_[i * 3] = q.x; skinPos_[i * 3 + 1] = q.y; skinPos_[i * 3 + 2] = q.z;
                skinNrm_[i * 3] = nr.x; skinNrm_[i * 3 + 1] = nr.y; skinNrm_[i * 3 + 2] = nr.z;
            } else {
                skinPos_[i * 3] = p[0]; skinPos_[i * 3 + 1] = p[1]; skinPos_[i * 3 + 2] = p[2];
                skinNrm_[i * 3] = nn[0]; skinNrm_[i * 3 + 1] = nn[1]; skinNrm_[i * 3 + 2] = nn[2];
            }
        }
        // dynamic path: vertices change every frame (no cache entry for the temp buffers)
        if (g_renderer) g_renderer->setDynamicVertexSource(skinPos_.data(), sm.hasVC ? sm.fCol.data() : nullptr);
        if (sm.hasVC)
            g_renderer->drawMeshVC(skinPos_.data(), n, textured ? sm.fUV.data() : nullptr, skinNrm_.data(),
                                   sm.fCol.data(), model, c, tex, textured);
        else
            g_renderer->drawMesh(skinPos_.data(), n, textured ? sm.fUV.data() : nullptr, skinNrm_.data(),
                                 model, c, tex, textured);
        if (g_renderer) g_renderer->setDynamicVertexSource(nullptr, nullptr);
    }
}

bool ModelManager::drawAnim(const Model* m, const std::string& anim, float t, const Mat4& model,
                            const Color& tint) {
    if (!m) return false;
    const Animation* an = m->findAnim(anim);
    if (!an) return false;
    std::vector<Vec3> pos; std::vector<Quat> rot; std::vector<Mat4> world;
    m->samplePose(*an, t, pos, rot);
    m->poseToWorld(pos, rot, world);
    drawPose(m, world, model, tint);
    return true;
}

} // namespace enc
