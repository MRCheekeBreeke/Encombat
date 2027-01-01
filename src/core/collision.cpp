#include "collision.hpp"
#include "model.hpp"
#include "globals.hpp"
#include "log.hpp"
#include <tuple>

namespace enc {

bool isFoliageTexture(const std::string& tex) {
    // Needle cones, leaf cards and bush foliage are visual decoration; only trunks and solid
    // parts of a tree should collide.
    return tex.find("foliage") != std::string::npos;
}

// ---------------------------------------------------------------------------------------
// Geometry helpers
// ---------------------------------------------------------------------------------------
namespace {

inline Vec3 closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    const Vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    const Vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    const float v = vb * denom, w = vc * denom;
    return a + ab * v + ac * w;
}

inline bool rayBox(const Vec3& o, const Vec3& inv, const Vec3& mn, const Vec3& mx, float tMax, float& tn) {
    float t1 = (mn.x - o.x) * inv.x, t2 = (mx.x - o.x) * inv.x;
    float tmin = std::min(t1, t2), tmax = std::max(t1, t2);
    t1 = (mn.y - o.y) * inv.y; t2 = (mx.y - o.y) * inv.y;
    tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
    t1 = (mn.z - o.z) * inv.z; t2 = (mx.z - o.z) * inv.z;
    tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
    tn = tmin;
    return tmax >= std::max(tmin, 0.0f) && tmin <= tMax;
}

// Ray vs triangle (Möller–Trumbore).  The .emd meshes are two-sided, so the triangle is hit
// from either side; the caller flips the normal towards the ray when needed.
inline bool rayTri(const Vec3& o, const Vec3& d, const Vec3& a, const Vec3& b, const Vec3& c, float& t) {
    const Vec3 e1 = b - a, e2 = c - a;
    const Vec3 pv = glm::cross(d, e2);
    const float det = glm::dot(e1, pv);
    if (std::abs(det) < 1e-12f) return false;
    const float inv = 1.0f / det;
    const Vec3 tv = o - a;
    const float u = glm::dot(tv, pv) * inv;
    if (u < -1e-6f || u > 1.0f + 1e-6f) return false;
    const Vec3 qv = glm::cross(tv, e1);
    const float v = glm::dot(d, qv) * inv;
    if (v < -1e-6f || u + v > 1.0f + 1e-6f) return false;
    const float tt = glm::dot(e2, qv) * inv;
    if (tt < 0.0f) return false;
    t = tt;
    return true;
}

inline void closestSegSeg(const Vec3& q0, const Vec3& q1, const Vec3& p0, const Vec3& p1, Vec3& c1, Vec3& c2) {
    const Vec3 u = q1 - q0, v = p1 - p0, w = q0 - p0;
    const float a = glm::dot(u, u), b = glm::dot(u, v), c = glm::dot(v, v);
    const float d = glm::dot(u, w), e = glm::dot(v, w);
    const float D = a * c - b * b;
    float sc, tc;
    if (D > 1e-12f) sc = clampf((b * e - c * d) / D, 0.0f, 1.0f);
    else sc = 0.0f;
    tc = (b * sc + e) / std::max(c, 1e-12f);
    if (tc < 0.0f) { tc = 0.0f; sc = clampf(-d / std::max(a, 1e-12f), 0.0f, 1.0f); }
    else if (tc > 1.0f) { tc = 1.0f; sc = clampf((b - d) / std::max(a, 1e-12f), 0.0f, 1.0f); }
    c1 = q0 + u * sc;
    c2 = p0 + v * tc;
}

} // namespace

// Closest points between segment [p0,p1] and triangle abc: 1) segment vs the three edges,
// 2) both segment endpoints projected onto the triangle (covers the interior), 3) a segment
// that pierces the triangle plane inside the face gives distance zero.
float closestSegmentTriangle(const Vec3& p0, const Vec3& p1, const Vec3& a, const Vec3& b, const Vec3& c,
                             Vec3& outSeg, Vec3& outTri) {
    float bestD2 = 1e30f;
    const Vec3* q[3] = {&a, &b, &c};
    for (int i = 0; i < 3; ++i) {
        const Vec3& e0 = *q[i];
        const Vec3& e1 = *q[(i + 1) % 3];
        Vec3 c1, c2;
        closestSegSeg(e0, e1, p0, p1, c1, c2);
        float d2v = glm::dot(c1 - c2, c1 - c2);
        if (d2v < bestD2) { bestD2 = d2v; outTri = c1; outSeg = c2; }
    }
    for (int i = 0; i < 2; ++i) {
        const Vec3& ps = (i == 0) ? p0 : p1;
        Vec3 pt = closestOnTriangle(ps, a, b, c);
        float d2v = glm::dot(ps - pt, ps - pt);
        if (d2v < bestD2) { bestD2 = d2v; outSeg = ps; outTri = pt; }
    }
    {
        const Vec3 n = glm::cross(b - a, c - a);
        float nl = glm::length(n);
        if (nl > 1e-12f) {
            const Vec3 nn = n / nl;
            const float s0 = glm::dot(p0 - a, nn), s1 = glm::dot(p1 - a, nn);
            if (s0 * s1 <= 0.0f) {
                const float ds = s0 - s1;
                const float ss = std::abs(ds) > 1e-12f ? s0 / ds : 0.0f;
                const Vec3 hit = p0 + (p1 - p0) * ss;
                const Vec3 pt = closestOnTriangle(hit, a, b, c);
                if (glm::dot(hit - pt, hit - pt) < 1e-10f) {
                    bestD2 = 0.0f;
                    outSeg = hit; outTri = hit;
                }
            }
        }
    }
    return std::sqrt(std::max(0.0f, bestD2));
}

// ---------------------------------------------------------------------------------------
// TriMesh
// ---------------------------------------------------------------------------------------
void TriMesh::build(std::vector<Vec3> vertices, std::vector<Vec3> normals,
                    std::vector<uint32_t> indices, int probeBudget) {
    verts.clear(); tris.clear(); triNormals.clear(); probes.clear();
    nodes.clear(); triOrder.clear();
    bmin = Vec3(0); bmax = Vec3(0);
    if (vertices.empty() || indices.size() < 3) return;

    // Weld vertices by position so shared edges produce a clean topology; the authored
    // normals of the merged vertices are summed so a welded corner keeps the outward side.
    std::vector<Vec3> wv, wn;
    std::vector<uint32_t> remap(vertices.size());
    {
        std::map<std::tuple<int64_t, int64_t, int64_t>, std::vector<uint32_t>> cells;
        const float q = 1.0f / 2.0e-4f;   // 0.2 mm welding tolerance
        const bool hasN = normals.size() == vertices.size();
        for (size_t i = 0; i < vertices.size(); ++i) {
            const Vec3& p = vertices[i];
            auto key = std::make_tuple(int64_t(std::llround(p.x * q)), int64_t(std::llround(p.y * q)),
                                       int64_t(std::llround(p.z * q)));
            auto& lst = cells[key];
            uint32_t found = UINT32_MAX;
            for (uint32_t idx : lst) {
                if (glm::dot(wv[idx] - p, wv[idx] - p) <= (4.0e-4f) * (4.0e-4f)) { found = idx; break; }
            }
            if (found == UINT32_MAX) {
                found = uint32_t(wv.size());
                wv.push_back(p);
                wn.push_back(hasN ? normals[i] : Vec3(0));
                lst.push_back(found);
            } else if (hasN) {
                wn[found] += normals[i];
            }
            remap[i] = found;
        }
    }
    (void)0;
    std::vector<Vec3> triN;
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
        if (a >= remap.size() || b >= remap.size() || c >= remap.size()) continue;
        uint32_t ia = remap[a], ib = remap[b], ic = remap[c];
        if (ia == ib || ib == ic || ia == ic) continue;
        const Vec3& p0 = wv[ia]; const Vec3& p1 = wv[ib]; const Vec3& p2 = wv[ic];
        Vec3 n = glm::cross(p1 - p0, p2 - p0);
        float nl = glm::length(n);
        if (nl < 1e-10f) continue;
        n /= nl;
        // Re-orient from the authored vertex normals: the .emd generators emit both windings
        // (two-sided rendering), so the winding alone cannot tell inside from outside.
        Vec3 authored = wn[ia] + wn[ib] + wn[ic];
        if (glm::dot(authored, authored) > 1e-12f && glm::dot(n, authored) < 0.0f) {
            std::swap(ia, ib);
            n = -n;
        }
        tris.push_back(ia); tris.push_back(ib); tris.push_back(ic);
        triN.push_back(n);
    }
    verts = std::move(wv);
    triNormals = std::move(triN);
    if (tris.empty()) { verts.clear(); triNormals.clear(); return; }
    bmin = Vec3(1e9f); bmax = Vec3(-1e9f);
    for (const auto& v : verts) { bmin = glm::min(bmin, v); bmax = glm::max(bmax, v); }
    buildBVH();
    buildProbes(probeBudget);
}

void TriMesh::buildBVH() {
    nodes.clear(); triOrder.clear();
    const int nt = int(triangleCount());
    if (nt <= 0) return;
    triOrder.resize(size_t(nt));
    struct Item { Vec3 c, mn, mx; };
    std::vector<Item> items;
    items.resize(size_t(nt));
    for (int i = 0; i < nt; ++i) {
        const Vec3& a = verts[tris[size_t(i) * 3]];
        const Vec3& b = verts[tris[size_t(i) * 3 + 1]];
        const Vec3& c = verts[tris[size_t(i) * 3 + 2]];
        items[size_t(i)].mn = glm::min(a, glm::min(b, c));
        items[size_t(i)].mx = glm::max(a, glm::max(b, c));
        items[size_t(i)].c = (a + b + c) / 3.0f;
        triOrder[size_t(i)] = uint32_t(i);
    }
    const int leafSize = 4;
    // Iterative-friendly recursion: build() returns the node index, and node references are
    // re-fetched after the recursive calls (vector growth invalidates them).
    std::function<int(int, int)> make = [&](int first, int count) -> int {
        int idx = int(nodes.size());
        nodes.push_back(Node{});
        Node& n = nodes.back();
        n.mn = items[triOrder[size_t(first)]].mn;
        n.mx = items[triOrder[size_t(first)]].mx;
        Vec3 cmin = items[triOrder[size_t(first)]].c, cmax = cmin;
        for (int i = 1; i < count; ++i) {
            const Item& it = items[triOrder[size_t(first + i)]];
            n.mn = glm::min(n.mn, it.mn); n.mx = glm::max(n.mx, it.mx);
            cmin = glm::min(cmin, it.c); cmax = glm::max(cmax, it.c);
        }
        n.first = first; n.count = count;
        if (count <= leafSize) return idx;
        Vec3 ext = cmax - cmin;
        int axis = 0;
        if (ext.y > ext.x) axis = 1;
        if (ext.z > ext[axis]) axis = 2;
        if (ext[axis] < 1e-9f) return idx;
        int mid = count / 2;
        std::nth_element(triOrder.begin() + first, triOrder.begin() + first + mid, triOrder.begin() + first + count,
                         [&](uint32_t x, uint32_t y) { return items[x].c[axis] < items[y].c[axis]; });
        int l = make(first, mid);
        int r = make(first + mid, count - mid);
        nodes[size_t(idx)].left = l;
        nodes[size_t(idx)].right = r;
        nodes[size_t(idx)].count = 0;
        return idx;
    };
    make(0, nt);
}

void TriMesh::buildProbes(int budget) {
    probes.clear(); hullIdx.clear(); probeIdx.clear();
    if (verts.empty()) return;
    budget = std::max(16, budget);
    // 1) Support points: the extreme vertices along box axes, corners, edges and a Fibonacci
    //    sphere.  A convex support query is answered exactly by the hull these sample.
    std::vector<Vec3> dirs;
    dirs.reserve(96);
    for (int sx = -1; sx <= 1; ++sx)
        for (int sy = -1; sy <= 1; ++sy)
            for (int sz = -1; sz <= 1; ++sz)
                if (sx || sy || sz) dirs.push_back(glm::normalize(Vec3(float(sx), float(sy), float(sz))));
    const int nFib = 64;
    const float golden = 3.14159265358979f * (1.0f + std::sqrt(5.0f));
    for (int i = 0; i < nFib; ++i) {
        float fi = float(i) + 0.5f;
        float phi = std::acos(1.0f - 2.0f * fi / float(nFib));
        float th = golden * fi;
        dirs.push_back(Vec3(std::cos(th) * std::sin(phi), std::cos(phi), std::sin(th) * std::sin(phi)));
    }
    std::vector<uint32_t> chosen;
    chosen.reserve(size_t(budget));
    for (const auto& d : dirs) {
        uint32_t best = 0;
        float bestDot = -1e30f;
        for (uint32_t i = 0; i < uint32_t(verts.size()); ++i) {
            float dp = glm::dot(verts[i], d);
            if (dp > bestDot) { bestDot = dp; best = i; }
        }
        if (std::find(chosen.begin(), chosen.end(), best) == chosen.end()) chosen.push_back(best);
    }
    const size_t preFillCount = chosen.size();
    // 2) Fill the rest of the budget with voxel-cluster representatives (the vertex nearest
    //    each occupied cell's centroid): samples the interior of large flat faces that the
    //    support points skip.
    const int remaining = budget - int(chosen.size());
    if (remaining > 0) {
        float lo = 1e-4f, hi = std::max(0.01f, boundRadius() * 2.0f);
        std::vector<std::vector<uint32_t>> bestCells;
        for (int it = 0; it < 20; ++it) {
            float cell = (lo + hi) * 0.5f;
            std::map<std::tuple<int64_t, int64_t, int64_t>, std::vector<uint32_t>> cells;
            for (uint32_t i = 0; i < uint32_t(verts.size()); ++i) {
                auto key = std::make_tuple(int64_t(std::floor(verts[i].x / cell)),
                                           int64_t(std::floor(verts[i].y / cell)),
                                           int64_t(std::floor(verts[i].z / cell)));
                cells[key].push_back(i);
            }
            if (int(cells.size()) > remaining) lo = cell;
            else {
                bestCells.clear();
                bestCells.reserve(cells.size());
                for (auto& kv : cells) bestCells.push_back(kv.second);
                hi = cell;
            }
        }
        for (auto& cell : bestCells) {
            if (int(chosen.size()) >= budget) break;
            Vec3 c(0);
            for (uint32_t i : cell) c += verts[i];
            c /= float(cell.size());
            uint32_t best = cell[0];
            float bd = 1e30f;
            for (uint32_t i : cell) {
                float d2 = glm::dot(verts[i] - c, verts[i] - c);
                if (d2 < bd) { bd = d2; best = i; }
            }
            if (std::find(chosen.begin(), chosen.end(), best) == chosen.end()) chosen.push_back(best);
        }
    }
    hullIdx.assign(chosen.begin(), chosen.begin() + std::min(chosen.size(), preFillCount));
    probeIdx = chosen;
    probes.reserve(chosen.size());
    for (uint32_t i : chosen) probes.push_back(verts[i]);
}

void TriMesh::transformInPlace(const Mat4& m) {
    Mat3 R = glm::mat3(m);
    Mat3 N = glm::transpose(glm::inverse(R));
    for (auto& v : verts) v = Vec3(m * Vec4(v, 1.0f));
    for (auto& p : probes) p = Vec3(m * Vec4(p, 1.0f));
    for (auto& n : triNormals) {
        n = N * n;
        float l = glm::length(n);
        if (l > 1e-9f) n /= l;
    }
    bmin = Vec3(1e9f); bmax = Vec3(-1e9f);
    for (const auto& v : verts) { bmin = glm::min(bmin, v); bmax = glm::max(bmax, v); }
}

bool TriMesh::raycast(const Vec3& o, const Vec3& d, float maxDist, float& tHit, Vec3& normal, int& tri) const {
    if (nodes.empty()) return false;
    Vec3 inv(std::abs(d.x) > 1e-9f ? 1.0f / d.x : 1e9f,
             std::abs(d.y) > 1e-9f ? 1.0f / d.y : 1e9f,
             std::abs(d.z) > 1e-9f ? 1.0f / d.z : 1e9f);
    float tn;
    if (!rayBox(o, inv, bmin, bmax, maxDist, tn)) return false;
    int stack[64];
    int sp = 0;
    stack[sp++] = 0;
    float best = maxDist;
    bool hit = false;
    while (sp > 0) {
        const Node& n = nodes[size_t(stack[--sp])];
        float tbox;
        if (!rayBox(o, inv, n.mn, n.mx, best, tbox)) continue;
        if (n.count == 0) {
            if (n.left >= 0) stack[sp++] = n.left;
            if (n.right >= 0 && sp < 64) stack[sp++] = n.right;
            continue;
        }
        for (int i = 0; i < n.count; ++i) {
            uint32_t ti = triOrder[size_t(n.first + i)];
            const Vec3& a = verts[tris[size_t(ti) * 3]];
            const Vec3& b = verts[tris[size_t(ti) * 3 + 1]];
            const Vec3& c = verts[tris[size_t(ti) * 3 + 2]];
            float t;
            if (!rayTri(o, d, a, b, c, t) || t > best) continue;
            best = t; hit = true; tHit = t; normal = triNormals[size_t(ti)]; tri = int(ti);
        }
    }
    return hit;
}

bool TriMesh::closest(const Vec3& p, float maxDist, Vec3& cp, Vec3& n, float& sd) const {
    if (nodes.empty()) return false;
    float best2 = maxDist > 0.0f ? maxDist * maxDist : 1e30f;
    bool found = false;
    Vec3 bestN(0, 1, 0);
    int stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = nodes[size_t(stack[--sp])];
        Vec3 q(clampf(p.x, nd.mn.x, nd.mx.x), clampf(p.y, nd.mn.y, nd.mx.y), clampf(p.z, nd.mn.z, nd.mx.z));
        float dd = glm::dot(p - q, p - q);
        if (dd > best2) continue;
        if (nd.count == 0) {
            if (nd.left >= 0) stack[sp++] = nd.left;
            if (nd.right >= 0 && sp < 64) stack[sp++] = nd.right;
            continue;
        }
        for (int i = 0; i < nd.count; ++i) {
            uint32_t ti = triOrder[size_t(nd.first + i)];
            const Vec3& a = verts[tris[size_t(ti) * 3]];
            const Vec3& b = verts[tris[size_t(ti) * 3 + 1]];
            const Vec3& c = verts[tris[size_t(ti) * 3 + 2]];
            Vec3 q2 = closestOnTriangle(p, a, b, c);
            float d2 = glm::dot(p - q2, p - q2);
            if (d2 < best2) { best2 = d2; cp = q2; bestN = triNormals[size_t(ti)]; found = true; }
        }
    }
    if (!found) return false;
    sd = glm::dot(p - cp, bestN);
    n = bestN;
    return true;
}

void TriMesh::queryAABB(const Vec3& mn, const Vec3& mx, std::vector<int>& out) const {
    if (nodes.empty()) return;
    int stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = nodes[size_t(stack[--sp])];
        if (nd.mx.x < mn.x || nd.mn.x > mx.x) continue;
        if (nd.mx.y < mn.y || nd.mn.y > mx.y) continue;
        if (nd.mx.z < mn.z || nd.mn.z > mx.z) continue;
        if (nd.count == 0) {
            if (nd.left >= 0) stack[sp++] = nd.left;
            if (nd.right >= 0 && sp < 64) stack[sp++] = nd.right;
            continue;
        }
        for (int i = 0; i < nd.count; ++i) out.push_back(int(triOrder[size_t(nd.first + i)]));
    }
}

float TriMesh::signedVolume() const {
    double vol = 0.0;
    for (size_t t = 0; t < triangleCount(); ++t) {
        const Vec3& a = verts[tris[t * 3]];
        const Vec3& b = verts[tris[t * 3 + 1]];
        const Vec3& c = verts[tris[t * 3 + 2]];
        vol += double(glm::dot(a, glm::cross(b, c))) / 6.0;
    }
    return float(vol);
}

bool computeMeshMassProps(const TriMesh& m, Vec3& centroid, float& volume, Mat3& inertiaUnit) {
    centroid = Vec3(0); volume = 0.0f; inertiaUnit = Mat3(0.0f);

    if (m.empty()) return false;
    double vol = 0.0;
    Vec3 csum(0);
    Mat3 cov(0.0f);
    for (size_t t = 0; t < m.triangleCount(); ++t) {
        const Vec3& a = m.verts[m.tris[t * 3]];
        const Vec3& b = m.verts[m.tris[t * 3 + 1]];
        const Vec3& c = m.verts[m.tris[t * 3 + 2]];
        double vt = double(glm::dot(a, glm::cross(b, c))) / 6.0;
        if (vt == 0.0) continue;
        vol += vt;
        csum += (a + b + c) * float(vt) * 0.25f;
        // Second moment of the tetrahedron (0, a, b, c): V/20 * (sum vi vi^T + s s^T).
        Vec3 sv = a + b + c;
        float k = float(vt) / 20.0f;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                cov[i][j] += k * (a[i] * a[j] + b[i] * b[j] + c[i] * c[j] + sv[i] * sv[j]);
    }
    if (std::abs(vol) < 1e-9) return false;
    volume = float(vol);
    centroid = csum / volume;
    const float tr = cov[0][0] + cov[1][1] + cov[2][2];
    Mat3 I0 = -cov;
    I0[0][0] += tr; I0[1][1] += tr; I0[2][2] += tr;
    // Shift the inertia from the mesh origin to the centroid (parallel axis theorem).
    float rr = glm::dot(centroid, centroid);
    Mat3 shift = (rr * Mat3(1.0f) - Mat3(glm::outerProduct(centroid, centroid))) * volume;
    Mat3 I = I0 - shift;
    inertiaUnit = I / volume;
    return true;
}

TriMesh buildBoxMesh(const Vec3& size, int subdiv) {
    // A box surface as a regular grid on each of the six faces: the face vertices double as
    // collision probes, so a thin static post still has vertices inside a large body that
    // rests on it.
    const int n = std::max(1, std::min(8, subdiv));
    std::vector<Vec3> V, N;
    std::vector<uint32_t> I;
    const Vec3 h = size * 0.5f;
    auto face = [&](const Vec3& origin, const Vec3& du, const Vec3& dv, const Vec3& nrm) {
        uint32_t base = uint32_t(V.size());
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) {
                V.push_back(origin + du * (float(i) / float(n)) + dv * (float(j) / float(n)));
                N.push_back(nrm);
            }
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                uint32_t a = base + uint32_t(j * (n + 1) + i);
                uint32_t b = a + 1;
                uint32_t c = a + uint32_t(n + 1);
                uint32_t d = c + 1;
                I.push_back(a); I.push_back(b); I.push_back(d);
                I.push_back(a); I.push_back(d); I.push_back(c);
            }
    };
    face(Vec3(-h.x, -h.y,  h.z), Vec3(2 * h.x, 0, 0), Vec3(0, 2 * h.y, 0), Vec3(0, 0, 1));
    face(Vec3( h.x, -h.y, -h.z), Vec3(-2 * h.x, 0, 0), Vec3(0, 2 * h.y, 0), Vec3(0, 0, -1));
    face(Vec3( h.x, -h.y,  h.z), Vec3(0, 0, -2 * h.z), Vec3(0, 2 * h.y, 0), Vec3(1, 0, 0));
    face(Vec3(-h.x, -h.y, -h.z), Vec3(0, 0, 2 * h.z), Vec3(0, 2 * h.y, 0), Vec3(-1, 0, 0));
    face(Vec3(-h.x,  h.y,  h.z), Vec3(2 * h.x, 0, 0), Vec3(0, 0, -2 * h.z), Vec3(0, 1, 0));
    face(Vec3(-h.x, -h.y, -h.z), Vec3(2 * h.x, 0, 0), Vec3(0, 0, 2 * h.z), Vec3(0, -1, 0));
    TriMesh mesh;
    mesh.build(std::move(V), std::move(N), std::move(I), 256);
    return mesh;
}

namespace {
std::map<std::string, std::shared_ptr<const TriMesh>>& triMeshCache() {
    static std::map<std::string, std::shared_ptr<const TriMesh>> cache;
    return cache;
}
}

std::shared_ptr<const TriMesh> sharedTriMesh(const std::string& modelName, int probeBudget) {
    auto& cache = triMeshCache();
    auto it = cache.find(modelName);
    if (it != cache.end()) return it->second;
    std::shared_ptr<const TriMesh> out;
    const Model* m = g_modelManager ? g_modelManager->load(modelName) : nullptr;
    if (m && !m->submeshes.empty()) {
        auto mesh = std::make_shared<TriMesh>();
        *mesh = buildMeshFromModel(*m, true, probeBudget);
        if (!mesh->empty()) out = mesh;
    }
    cache[modelName] = out;
    return out;
}

size_t sharedTriMeshCount() {
    size_t n = 0;
    for (auto& kv : triMeshCache()) if (kv.second) n++;
    return n;
}

TriMesh buildMeshFromModel(const Model& m, bool skipFoliage, int probeBudget) {
    std::vector<Vec3> V, N;
    std::vector<uint32_t> I;
    for (const auto& sm : m.submeshes) {
        if (skipFoliage && isFoliageTexture(sm.texture)) continue;
        if (sm.verts.size() < 3) continue;
        // The model loader expands indexed submeshes into flat triangle lists: verts[i] is
        // vertex i of triangle i/3.  Read the authored positions and normals in that order.
        uint32_t base = uint32_t(V.size());
        for (const auto& v : sm.verts) { V.push_back(v.pos); N.push_back(v.normal); }
        if (!sm.indices.empty() && sm.indices.size() != sm.verts.size()) {
            for (uint32_t k = 0; k < uint32_t(sm.indices.size()); ++k) I.push_back(base + sm.indices[k]);
        } else {
            for (uint32_t k = 0; k + 2 < uint32_t(sm.verts.size()); k += 3) {
                I.push_back(base + k); I.push_back(base + k + 1); I.push_back(base + k + 2);
            }
        }
    }
    TriMesh mesh;
    mesh.build(std::move(V), std::move(N), std::move(I), probeBudget);
    return mesh;
}

} // namespace enc
