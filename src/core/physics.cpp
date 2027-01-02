#include "physics.hpp"
#include "log.hpp"
#include "globals.hpp"
#include <algorithm>

namespace enc {

// -----------------------------------------------------------------------------------------
// Solver tuning
// -----------------------------------------------------------------------------------------
namespace {

constexpr float kSlop = 0.004f;          // allowed resting penetration (m)
constexpr float kPositionCorrection = 0.35f;   // share of the penetration removed per substep
constexpr float kRestThreshold = 0.9f;   // minimum closing speed that bounces (m/s)
constexpr float kContactEps = 0.002f;    // a contact is kept while the gap is smaller than this
constexpr float kFaceContactTol = 0.015f;// second/third manifold points within this depth of the deepest
constexpr int   kIterations = 10;        // sequential-impulse iterations per substep
constexpr float kSleepLinear = 0.08f;    // m/s below which a resting body may fall asleep
constexpr float kSleepAngular = 0.30f;   // rad/s
constexpr float kSleepTime = 0.5f;       // seconds of stillness before sleeping

// Rolling resistance: a sphere or a lying cylinder loses spin while it touches the ground,
// otherwise it rolls on a flat floor forever (no contact friction can stop pure rolling).
// Applied to the rolling component only: a ball skidding over a floor (spin != v / r) is
// braked by contact friction, while a ball that rolls cleanly (spin == v / r) is braked
// here - the two together bring a ball to a stop in ~2 s instead of ~30 s of creeping.
constexpr float kRollSphere = 0.55f;
constexpr float kRollCylinder = 0.75f;

inline Vec3 anyPerp(const Vec3& n) {
    Vec3 a = std::abs(n.x) < 0.8f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
    Vec3 p = glm::cross(n, a);
    float l = glm::length(p);
    return l > 1e-6f ? p / l : Vec3(0, 0, 1);
}

// An oriented box: centre, half extents, rotation (columns are the local axes in world space).
struct OBB {
    Vec3 c{0}, e{0.5f};
    Mat3 R{1.0f};
};

inline OBB boxOf(const RigidBody& b) {
    OBB o;
    o.c = b.com();
    o.e = b.halfExtents;
    o.R = b.rotationMatrix();
    return o;
}

inline OBB aabbOBB(const AABB& box) {
    OBB o;
    o.c = (box.min + box.max) * 0.5f;
    o.e = (box.max - box.min) * 0.5f;
    o.R = Mat3(1.0f);
    return o;
}

// Closest points between two segments [p1,q1] and [p2,q2]; returns the parameters s,t.
inline void closestSegSeg(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2,
                          Vec3& c1, Vec3& c2) {
    Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-9f && e <= 1e-9f) { c1 = p1; c2 = p2; return; }
    if (a <= 1e-9f) {
        s = 0.0f; t = clampf(f / e, 0.0f, 1.0f);
    } else {
        float c = glm::dot(d1, r);
        if (e <= 1e-9f) {
            t = 0.0f; s = clampf(-c / a, 0.0f, 1.0f);
        } else {
            float b = glm::dot(d1, d2);
            float denom = a * e - b * b;
            if (denom > 1e-9f) s = clampf((b * f - c * e) / denom, 0.0f, 1.0f);
            else s = 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = clampf(-c / a, 0.0f, 1.0f); }
            else if (t > 1.0f) { t = 1.0f; s = clampf((b - c) / a, 0.0f, 1.0f); }
        }
    }
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
}

// ----------------------------------------------------------------------------------------
// Box vs box.  Separating-axis test over the 15 axes decides the contact normal; the
// manifold is built from the vertices that actually penetrate the other box.  Vertex
// clipping was tried first and is a fragile fit for a resting box on a floor: a box tilted
// about two axes produced one clipped point (or a zero-area sliver), so the box balanced on
// a point, gained spin from every contact and skated away.  Vertices are robust: a flat
// box on the floor gives its four lower corners (a real support polygon), an edge-on box
// gives two, a corner gives one - and a box that should tip over gets the torque to do it.
// ----------------------------------------------------------------------------------------
int obbContact(const OBB& A, const OBB& B, Vec3& n, Vec3 pts[4], float depth[4]) {
    const Vec3 ax[3] = {A.R[0], A.R[1], A.R[2]};
    const Vec3 bx[3] = {B.R[0], B.R[1], B.R[2]};
    float Rm[3][3], AbsR[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            Rm[i][j] = glm::dot(ax[i], bx[j]);
            AbsR[i][j] = std::abs(Rm[i][j]) + 1e-5f;
        }
    const Vec3 d = B.c - A.c;
    const float tA[3] = {glm::dot(d, ax[0]), glm::dot(d, ax[1]), glm::dot(d, ax[2])};
    const float tB[3] = {glm::dot(d, bx[0]), glm::dot(d, bx[1]), glm::dot(d, bx[2])};

    float bestScore = 1e30f;
    Vec3 bestAxis(0, 1, 0);
    for (int i = 0; i < 3; ++i) {
        float ra = A.e[i];
        float rb = B.e[0] * AbsR[i][0] + B.e[1] * AbsR[i][1] + B.e[2] * AbsR[i][2];
        float overlap = ra + rb - std::abs(tA[i]);
        if (overlap <= 0.0f) return 0;
        if (overlap < bestScore) { bestScore = overlap; bestAxis = ax[i]; }
    }
    for (int j = 0; j < 3; ++j) {
        float ra = A.e[0] * AbsR[0][j] + A.e[1] * AbsR[1][j] + A.e[2] * AbsR[2][j];
        float rb = B.e[j];
        float overlap = ra + rb - std::abs(tB[j]);
        if (overlap <= 0.0f) return 0;
        if (overlap < bestScore) { bestScore = overlap; bestAxis = bx[j]; }
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            Vec3 axis = glm::cross(ax[i], bx[j]);
            float len = glm::length(axis);
            if (len < 1e-4f) continue;              // parallel edges are covered by the face axes
            axis /= len;
            float ra = 0, rb = 0;
            for (int k = 0; k < 3; ++k) {
                ra += A.e[k] * std::abs(glm::dot(ax[k], axis));
                rb += B.e[k] * std::abs(glm::dot(bx[k], axis));
            }
            float overlap = ra + rb - std::abs(glm::dot(d, axis));
            if (overlap <= 0.0f) return 0;
            // A tiny preference for face axes keeps a resting box on its face stable when an
            // edge axis is almost equally deep.
            float score = overlap * 1.05f + 0.0005f;
            if (score < bestScore) { bestScore = score; bestAxis = axis; }
        }
    if (glm::dot(bestAxis, d) < 0.0f) bestAxis = -bestAxis;
    n = bestAxis;

    // Collect the vertices of each box that lie inside the other box and measure how deep
    // they are along the contact normal.
    struct Corner { Vec3 p; float pen; };
    Corner cand[16];
    int nc = 0;
    auto extentAlong = [&](const OBB& o) {
        return o.e.x * std::abs(glm::dot(o.R[0], n)) +
               o.e.y * std::abs(glm::dot(o.R[1], n)) +
               o.e.z * std::abs(glm::dot(o.R[2], n));
    };
    auto collect = [&](const OBB& self, const OBB& other, bool flip) {
        const float otherExt = extentAlong(other);
        const float faceNear = flip ? (glm::dot(other.c, n) - otherExt)   // face of B facing A
                                    : (glm::dot(other.c, n) + otherExt);  // face of A facing B
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
                for (int sz = -1; sz <= 1; sz += 2) {
                    Vec3 p = self.c + self.R[0] * (self.e.x * sx) + self.R[1] * (self.e.y * sy) + self.R[2] * (self.e.z * sz);
                    Vec3 local = glm::transpose(other.R) * (p - other.c);
                    if (std::abs(local.x) > other.e.x + kContactEps) continue;
                    if (std::abs(local.y) > other.e.y + kContactEps) continue;
                    if (std::abs(local.z) > other.e.z + kContactEps) continue;
                    const float pn = glm::dot(p, n);
                    float pen = flip ? (pn - faceNear) : (faceNear - pn);
                    if (pen < -kContactEps) continue;
                    if (nc < 16) cand[nc++] = {p, std::max(0.0f, pen)};
                }
    };
    // Vertices of A inside B: they are pushed out along -n (towards A).
    collect(A, B, true);
    // Vertices of B inside A: they are pushed out along +n.
    collect(B, A, false);

    if (nc == 0) {
        // No vertex is inside the other box.  That happens in the edge/edge case where two
        // boxes cross without either corner entering the other.  Fall back to the deepest
        // support point of each box along the normal.
        Vec3 pA = A.c, pB = B.c;
        for (int k = 0; k < 3; ++k) {
            pA += ax[k] * (A.e[k] * (glm::dot(ax[k], n) >= 0.0f ? 1.0f : -1.0f));
            pB -= bx[k] * (B.e[k] * (glm::dot(bx[k], n) >= 0.0f ? 1.0f : -1.0f));
        }
        Vec3 c1, c2;
        closestSegSeg(pA, pA, pB, pB, c1, c2);
        pts[0] = (c1 + c2) * 0.5f;
        float ra = 0.0f, rb = 0.0f;
        for (int k = 0; k < 3; ++k) {
            ra += A.e[k] * std::abs(glm::dot(ax[k], n));
            rb += B.e[k] * std::abs(glm::dot(bx[k], n));
        }
        depth[0] = std::max(0.0f, ra + rb - std::abs(glm::dot(d, n)));
        return 1;
    }

    // Keep the deepest vertices, up to four.  Vertices deeper than the deepest minus a
    // tolerance form the support manifold; outliers (a corner touching while the rest of the
    // face is clear) are dropped so the contact set stays on one plane.
    std::sort(cand, cand + nc, [](const Corner& a, const Corner& b) { return a.pen > b.pen; });
    const float maxPen = cand[0].pen;
    int outCount = 0;
    for (int i = 0; i < nc && outCount < 4; ++i) {
        if (outCount > 0 && cand[i].pen < maxPen - kFaceContactTol * 4.0f) break;
        pts[outCount] = cand[i].p;
        depth[outCount] = cand[i].pen;
        outCount++;
    }
    return outCount;
}

// Sphere vs AABB: normal points out of the box towards the sphere, `pt` is the contact
// point on the box surface, `depth` the penetration.
bool sphereAABB(const Vec3& c, float r, const AABB& box, Vec3& n, Vec3& pt, float& depth) {
    Vec3 q(clampf(c.x, box.min.x, box.max.x),
           clampf(c.y, box.min.y, box.max.y),
           clampf(c.z, box.min.z, box.max.z));
    Vec3 d = c - q;
    float d2 = glm::dot(d, d);
    if (d2 > r * r) return false;
    if (d2 > 1e-10f) {
        float dist = std::sqrt(d2);
        n = d / dist;
        depth = r - dist;
        pt = q;
    } else {
        float pen[6] = {c.x + r - box.min.x, box.max.x - (c.x - r),
                        c.y + r - box.min.y, box.max.y - (c.y - r),
                        c.z + r - box.min.z, box.max.z - (c.z - r)};
        int best = 0;
        for (int i = 1; i < 6; ++i) if (pen[i] < pen[best]) best = i;
        static const Vec3 dirs[6] = {Vec3(-1,0,0), Vec3(1,0,0), Vec3(0,-1,0), Vec3(0,1,0), Vec3(0,0,-1), Vec3(0,0,1)};
        n = dirs[best];
        depth = pen[best];
        pt = c - n * r;
    }
    return depth > 0.0f;
}

// Sphere vs oriented box.  `n` = unit vector from the box towards the sphere.
bool sphereOBB(const Vec3& c, float r, const OBB& b, Vec3& n, Vec3& pt, float& depth) {
    Vec3 local = glm::transpose(b.R) * (c - b.c);
    Vec3 cl(clampf(local.x, -b.e.x, b.e.x), clampf(local.y, -b.e.y, b.e.y), clampf(local.z, -b.e.z, b.e.z));
    Vec3 diff = local - cl;
    float d2 = glm::dot(diff, diff);
    if (d2 > r * r) return false;
    if (d2 > 1e-10f) {
        float dist = std::sqrt(d2);
        Vec3 nl = diff / dist;
        n = b.R * nl;
        depth = r - dist;
        pt = b.c + b.R * cl;
    } else {
        // Centre inside the box: leave through the nearest face.
        float dx = b.e.x - std::abs(local.x);
        float dy = b.e.y - std::abs(local.y);
        float dz = b.e.z - std::abs(local.z);
        Vec3 nl(0, local.y >= 0.0f ? 1.0f : -1.0f, 0);
        float pen = dy;
        if (dx < pen) { pen = dx; nl = Vec3(local.x >= 0.0f ? 1.0f : -1.0f, 0, 0); }
        if (dz < pen) { pen = dz; nl = Vec3(0, 0, local.z >= 0.0f ? 1.0f : -1.0f); }
        n = b.R * nl;
        depth = pen + r;
        pt = b.c + b.R * cl;
    }
    return depth > 0.0f;
}


} // namespace

// ---------------------------------------------------------------------------------------
// Mesh collision helpers
// ---------------------------------------------------------------------------------------
namespace {

// A candidate contact collected from a probe before it is filtered into the manifold.
struct ProbeHit {
    Vec3 point;
    Vec3 normal;     // from A to B (the solver convention)
    float depth;
};

// Keeps up to `maxCount` deepest hits that are at least `minSep` apart; the accepted points
// form a support patch, which is what keeps a gun or a crate from balancing on one vertex.
inline void selectProbeHits(std::vector<ProbeHit>& hits, int maxCount, float minSep) {
    if (hits.empty()) return;
    std::sort(hits.begin(), hits.end(), [](const ProbeHit& a, const ProbeHit& b) { return a.depth > b.depth; });
    const float maxDepth = hits[0].depth;
    int accepted = 0;
    ProbeHit sel[8];
    for (auto& h : hits) {
        if (accepted >= maxCount) break;
        if (accepted > 0 && h.depth < maxDepth - 0.03f) break;
        bool clash = false;
        for (int i = 0; i < accepted; ++i) {
            Vec3 d = sel[i].point - h.point;
            if (glm::dot(d, d) < minSep * minSep) { clash = true; break; }
        }
        if (clash) continue;
        sel[accepted++] = h;
    }
    // The caller appends through addContact; store the selection back in hits[0..accepted).
    for (int i = 0; i < accepted; ++i) hits[size_t(i)] = sel[i];
    hits.resize(size_t(accepted));
}

// Sylvester's criterion: a symmetric 3x3 is positive definite when all leading principal
// minors are positive.  An inertia tensor from a mesh with inconsistent winding (a few
// flipped triangles) can come out indefinite; using it flips the sign of angular impulses
// and blows the body up, so such a tensor is rejected.
inline bool symmetricPositiveDefinite(const Mat3& m) {
    const float m1 = m[0][0];
    const float m2 = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    const float m3 = glm::determinant(m);
    return m1 > 1e-12f && m2 > 1e-12f && m3 > 1e-12f;
}

// Oriented-box SAT overlap for the mesh-mesh broadphase: two crossing rifles overlap in AABB
// space far more often than their actual boxes overlap.  Uses the 3+3 face axes and the
// corner-region test; enough to reject ~all false positives.
inline bool obbOverlap(const Vec3& ca, const Mat3& Ra, const Vec3& ha,
                       const Vec3& cb, const Mat3& Rb, const Vec3& hb) {
    Vec3 d = cb - ca;
    const Vec3 axesA[3] = {Ra[0], Ra[1], Ra[2]};
    const Vec3 axesB[3] = {Rb[0], Rb[1], Rb[2]};
    auto separated = [&](const Vec3& axis) {
        float ra = ha.x * std::abs(glm::dot(axis, axesA[0])) + ha.y * std::abs(glm::dot(axis, axesA[1])) + ha.z * std::abs(glm::dot(axis, axesA[2]));
        float rb = hb.x * std::abs(glm::dot(axis, axesB[0])) + hb.y * std::abs(glm::dot(axis, axesB[1])) + hb.z * std::abs(glm::dot(axis, axesB[2]));
        return std::abs(glm::dot(d, axis)) > ra + rb;
    };
    for (int i = 0; i < 3; ++i) if (separated(axesA[i])) return false;
    for (int i = 0; i < 3; ++i) if (separated(axesB[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            Vec3 axis = glm::cross(axesA[i], axesB[j]);
            float l = glm::length(axis);
            if (l < 1e-5f) continue;
            if (separated(axis / l)) return false;
        }
    return true;
}

// Axis/shape description of a primitive collider in a world position (used for static boxes
// too: a static AABB is just an oriented box with an identity rotation).
struct PrimShape {
    BodyShape shape = BodyShape::Box;
    Vec3 c{0};
    Vec3 he{0.5f};
    float radius = 0.5f;
    Mat3 R{1.0f};
};

inline PrimShape primOf(const RigidBody& b) {
    PrimShape p;
    p.shape = b.shape;
    p.c = b.com();
    p.he = b.halfExtents;
    p.radius = b.radius;
    p.R = b.rotationMatrix();
    return p;
}

inline PrimShape primOfBox(const AABB& box) {
    PrimShape p;
    p.shape = BodyShape::Box;
    p.c = (box.min + box.max) * 0.5f;
    p.he = (box.max - box.min) * 0.5f;
    p.R = Mat3(1.0f);
    return p;
}

// Pushes a world-space point out of an oriented box / sphere / cylinder shape.  Returns
// true when the point penetrates; `outDir` is the direction that moves the POINT out of the
// shape, `outPoint` the nearest surface point and `depth` the penetration distance.
bool pointOutOfPrim(const PrimShape& s, const Vec3& p, Vec3& outPoint, Vec3& outDir, float& depth) {
    const Mat3& R = s.R;
    const Vec3& c = s.c;
    if (s.shape == BodyShape::Box) {
        Vec3 l = glm::transpose(R) * (p - c);
        const Vec3& e = s.he;
        float dx = e.x - std::abs(l.x), dy = e.y - std::abs(l.y), dz = e.z - std::abs(l.z);
        if (dx < -kContactEps || dy < -kContactEps || dz < -kContactEps) return false;
        int axis = 0; float pen = dx;
        if (dy < pen) { pen = dy; axis = 1; }
        if (dz < pen) { pen = dz; axis = 2; }
        float sign = l[axis] >= 0.0f ? 1.0f : -1.0f;
        Vec3 nl(0); nl[axis] = sign;
        outDir = R * nl;
        outPoint = c + R * (l - nl * pen);
        depth = pen;
        return depth > -kContactEps;
    }
    if (s.shape == BodyShape::Sphere) {
        Vec3 d = p - c;
        float dist = glm::length(d);
        float r = std::max(s.radius, 1e-4f);
        if (dist > r + kContactEps) return false;
        outDir = dist > 1e-6f ? d / dist : Vec3(0, 1, 0);
        outPoint = c + outDir * r;
        depth = r - dist;
        return depth > -kContactEps;
    }
    if (s.shape == BodyShape::Cylinder) {
        Vec3 l = glm::transpose(R) * (p - c);
        const float h = std::max(s.he.y, 1e-3f);
        const float r = std::max(s.radius, 1e-3f);
        float rho = std::sqrt(l.x * l.x + l.z * l.z);
        float dSide = r - rho;
        float dCap = h - std::abs(l.y);
        if (dSide < -kContactEps || dCap < -kContactEps) return false;
        if (dSide < dCap) {
            Vec3 nl(l.x, 0, l.z);
            float rl = glm::length(nl);
            nl = rl > 1e-6f ? nl / rl : Vec3(1, 0, 0);
            outDir = R * nl;
            outPoint = c + R * (Vec3(nl.x * r, l.y, nl.z * r));
            depth = dSide;
        } else {
            Vec3 nl(0, l.y >= 0.0f ? 1.0f : -1.0f, 0);
            outDir = R * nl;
            outPoint = c + R * (Vec3(l.x, nl.y * h, l.z));
            depth = dCap;
        }
        return depth > -kContactEps;
    }
    return false;
}

inline bool pointOutOfShape(const RigidBody& b, const Vec3& p, Vec3& outPoint, Vec3& outDir, float& depth) {
    return pointOutOfPrim(primOf(b), p, outPoint, outDir, depth);
}

// Surface sample points of a primitive shape: box corners + face centres + edge midpoints,
// sphere poles, cylinder rings.  Spread enough that a wide face resting on small triangles
// produces a real support patch.
void primProbes(const PrimShape& s, std::vector<Vec3>& out) {
    out.clear();
    if (s.shape == BodyShape::Sphere) {
        for (int i = 0; i < 6; ++i) {
            Vec3 d(0); d[i / 2] = (i & 1) ? 1.0f : -1.0f;
            out.push_back(s.c + d * s.radius);
        }
        return;
    }
    if (s.shape == BodyShape::Cylinder) {
        Vec3 ax = s.R[1];
        float al = glm::length(ax);
        ax = al > 1e-6f ? ax / al : Vec3(0, 1, 0);
        Vec3 u = anyPerp(ax), v = glm::cross(ax, u);
        const float h = std::max(s.he.y, 0.01f);
        const float r = std::max(s.radius, 0.01f);
        for (int ring = 0; ring < 3; ++ring) {
            float sy = (ring == 0) ? -h : (ring == 1 ? 0.0f : h);
            for (int k = 0; k < 10; ++k) {
                float ang = float(k) * (6.28318530718f / 10.0f);
                out.push_back(s.c + ax * sy + (u * std::cos(ang) + v * std::sin(ang)) * r);
            }
        }
        return;
    }
    const Vec3& e = s.he;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2)
                out.push_back(s.c + s.R[0] * (e.x * sx) + s.R[1] * (e.y * sy) + s.R[2] * (e.z * sz));
    for (int axis = 0; axis < 3; ++axis)
        for (int sg = -1; sg <= 1; sg += 2)
            out.push_back(s.c + s.R[axis] * (e[axis] * float(sg)));
    for (int a = 0; a < 3; ++a) {
        int b1 = (a + 1) % 3, b2 = (a + 2) % 3;
        for (int s1 = -1; s1 <= 1; s1 += 2)
            for (int s2 = -1; s2 <= 1; s2 += 2)
                out.push_back(s.c + s.R[b1] * (e[b1] * float(s1)) + s.R[b2] * (e[b2] * float(s2)));
    }
}

} // namespace


// Closest point on triangle abc to p (barycentric clamp, same routine the BVH uses).
inline Vec3 q_dummy(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& p) {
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

// ------------------------------------------------------------------ mesh collision
// Generates contact points by testing surface samples of one shape against the actual
// triangles of another (via the mesh BVH closest-point query): probes of the body inside a
// static mesh, static mesh probes inside a primitive body shape, and probes of each body
// inside the other's mesh for body/body pairs.  The signed side of the closest triangle
// decides inside from outside; the triangle's authored outward normal is the contact normal.
namespace {

// World-space surface samples of a primitive shape (mesh bodies use their own probe set:
// the hull support points only, or the full hull + cluster set).
void shapeSurfaceProbes(const RigidBody& b, std::vector<Vec3>& out, bool hullOnly = false) {
    out.clear();
    if (b.shape == BodyShape::Mesh && b.mesh) {
        const Mat4 m = b.transform();
        if (hullOnly) {
            out.reserve(b.mesh->hullIdx.size());
            for (uint32_t i : b.mesh->hullIdx) out.push_back(Vec3(m * Vec4(b.mesh->verts[i], 1.0f)));
        } else {
            out.reserve(b.mesh->probes.size());
            for (const auto& p : b.mesh->probes) out.push_back(Vec3(m * Vec4(p, 1.0f)));
        }
        return;
    }
    const Mat3 R = b.rotationMatrix();
    const Vec3 c = b.com();
    if (b.shape == BodyShape::Sphere) {
        for (int i = 0; i < 6; ++i) {
            Vec3 d(0); d[i / 2] = (i & 1) ? 1.0f : -1.0f;
            out.push_back(c + d * b.radius);
        }
        return;
    }
    if (b.shape == BodyShape::Cylinder) {
        Vec3 ax = R[1];
        float al = glm::length(ax);
        ax = al > 1e-6f ? ax / al : Vec3(0, 1, 0);
        Vec3 u = anyPerp(ax), v = glm::cross(ax, u);
        const float h = std::max(b.halfExtents.y, 0.01f);
        const float r = std::max(b.radius, 0.01f);
        for (int ring = 0; ring < 3; ++ring) {
            float s = (ring == 0) ? -h : (ring == 1 ? 0.0f : h);
            for (int k = 0; k < 10; ++k) {
                float ang = float(k) * (6.28318530718f / 10.0f);
                out.push_back(c + ax * s + (u * std::cos(ang) + v * std::sin(ang)) * r);
            }
        }
        return;
    }
    // Box: corners (support polygon), face centres (wide faces resting on small triangles)
    // and edge midpoints (boxes resting on a rail or a barrel's rim).
    const Vec3& e = b.halfExtents;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2)
                out.push_back(c + R[0] * (e.x * sx) + R[1] * (e.y * sy) + R[2] * (e.z * sz));
    for (int axis = 0; axis < 3; ++axis)
        for (int s = -1; s <= 1; s += 2) {
            Vec3 p = c;
            p += R[axis] * (e[axis] * float(s));
            out.push_back(p);
        }
    for (int a = 0; a < 3; ++a) {
        int b1 = (a + 1) % 3, b2 = (a + 2) % 3;
        for (int s1 = -1; s1 <= 1; s1 += 2)
            for (int s2 = -1; s2 <= 1; s2 += 2)
                out.push_back(c + R[b1] * (e[b1] * float(s1)) + R[b2] * (e[b2] * float(s2)));
    }
}

// World AABB of a body: mesh bodies use the transformed mesh bounds (their com may sit off
// the bounding-box centre), primitives the centre + world half extents.
AABB bodyAABB(const RigidBody& b, float grow) {
    AABB out;
    if (b.shape == BodyShape::Mesh && b.mesh) {
        const Mat4 m = b.transform();
        out.min = Vec3(1e9f); out.max = Vec3(-1e9f);
        for (int c = 0; c < 8; ++c) {
            Vec3 p((c & 1) ? b.mesh->bmax.x : b.mesh->bmin.x, (c & 2) ? b.mesh->bmax.y : b.mesh->bmin.y,
                   (c & 4) ? b.mesh->bmax.z : b.mesh->bmin.z);
            Vec3 w = Vec3(m * Vec4(p, 1.0f));
            out.min = glm::min(out.min, w); out.max = glm::max(out.max, w);
        }
        out.min -= Vec3(grow); out.max += Vec3(grow);
        return out;
    }
    Vec3 he = b.worldHalfExtents() + Vec3(grow);
    Vec3 c = b.com();
    out.min = c - he; out.max = c + he;
    return out;
}

} // namespace

// Body (any shape) vs one static triangle-mesh instance.
void PhysicsWorld::collideBodyMeshInstance(int bi, const StaticMesh& sm) {
    RigidBody& b = bodies_[size_t(bi)];
    if (!sm.mesh || sm.mesh->empty()) return;
    const Mat4& xf = sm.xform;
    const Mat4& inv = sm.invXform;
    const Mat3 Nmat = glm::transpose(glm::mat3(inv));   // world -> normal space for the mesh
    const float invScale = 1.0f / std::max(sm.scale, 1e-4f);
    const float eps = 0.008f;                           // surface tolerance, world units
    const float reach = 0.35f;                          // how deep inside a solid a probe may be

    std::vector<ProbeHit> hits;
    hits.reserve(16);

    // ---- pass A: body surface probes against the mesh ----
    if (b.shape == BodyShape::Sphere) {
        // Exact sphere query: the nearest triangle to the centre gives the distance and the
        // outward side (sd > 0 outside, sd < 0 inside).
        const Vec3 lc = Vec3(inv * Vec4(b.com(), 1.0f));
        const float rLocal = std::max(b.radius, 0.001f) * invScale;
        Vec3 lq, ln; float lsd;
        if (sm.mesh->closest(lc, rLocal + reach * invScale, lq, ln, lsd)) {
            const float dist = glm::length(lc - lq);
            const float pen = rLocal - (lsd < 0.0f ? -dist : dist);
            if (pen > -eps * invScale) {
                Vec3 nW = Nmat * ln;
                float nl = glm::length(nW);
                if (nl > 1e-9f) nW /= nl;
                ProbeHit h;
                h.point = Vec3(xf * Vec4(lq, 1.0f));
                h.normal = nW;                       // push the body out along +n
                h.depth = std::max(0.0f, pen * sm.scale);
                hits.push_back(h);
            }
        }
    } else {
        std::vector<Vec3> probes;
        shapeSurfaceProbes(b, probes, true);           // hull support points
        for (const Vec3& wp : probes) {
            // Only probes within the instance's reach can touch it.
            if (wp.x < sm.box.min.x - reach || wp.x > sm.box.max.x + reach ||
                wp.y < sm.box.min.y - reach || wp.y > sm.box.max.y + reach ||
                wp.z < sm.box.min.z - reach || wp.z > sm.box.max.z + reach) continue;
            const Vec3 lp = Vec3(inv * Vec4(wp, 1.0f));
            Vec3 lq, ln; float lsd;
            // BVH closest-point query: O(log T) per probe instead of scanning every
            // triangle of the instance that overlaps the body's AABB.
            if (!sm.mesh->closest(lp, reach * invScale, lq, ln, lsd)) continue;
            if (lsd > eps * invScale) continue;                 // probe is outside the mesh
            Vec3 nW = Nmat * ln;
            float nl = glm::length(nW);
            if (nl > 1e-9f) nW /= nl;
            ProbeHit h;
            h.point = Vec3(xf * Vec4(lq, 1.0f));
            h.normal = nW;
            h.depth = std::max(0.0f, (lsd < 0.0f ? -lsd : 0.0f) * sm.scale);
            hits.push_back(h);
        }
        // ---- pass B: static mesh probes inside the primitive body shape ----
        // Thin scenery (a lamp post, a fence rail, a tree trunk) can sit inside a much larger
        // body shape without any body corner entering it; its own probes, tested against the
        // exact shape, push the body out.
        if (b.shape != BodyShape::Mesh) {
            AABB wb = bodyAABB(b, 0.02f);
            for (const Vec3& mpLocal : sm.mesh->probes) {
                Vec3 w = Vec3(xf * Vec4(mpLocal, 1.0f));
                if (w.x < wb.min.x || w.x > wb.max.x || w.y < wb.min.y || w.y > wb.max.y ||
                    w.z < wb.min.z || w.z > wb.max.z) continue;
                Vec3 q, dir; float depth;
                if (!pointOutOfShape(b, w, q, dir, depth)) continue;
                if (depth < -eps) continue;
                ProbeHit h;
                h.point = w;
                h.normal = -dir;                 // push the body away from the static probe
                h.depth = std::max(0.0f, depth);
                hits.push_back(h);
            }
        }
    }
    if (hits.empty()) return;

    selectProbeHits(hits, 6, 0.025f);
    for (auto& h : hits) addContact(-1, bi, h.point, h.normal, h.depth);
}

void PhysicsWorld::collideBodyStaticMeshes(int bi) {
    if (staticMeshes_.empty()) return;
    RigidBody& b = bodies_[size_t(bi)];
    AABB q = bodyAABB(b, 0.06f);
    gridQueryMeshes(q, meshScratch_);
    for (int idx : meshScratch_) collideBodyMeshInstance(bi, staticMeshes_[size_t(idx)]);
}

// Body vs body where at least one side is a mesh body.  Both directions are tested: the
// probes of A against B's shape/mesh and the probes of B against A's.  The closest triangle
// of a mesh (or the nearest face of a primitive) gives the contact normal; a mesh's authored
// outward normal defines which side is inside.
void PhysicsWorld::collideMeshPair(int ia, int ib) {
    RigidBody& A = bodies_[size_t(ia)];
    RigidBody& B = bodies_[size_t(ib)];
    const float eps = 0.008f;
    std::vector<ProbeHit> hits;
    hits.reserve(16);
    // Wide reject: if the two bounding spheres do not touch there is nothing to do, even if
    // the AABBs overlap (two crossing rifles' AABBs overlap deeply, their shapes do not).
    {
        Vec3 d = A.com() - B.com();
        float r = std::max(A.supportRadius(), 0.02f) + std::max(B.supportRadius(), 0.02f);
        if (glm::dot(d, d) > r * r) return;
    }
    // Tighter: oriented-bounds SAT reject (mesh bodies are long and thin; their AABBs
    // overlap for pairs whose actual volumes are metres apart).
    if (A.shape == BodyShape::Mesh && A.mesh && B.shape == BodyShape::Mesh && B.mesh) {
        const Mat3 Ra = A.rotationMatrix(), Rb = B.rotationMatrix();
        const Vec3 ca = A.pos + Ra * ((A.mesh->bmin + A.mesh->bmax) * 0.5f);
        const Vec3 cb = B.pos + Rb * ((B.mesh->bmin + B.mesh->bmax) * 0.5f);
        const Vec3 ha = (A.mesh->bmax - A.mesh->bmin) * 0.5f + Vec3(0.01f);
        const Vec3 hb = (B.mesh->bmax - B.mesh->bmin) * 0.5f + Vec3(0.01f);
        if (!obbOverlap(ca, Ra, ha, cb, Rb, hb)) return;
    }

    auto meshXformOf = [](const RigidBody& r) { return r.transform(); };

    // Contact from A's probes against B.  `normal` in the solver points from A to B.
    static thread_local std::vector<Vec3> probes;
    static thread_local std::vector<Vec3> kept;
    auto probesOfAIntoB = [&](bool aIsProbe) {
        const RigidBody& P = aIsProbe ? A : B;      // probe owner
        const RigidBody& T = aIsProbe ? B : A;      // target
        probes.clear();
        if (P.shape == BodyShape::Sphere) {
            probes.push_back(P.com());
        } else if (P.shape == BodyShape::Mesh && P.mesh) {
            shapeSurfaceProbes(P, probes, true);
        } else {
            shapeSurfaceProbes(P, probes);
        }
        // Only probes near the target can touch it: prefilter by the target's world AABB.
        const AABB ta = bodyAABB(T, 0.16f);
        {
            kept.clear();
            kept.reserve(probes.size());
            for (const Vec3& p : probes)
                if (p.x >= ta.min.x && p.x <= ta.max.x && p.y >= ta.min.y && p.y <= ta.max.y &&
                    p.z >= ta.min.z && p.z <= ta.max.z) kept.push_back(p);
            probes.swap(kept);
        }
        if (probes.empty()) return;
        if (T.shape == BodyShape::Mesh && T.mesh) {
            const Mat4 xf = meshXformOf(T);
            const Mat4 inv = glm::inverse(xf);
            const Mat3 Nmat = glm::transpose(glm::mat3(inv));
            const float invScale = 1.0f / std::max(std::cbrt(std::abs(glm::determinant(glm::mat3(xf)))), 1e-4f);
            for (const Vec3& wp : probes) {
                const Vec3 lp = Vec3(inv * Vec4(wp, 1.0f));
                // Tight reject in the TARGET's own space: a rotated rifle's world AABB is
                // much larger than its box, so only probes inside the target's local bounds
                // (plus the contact tolerance) can produce a contact.
                const float lmar = (0.03f + eps) * invScale;
                if (lp.x < T.mesh->bmin.x - lmar || lp.x > T.mesh->bmax.x + lmar ||
                    lp.y < T.mesh->bmin.y - lmar || lp.y > T.mesh->bmax.y + lmar ||
                    lp.z < T.mesh->bmin.z - lmar || lp.z > T.mesh->bmax.z + lmar) continue;
                if (P.shape == BodyShape::Sphere) {
                    // Exact sphere-vs-mesh: distance from the centre to the nearest triangle.
                    Vec3 lq, ln; float lsd;
                    const float rLocal = std::max(P.radius, 0.001f) * invScale;
                    if (!T.mesh->closest(lp, rLocal + 0.35f * invScale, lq, ln, lsd)) continue;
                    const float dist = glm::length(lp - lq);
                    const float pen = rLocal - (lsd < 0.0f ? -dist : dist);
                    if (pen < -eps * invScale) continue;
                    Vec3 nW = Nmat * ln;
                    float nl = glm::length(nW);
                    if (nl > 1e-9f) nW /= nl;
                    Vec3 qw = Vec3(xf * Vec4(lq, 1.0f));
                    ProbeHit h;
                    h.point = qw;
                    // Sphere's centre pushed out along +nW: if the sphere is A, A->B normal is -nW.
                    h.normal = aIsProbe ? -nW : nW;
                    h.depth = std::max(0.0f, pen / invScale);
                    hits.push_back(h);
                    continue;
                }
                Vec3 lq, ln; float lsd;
                if (!T.mesh->closest(lp, 0.14f * invScale, lq, ln, lsd)) continue;
                if (lsd > eps * invScale) continue;            // probe is outside the solid
                Vec3 nW = Nmat * ln;
                float nl = glm::length(nW);
                if (nl > 1e-9f) nW /= nl;
                ProbeHit h;
                h.point = Vec3(xf * Vec4(lq, 1.0f));
                // Out of T is +nW.  T is pushed along -nW and P along +nW:
                // if P is A: A pushed by +nW means the A->B normal is -nW (A gets -J n = +J nW).
                // if P is B: B pushed by +nW means normal from A to B is +nW.
                h.normal = aIsProbe ? -nW : nW;
                h.depth = std::max(0.0f, (lsd < 0.0f ? -lsd : 0.0f) / invScale);
                hits.push_back(h);
            }
        } else {
            // Target is a primitive shape (box, sphere, cylinder): exact inside tests.
            if (T.shape == BodyShape::Sphere) {
                // Sphere target: use the sphere centre against P's probes (exact sphere contact).
                std::vector<Vec3> pp;
                if (P.shape == BodyShape::Mesh && P.mesh) {
                    const Mat4 m = P.transform();
                    pp.reserve(P.mesh->probes.size());
                    for (const auto& p : P.mesh->probes) pp.push_back(Vec3(m * Vec4(p, 1.0f)));
                } else {
                    shapeSurfaceProbes(P, pp);
                }
                for (const Vec3& wp : pp) {
                    Vec3 d = wp - T.com();
                    float dist = glm::length(d);
                    if (dist > T.radius + eps) continue;
                    Vec3 nW = dist > 1e-6f ? d / dist : Vec3(0, 1, 0);
                    // The sphere surface is at T.com + nW*r; pushing the probe out of the sphere
                    // is along +nW.  Normal A->B: if P is A, -nW; if P is B, +nW.
                    ProbeHit h;
                    h.point = T.com() + nW * T.radius;
                    h.normal = aIsProbe ? -nW : nW;
                    h.depth = std::max(0.0f, T.radius - dist);
                    hits.push_back(h);
                }
            } else {
                for (const Vec3& wp : probes) {
                    Vec3 q, dir; float depth;
                    if (!pointOutOfShape(T, wp, q, dir, depth)) continue;
                    if (depth < -eps) continue;
                    ProbeHit h;
                    h.point = wp;
                    // dir pushes the probe out of T: if P is A, A is pushed by +dir so the
                    // A->B normal is -dir; if P is B, normal is +dir.
                    h.normal = aIsProbe ? -dir : dir;
                    h.depth = std::max(0.0f, depth);
                    hits.push_back(h);
                }
            }
        }
    };
    probesOfAIntoB(true);
    probesOfAIntoB(false);
    if (hits.empty()) return;
    selectProbeHits(hits, 6, 0.025f);
    for (auto& h : hits) addContact(ia, ib, h.point, h.normal, h.depth);
}

// -----------------------------------------------------------------------------------------
// RigidBody
// -----------------------------------------------------------------------------------------
void RigidBody::setMass(float m) {
    mass = m;
    invMass = m > 0.0001f ? 1.0f / m : 0.0f;
    dynamic = invMass > 0 && kind == BodyKind::Dynamic;
    updateInertia();
}

void RigidBody::updateInertia() {
    if (!dynamic) { invInertiaLocal = Mat3(0.0f); invInertia = Mat3(0.0f); return; }
    float x = halfExtents.x * 2, y = halfExtents.y * 2, z = halfExtents.z * 2;
    Vec3 I;
    if (shape == BodyShape::Sphere) {
        float r = radius;
        I = Vec3(0.4f * mass * r * r);
    } else if (shape == BodyShape::Cylinder) {
        float r = std::max(radius, 0.01f);
        float h = std::max(halfExtents.y * 2.0f, 0.01f);
        float ixz = mass * (3.0f * r * r + h * h) / 12.0f;
        I = Vec3(ixz, 0.5f * mass * r * r, ixz);
    } else if (shape == BodyShape::Mesh && inertiaFromMesh && symmetricPositiveDefinite(inertiaUnit)) {
        // Full differential inertia tensor of the actual mesh volume, scaled by mass.
        Mat3 I3 = inertiaUnit * mass;
        invInertiaLocal = Mat3(0.0f);
        Mat3 inv = glm::inverse(I3);
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j)
            if (std::isfinite(inv[i][j])) invInertiaLocal[i][j] = inv[i][j];
        Mat3 R = rotationMatrix();
        invInertia = R * invInertiaLocal * glm::transpose(R);
        return;
    } else {
        I = Vec3(mass / 12.0f * (y*y + z*z), mass / 12.0f * (x*x + z*z), mass / 12.0f * (x*x + y*y));
    }
    invInertiaLocal = Mat3(0.0f);
    invInertiaLocal[0][0] = I.x > 1e-6f ? 1.0f / I.x : 0;
    invInertiaLocal[1][1] = I.y > 1e-6f ? 1.0f / I.y : 0;
    invInertiaLocal[2][2] = I.z > 1e-6f ? 1.0f / I.z : 0;
    Mat3 R = rotationMatrix();
    invInertia = R * invInertiaLocal * glm::transpose(R);
}

// -----------------------------------------------------------------------------------------
// World management (unchanged contract)
// -----------------------------------------------------------------------------------------
void PhysicsWorld::addStaticBox(const Vec3& center, const Vec3& size, const std::string& tag, int material) {
    AABB b{center - size * 0.5f, center + size * 0.5f};
    StaticBox sb;
    sb.box = b;
    sb.material = material;
    sb.boundary = (tag == "boundary");
    sb.tag = sb.boundary ? 1 : 0;
    int idx = int(staticGeometry_.size());
    staticGeometry_.push_back(sb);
    staticBoxes_.push_back(b);
    staticTags_.push_back(tag);
    if (gridBuilt_) gridInsert(idx, b);
    // A new static slab can appear under a sleeping body (spawned prop, freshly built map
    // geometry, console-placed crates): wake every dynamic body so it resolves against it.
    for (auto& rb : bodies_) {
        if (rb.kind == BodyKind::Dynamic && rb.dynamic) { rb.sleeping = false; rb.sleepTimer = 0.0f; }
    }
}

void PhysicsWorld::addStaticMeshXform(const std::shared_ptr<const TriMesh>& mesh, const Mat4& xform,
                                      const std::string& tag, int material) {
    if (!mesh || mesh->empty()) return;
    StaticMesh sm;
    sm.mesh = mesh;
    sm.xform = xform;
    sm.invXform = glm::inverse(xform);
    sm.scale = std::cbrt(std::abs(glm::determinant(glm::mat3(xform))));
    // World AABB of the transformed mesh bounds (8 corners).
    sm.box.min = Vec3(1e9f); sm.box.max = Vec3(-1e9f);
    for (int c = 0; c < 8; ++c) {
        Vec3 p((c & 1) ? mesh->bmax.x : mesh->bmin.x, (c & 2) ? mesh->bmax.y : mesh->bmin.y,
               (c & 4) ? mesh->bmax.z : mesh->bmin.z);
        Vec3 w = Vec3(xform * Vec4(p, 1.0f));
        sm.box.min = glm::min(sm.box.min, w);
        sm.box.max = glm::max(sm.box.max, w);
    }
    sm.material = material;
    sm.boundary = (tag == "boundary");
    sm.tag = sm.boundary ? 1 : 0;
    int idx = int(staticMeshes_.size());
    staticMeshes_.push_back(sm);
    if (gridBuilt_) {
        // Insert into the mesh broadphase (same grid as the boxes).
        int x0 = std::max(0, int((sm.box.min.x - gridOrigin_.x) / gridCell_));
        int y0 = std::max(0, int((sm.box.min.y - gridOrigin_.y) / gridCell_));
        int z0 = std::max(0, int((sm.box.min.z - gridOrigin_.z) / gridCell_));
        int x1 = std::min(gx_ - 1, int((sm.box.max.x - gridOrigin_.x) / gridCell_));
        int y1 = std::min(gy_ - 1, int((sm.box.max.y - gridOrigin_.y) / gridCell_));
        int z1 = std::min(gz_ - 1, int((sm.box.max.z - gridOrigin_.z) / gridCell_));
        if (meshGrid_.size() != grid_.size()) meshGrid_.assign(grid_.size(), {});
        for (int z = z0; z <= z1; ++z)
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    meshGrid_[size_t((z * gy_ + y) * gx_ + x)].push_back(idx);
    }
    for (auto& rb : bodies_) {
        if (rb.kind == BodyKind::Dynamic && rb.dynamic) { rb.sleeping = false; rb.sleepTimer = 0.0f; }
    }
}

void PhysicsWorld::addStaticMesh(const std::shared_ptr<const TriMesh>& mesh, const Vec3& pos, float yaw,
                                 float scale, const std::string& tag, int material) {
    Mat4 m = glm::translate(glm::identity<Mat4>(), pos);
    if (yaw != 0.0f) m = glm::rotate(m, yaw, Vec3(0, 1, 0));
    if (scale != 1.0f) m = glm::scale(m, Vec3(scale));
    addStaticMeshXform(mesh, m, tag, material);
}

void PhysicsWorld::setBodyMesh(RigidBody& rb, const std::shared_ptr<const TriMesh>& mesh) {
    if (!mesh || mesh->empty()) return;
    rb.shape = BodyShape::Mesh;
    rb.mesh = mesh;
    rb.halfExtents = (mesh->bmax - mesh->bmin) * 0.5f;
    Vec3 centroid(0); float volume = 0.0f; Mat3 unit(0.0f);
    if (computeMeshMassProps(*mesh, centroid, volume, unit)) {
        rb.localCenter = centroid;
        rb.inertiaUnit = unit;
        rb.inertiaFromMesh = true;
    } else {
        rb.localCenter = (mesh->bmin + mesh->bmax) * 0.5f;
        rb.inertiaFromMesh = false;
    }
    rb.radius = mesh->boundRadius();
    rb.updateInertia();
}

RigidBody& PhysicsWorld::addBody(const RigidBody& b) {
    bodies_.push_back(b);
    RigidBody& r = bodies_.back();
    r.id = int(bodies_.size());
    r.homePos = b.pos;
    r.sleepPos = b.pos;
    // A mesh body without an explicit mesh takes it from its model (weapons, barrels,
    // crates): the collision geometry is the rendered geometry.
    if (r.shape == BodyShape::Mesh && !r.mesh && !r.model.empty() && r.model != "box") {
        auto sh = sharedTriMesh(r.model);
        if (sh) {
            r.mesh = sh;
            Vec3 centroid(0); float volume = 0.0f; Mat3 unit(0.0f);
            if (computeMeshMassProps(*sh, centroid, volume, unit)) {
                r.localCenter = centroid; r.inertiaUnit = unit; r.inertiaFromMesh = true;
            } else {
                r.localCenter = (sh->bmin + sh->bmax) * 0.5f;
            }
            r.halfExtents = (sh->bmax - sh->bmin) * 0.5f;
            r.radius = sh->boundRadius();
        }
    }
    if (r.kind == BodyKind::Static) { r.dynamic = false; r.invMass = 0; r.invInertiaLocal = Mat3(0.0f); r.invInertia = r.invInertiaLocal; }
    else r.updateInertia();
    if (r.shape == BodyShape::Cylinder) r.radius = std::max(r.radius, std::max(r.halfExtents.x, r.halfExtents.z));
    // Every body gets a unique (ownerKind, ownerId) handle unless the caller already set
    // one explicitly.  Map props used to leave both at 0, so bodyById(0,0) always returned
    // the FIRST prop and an impact decal bound to a barrel stuck to the wrong object.
    if (r.ownerKind == 0 && r.ownerId == 0) {
        uint32_t id = uint32_t(r.id) + 1u;
        while (bodyById(id, 0)) ++id;
        r.ownerId = id;
    }
    return r;
}

void PhysicsWorld::removeBodyById(uint32_t ownerId, int ownerKind) {
    bodies_.erase(std::remove_if(bodies_.begin(), bodies_.end(), [&](const RigidBody& b) {
        return b.ownerKind == ownerKind && b.ownerId == ownerId;
    }), bodies_.end());
    for (size_t i = 0; i < bodies_.size(); ++i) bodies_[i].id = int(i + 1);
}

RigidBody* PhysicsWorld::bodyById(uint32_t ownerId, int ownerKind) {
    for (auto& b : bodies_) if (b.ownerKind == ownerKind && b.ownerId == ownerId) return &b;
    return nullptr;
}

void PhysicsWorld::clear() {
    bodies_.clear(); staticBoxes_.clear(); staticGeometry_.clear(); staticTags_.clear();
    staticMeshes_.clear(); meshGrid_.clear();
    grid_.clear(); gridBuilt_ = false;
    contacts_.clear();
    respawnCount_ = 0;
    terrain_ = nullptr;
}

// Removes only the bodies that gameplay spawned (props, dropped weapons, debris) and keeps
// the map's static geometry and its broadphase grid intact — `clear()` is for map unload.
void PhysicsWorld::clearDynamic() {
    bodies_.clear();
    contacts_.clear();
    respawnCount_ = 0;
}

// ------------------------------------------------------------------ static broadphase
// Uniform grid: maps a world AABB to a contiguous range of cells and stores overlapping
// static box indices in each cell. Traces and body contacts only visit the cells a query
// touches instead of scanning every level box / prop collider in the map.
void PhysicsWorld::buildGrid() {
    grid_.clear(); gridBuilt_ = false;
    // The grid spans static boxes AND static meshes: a map made purely of meshes (decor,
    // props, rotated boxes) still has a valid broadphase.
    if (staticGeometry_.empty() && staticMeshes_.empty()) return;
    Vec3 mn(1e9f), mx(-1e9f);
    for (const auto& sb : staticGeometry_) {
        mn = glm::min(mn, sb.box.min);
        mx = glm::max(mx, sb.box.max);
    }
    for (const auto& sm : staticMeshes_) {
        mn = glm::min(mn, sm.box.min);
        mx = glm::max(mx, sm.box.max);
    }
    // Pad by one cell so objects always have a containing cell; cap the total cell count
    // (big maps would otherwise allocate a huge grid for sparse far-away scenery).
    gridOrigin_ = mn - Vec3(gridCell_);
    float sx = mx.x - gridOrigin_.x, sy = mx.y - gridOrigin_.y, sz = mx.z - gridOrigin_.z;
    gx_ = std::max(1, int(std::ceil(sx / gridCell_)));
    gy_ = std::max(1, int(std::ceil(sy / gridCell_)));
    gz_ = std::max(1, int(std::ceil(sz / gridCell_)));
    while (size_t(gx_) * gy_ * gz_ > 262144u) {
        gridCell_ *= 1.5f;
        gx_ = std::max(1, int(std::ceil(sx / gridCell_)));
        gy_ = std::max(1, int(std::ceil(sy / gridCell_)));
        gz_ = std::max(1, int(std::ceil(sz / gridCell_)));
    }
    grid_.assign(size_t(gx_) * gy_ * gz_, {});
    meshGrid_.assign(grid_.size(), {});
    gridBuilt_ = true;
    for (int i = 0; i < int(staticGeometry_.size()); ++i) gridInsert(i, staticGeometry_[size_t(i)].box);
    for (int i = 0; i < int(staticMeshes_.size()); ++i) {
        const AABB& b = staticMeshes_[size_t(i)].box;
        int x0 = std::max(0, int((b.min.x - gridOrigin_.x) / gridCell_));
        int y0 = std::max(0, int((b.min.y - gridOrigin_.y) / gridCell_));
        int z0 = std::max(0, int((b.min.z - gridOrigin_.z) / gridCell_));
        int x1 = std::min(gx_ - 1, int((b.max.x - gridOrigin_.x) / gridCell_));
        int y1 = std::min(gy_ - 1, int((b.max.y - gridOrigin_.y) / gridCell_));
        int z1 = std::min(gz_ - 1, int((b.max.z - gridOrigin_.z) / gridCell_));
        for (int z = z0; z <= z1; ++z)
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    meshGrid_[size_t((z * gy_ + y) * gx_ + x)].push_back(i);
    }
    LOGI_C("physics", "broadphase grid " + std::to_string(gx_) + "x" + std::to_string(gy_) + "x" +
                      std::to_string(gz_) + " cell=" + std::to_string(gridCell_) + " statics=" + std::to_string(staticGeometry_.size()));
}

void PhysicsWorld::rebuildBroadphase() { buildGrid(); }

void PhysicsWorld::gridInsert(int idx, const AABB& box) {
    if (!gridBuilt_ || grid_.empty()) return;
    int x0 = std::max(0, int((box.min.x - gridOrigin_.x) / gridCell_));
    int y0 = std::max(0, int((box.min.y - gridOrigin_.y) / gridCell_));
    int z0 = std::max(0, int((box.min.z - gridOrigin_.z) / gridCell_));
    int x1 = std::min(gx_ - 1, int((box.max.x - gridOrigin_.x) / gridCell_));
    int y1 = std::min(gy_ - 1, int((box.max.y - gridOrigin_.y) / gridCell_));
    int z1 = std::min(gz_ - 1, int((box.max.z - gridOrigin_.z) / gridCell_));
    for (int z = z0; z <= z1; ++z)
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                grid_[size_t((z * gy_ + y) * gx_ + x)].push_back(idx);
}

void PhysicsWorld::gridQuery(const AABB& q, std::vector<int>& out) const {
    // The output is a fresh result set: callers reuse one scratch vector across calls
    // without clearing it (PhysicsWorld::step does), so the query itself must reset it.
    // Without this the vector grew by one body's worth of cells on EVERY substep and
    // every body paid for the whole ever-growing list (hundreds of ms per tick after a
    // long session and it never stopped growing - the "gets laggier the longer you play"
    // bug).
    out.clear();
    if (!gridBuilt_ || grid_.empty()) return;
    int x0 = std::max(0, int((q.min.x - gridOrigin_.x) / gridCell_));
    int y0 = std::max(0, int((q.min.y - gridOrigin_.y) / gridCell_));
    int z0 = std::max(0, int((q.min.z - gridOrigin_.z) / gridCell_));
    int x1 = std::min(gx_ - 1, int((q.max.x - gridOrigin_.x) / gridCell_));
    int y1 = std::min(gy_ - 1, int((q.max.y - gridOrigin_.y) / gridCell_));
    int z1 = std::min(gz_ - 1, int((q.max.z - gridOrigin_.z) / gridCell_));
    if (x1 < x0 || y1 < y0 || z1 < z0) return;
    for (int z = z0; z <= z1; ++z)
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                for (int idx : grid_[size_t((z * gy_ + y) * gx_ + x)])
                    out.push_back(idx);
}

void PhysicsWorld::gridQueryMeshes(const AABB& q, std::vector<int>& out) const {
    out.clear();
    if (!gridBuilt_ || meshGrid_.empty() || meshGrid_.size() != grid_.size()) return;
    int x0 = std::max(0, int((q.min.x - gridOrigin_.x) / gridCell_));
    int y0 = std::max(0, int((q.min.y - gridOrigin_.y) / gridCell_));
    int z0 = std::max(0, int((q.min.z - gridOrigin_.z) / gridCell_));
    int x1 = std::min(gx_ - 1, int((q.max.x - gridOrigin_.x) / gridCell_));
    int y1 = std::min(gy_ - 1, int((q.max.y - gridOrigin_.y) / gridCell_));
    int z1 = std::min(gz_ - 1, int((q.max.z - gridOrigin_.z) / gridCell_));
    if (x1 < x0 || y1 < y0 || z1 < z0) return;
    for (int z = z0; z <= z1; ++z)
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                for (int idx : meshGrid_[size_t((z * gy_ + y) * gx_ + x)])
                    out.push_back(idx);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

void PhysicsWorld::queryStatics(const AABB& q, std::vector<int>& out) const {
    out.clear();
    if (gridBuilt_ && !grid_.empty()) {
        gridQuery(q, out);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    } else {
        for (int i = 0; i < int(staticGeometry_.size()); ++i) {
            const AABB& b = staticGeometry_[size_t(i)].box;
            if (b.max.x < q.min.x || b.min.x > q.max.x) continue;
            if (b.max.y < q.min.y || b.min.y > q.max.y) continue;
            if (b.max.z < q.min.z || b.min.z > q.max.z) continue;
            out.push_back(i);
        }
    }
}

// ---------------------------------------------------------------------------- impulses
void PhysicsWorld::applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) {
    if (!b.dynamic) return;
    Vec3 r = worldPoint - b.com();
    b.linVel += impulse * b.invMass;
    b.angVel += b.invInertia * glm::cross(r, impulse);
    // Only a real kick wakes a body: the resting contact impulse of a settled body is about
    // g*h (~0.05 m/s per substep), a bullet hit or a blast is 10x+.
    float dv = glm::length(impulse) * b.invMass;
    if (dv > 0.10f) {
        b.sleeping = false;
        b.sleepTimer = 0;
    }
}

void PhysicsWorld::clampToBounds(RigidBody& b) {
    if (!hasBounds_) return;
    Vec3 c = b.com();
    bool escaped = false;
    if (c.y < boundsMin_.y) escaped = true;
    if (c.x < boundsMin_.x || c.x > boundsMax_.x) escaped = true;
    if (c.z < boundsMin_.z || c.z > boundsMax_.z) escaped = true;
    if (!escaped) return;
    // A body whose HOME position is itself outside the box can never be "restored": it would
    // be clamped again on the very next substep (this is what produced thousands of
    // "left the level, restored to spawn" warnings a second on a mis-sized map). Such a
    // body is parked at the closest point inside the box instead and counted once.
    auto inside = [&](const Vec3& p) {
        return p.y >= boundsMin_.y && p.x >= boundsMin_.x && p.x <= boundsMax_.x &&
               p.z >= boundsMin_.z && p.z <= boundsMax_.z;
    };
    Vec3 target = b.homePos;
    if (!inside(target)) {
        target.x = clampf(target.x, boundsMin_.x, boundsMax_.x);
        target.z = clampf(target.z, boundsMin_.z, boundsMax_.z);
        target.y = std::max(target.y, boundsMin_.y);
        // Re-home so later respawns do not repeat the work; only warn once per body.
        b.homePos = target;
        if (!b.boundsWarned) {
            b.boundsWarned = true;
            LOGW_C("physics", "body " + std::to_string(b.id) +
                              " spawned outside the level bounds, clamped to the border");
        }
    } else {
        LOGW_C("physics", "body " + std::to_string(b.id) + " left the level, restored to spawn");
    }
    b.pos = target;
    b.orient = Quat(1, 0, 0, 0);
    b.linVel = Vec3(0); b.angVel = Vec3(0);
    b.sleeping = false; b.sleepTimer = 0;
    b.invInertia = b.invInertiaLocal;
    respawnCount_++;
}

// ------------------------------------------------------------------ contact bookkeeping
void PhysicsWorld::addContact(int a, int b, const Vec3& point, const Vec3& normal, float depth) {
    PhysContact c;
    c.a = a;
    c.b = b;
    c.point = point;
    c.normal = normal;
    c.depth = depth;
    contacts_.push_back(c);
    RigidBody& B = bodies_[size_t(b)];
    B.contacts++;
    B.contactGrace = 0.12f;
    if (normal.y > 0.5f) B.grounded = true;
    if (a >= 0) {
        RigidBody& A = bodies_[size_t(a)];
        A.contacts++;
        A.contactGrace = 0.12f;
        if (normal.y < -0.5f) A.grounded = true;
    }
    stats_.contacts++;
}

// ------------------------------------------------------------------- body vs static AABB
// Narrow-phase cull for mesh bodies: a long thin body (a rifle, a plank) overlaps many
// grid cells of static boxes without touching them.  A body can only touch a box if its
// bounding sphere would, so a cheap distance test first; the exact same rule as a
// sphere-vs-AABB distance.
bool PhysicsWorld::bodyTouchesBox(int bi, const AABB& box) const {
    const RigidBody& b = bodies_[size_t(bi)];
    if (b.shape != BodyShape::Mesh) return true;
    const Vec3 c = b.com();
    const float r = std::max(b.supportRadius(), 0.05f);
    Vec3 d(std::max({box.min.x - c.x, 0.0f, c.x - box.max.x}),
           std::max({box.min.y - c.y, 0.0f, c.y - box.max.y}),
           std::max({box.min.z - c.z, 0.0f, c.z - box.max.z}));
    return glm::dot(d, d) <= r * r;
}

void PhysicsWorld::collideBodyStatic(int bi, const AABB& box) {
    RigidBody& b = bodies_[size_t(bi)];
    // A mesh body is a real (non-box) solid: its bounding box must not collide with the
    // world; the triangle pass between the body's mesh and the box geometry does.
    if (b.shape == BodyShape::Mesh) {
        const PrimShape boxPrim = primOfBox(box);
        const float eps = 0.008f;
        std::vector<ProbeHit> hits;
        // Wide-AABB cull: a long body overlapping a grid cell whose box is far away is common.
        {
            Vec3 c = b.com();
            float r = std::max(b.supportRadius(), 0.05f);
            Vec3 d(std::max({box.min.x - c.x, 0.0f, c.x - box.max.x}),
                   std::max({box.min.y - c.y, 0.0f, c.y - box.max.y}),
                   std::max({box.min.z - c.z, 0.0f, c.z - box.max.z}));
            if (glm::dot(d, d) > r * r) return;
        }
        // A) the body's own support probes inside the box (floor / wall penetration)
        std::vector<Vec3> probes;
        if (b.mesh) {
            const Mat4 m = b.transform();
            probes.reserve(b.mesh->hullIdx.size());
            for (uint32_t i : b.mesh->hullIdx) probes.push_back(Vec3(m * Vec4(b.mesh->verts[i], 1.0f)));
        }
        for (const Vec3& wp : probes) {
            if (wp.x < box.min.x - eps || wp.x > box.max.x + eps ||
                wp.y < box.min.y - eps || wp.y > box.max.y + eps ||
                wp.z < box.min.z - eps || wp.z > box.max.z + eps) continue;
            Vec3 q, dir; float depth;
            if (!pointOutOfPrim(boxPrim, wp, q, dir, depth)) continue;
            if (depth < -eps) continue;
            ProbeHit h;
            h.point = wp;
            h.normal = dir;                    // static box is A: normal A->B pushes the body out
            h.depth = std::max(0.0f, depth);
            hits.push_back(h);
        }
        // B) the box's own surface samples inside the body's mesh (thin ledge under a gun)
        if (b.mesh) {
            std::vector<Vec3> bp;
            primProbes(boxPrim, bp);
            const Mat4 xf = b.transform();
            const Mat4 inv = glm::inverse(xf);
            const Mat3 Nmat = glm::transpose(glm::mat3(inv));
            const float invScale = 1.0f / std::max(std::cbrt(std::abs(glm::determinant(glm::mat3(xf)))), 1e-4f);
            for (const Vec3& w : bp) {
                if (w.x < box.min.x - 0.3f && false) continue;
                Vec3 lp = Vec3(inv * Vec4(w, 1.0f));
                Vec3 lq, ln; float lsd;
                if (!b.mesh->closest(lp, 0.35f * invScale, lq, ln, lsd)) continue;
                if (lsd > eps * invScale) continue;
                Vec3 nW = Nmat * ln;
                float nl = glm::length(nW);
                if (nl > 1e-9f) nW /= nl;
                ProbeHit h;
                h.point = Vec3(xf * Vec4(lq, 1.0f));
                // nW is the outward normal of the BODY's mesh at the closest point.  The static
                // probe is inside the body's solid; to let it out, the probe has to move along
                // +nW, i.e. the BODY moves along -nW.  The solver pushes B along +normal, so
                // the A->B normal is -nW.
                h.normal = -nW;
                h.depth = std::max(0.0f, (lsd < 0.0f ? -lsd : 0.0f) / invScale);
                hits.push_back(h);
            }
        }
        if (hits.empty()) return;
        selectProbeHits(hits, 6, 0.025f);
        for (auto& h : hits) addContact(-1, bi, h.point, h.normal, h.depth);
        return;
    }
    if (b.shape == BodyShape::Sphere) {
        Vec3 n, pt;
        float depth;
        if (sphereAABB(b.com(), b.radius, box, n, pt, depth))
            addContact(-1, bi, pt, n, depth);
        return;
    }
    if (b.shape == BodyShape::Cylinder) {
        // True 6-DOF cylinder: the axis comes from the body orientation, not from "up".
        // The previous code treated every cylinder as a vertical one no matter how it was
        // rotated, so a barrel that visually tipped over kept its upright collider: it
        // floated at cap height and could never fall on its side or roll.
        const Mat3 R = b.rotationMatrix();
        Vec3 a = R[1];
        float al = glm::length(a);
        if (al < 1e-6f) return;
        a /= al;
        const float h = std::max(b.halfExtents.y, 0.01f);
        const float r = std::max(b.radius, 0.01f);
        const Vec3 c = b.com();
        const Vec3 bc = (box.min + box.max) * 0.5f;
        const Vec3 e = (box.max - box.min) * 0.5f;
        const Vec3 d = c - bc;

        auto cylExtent = [&](const Vec3& ax) {
            float k = glm::dot(a, ax);
            return h * std::abs(k) + r * std::sqrt(std::max(0.0f, 1.0f - k * k));
        };
        auto boxExtent = [&](const Vec3& ax) {
            return std::abs(ax.x) * e.x + std::abs(ax.y) * e.y + std::abs(ax.z) * e.z;
        };
        float bestScore = 1e30f;
        Vec3 n(0, 1, 0);
        auto testAxis = [&](const Vec3& raw, float scoreScale) -> bool {
            float l = glm::length(raw);
            if (l < 1e-5f) return true;                       // degenerate, skip
            Vec3 ax = raw / l;
            float overlap = boxExtent(ax) + cylExtent(ax) - std::abs(glm::dot(d, ax));
            if (overlap <= 0.0f) return false;                // separated
            float score = overlap * scoreScale;
            if (score < bestScore) {
                bestScore = score;
                n = ax;
                if (glm::dot(n, d) < 0.0f) n = -n;
            }
            return true;
        };
        if (!testAxis(Vec3(1, 0, 0), 1.00f)) return;
        if (!testAxis(Vec3(0, 1, 0), 1.00f)) return;
        if (!testAxis(Vec3(0, 0, 1), 1.00f)) return;
        if (!testAxis(a, 1.03f)) return;
        if (!testAxis(glm::cross(a, Vec3(1, 0, 0)), 1.08f)) return;
        if (!testAxis(glm::cross(a, Vec3(0, 1, 0)), 1.08f)) return;
        if (!testAxis(glm::cross(a, Vec3(0, 0, 1)), 1.08f)) return;

        // Sample the surface (three rings of 12 points): a lying cylinder touches the floor
        // along a line (one point per ring), a standing one along its whole bottom rim.
        const Vec3 u = anyPerp(a);
        const Vec3 v = glm::cross(a, u);
        const int K = 12;
        Vec3 samples[36];
        int ns = 0;
        for (int ring = 0; ring < 3; ++ring) {
            float s = (ring == 0) ? -h : (ring == 1 ? 0.0f : h);
            for (int k = 0; k < K; ++k) {
                float ang = float(k) * (6.28318530718f / float(K));
                samples[ns++] = c + a * s + (u * std::cos(ang) + v * std::sin(ang)) * r;
            }
        }
        const float planeS = glm::dot(bc, n) + boxExtent(n);
        const int aix = std::abs(n.x) > 0.99f ? 0 : (std::abs(n.y) > 0.99f ? 1 : (std::abs(n.z) > 0.99f ? 2 : -1));
        const int ti1 = aix >= 0 ? (aix + 1) % 3 : -1;
        const int ti2 = aix >= 0 ? (aix + 2) % 3 : -1;
        struct Cand { Vec3 p; float depth; };
        Cand cand[36];
        int nc = 0;
        float maxDepth = -1e9f;
        for (int i = 0; i < ns; ++i) {
            float dp = planeS - glm::dot(samples[i], n);
            if (dp < -kContactEps) continue;
            if (aix >= 0) {
                Vec3 rel = samples[i] - bc;
                if (std::abs(rel[ti1]) > e[ti1] + 0.01f) continue;
                if (std::abs(rel[ti2]) > e[ti2] + 0.01f) continue;
            }
            cand[nc++] = {samples[i], dp};
            if (dp > maxDepth) maxDepth = dp;
        }
        if (nc == 0) return;
        if (aix < 0) {
            // Edge/cap axis (not a box face): a single contact at the deepest sample.
            int best = 0;
            for (int i = 1; i < nc; ++i) if (cand[i].depth > cand[best].depth) best = i;
            addContact(-1, bi, cand[best].p, n, cand[best].depth);
            return;
        }
        std::sort(cand, cand + nc, [](const Cand& x, const Cand& y) { return x.depth > y.depth; });
        int outCount = 0;
        for (int i = 0; i < nc && outCount < 8; ++i) {
            if (cand[i].depth < maxDepth - kFaceContactTol) break;
            addContact(-1, bi, cand[i].p, n, cand[i].depth);
            outCount++;
        }
        return;
    }
    // Box body: oriented box vs axis-aligned static box through the full SAT + clip.
    const OBB A = aabbOBB(box);
    const OBB B = boxOf(b);
    Vec3 n, pts[4];
    float depth[4];
    int cnt = obbContact(A, B, n, pts, depth);
    for (int i = 0; i < cnt; ++i) addContact(-1, bi, pts[i], n, depth[i]);
}

// -------------------------------------------------------------------- body vs terrain
void PhysicsWorld::collideBodyTerrain(int bi) {
    if (!terrain_) return;
    RigidBody& b = bodies_[size_t(bi)];
    auto groundAt = [&](float x, float z) { return terrain_(x, z); };
    // Sample the support points of the shape, drop a contact on every one that is below the
    // heightfield.  Each contact carries the local ground normal, so a body on a slope rests
    // tilted on it and slides down when the slope is steep.
    struct Cand { Vec3 p; Vec3 n; float depth; };
    Cand cand[32];
    int nc = 0;
    auto add = [&](const Vec3& p) {
        if (nc >= 32) return;
        float g = groundAt(p.x, p.z);
        if (g < -1e8f) return;
        float depth = g - p.y;
        if (depth < -0.02f) return;
        Vec3 n(0, 1, 0);
        float dx = groundAt(p.x + 0.25f, p.z) - groundAt(p.x - 0.25f, p.z);
        float dz = groundAt(p.x, p.z + 0.25f) - groundAt(p.x, p.z - 0.25f);
        if (dx > -1e8f && dz > -1e8f) n = glm::normalize(Vec3(-dx, 0.5f, -dz));
        float pn = depth * n.y;
        if (pn < 0.0f) return;
        cand[nc++] = {p, n, pn};
    };
    if (b.shape == BodyShape::Sphere) {
        add(b.com() - Vec3(0, b.radius, 0));
    } else if (b.shape == BodyShape::Cylinder) {
        const Mat3 R = b.rotationMatrix();
        Vec3 a = R[1];
        float al = glm::length(a);
        if (al > 1e-6f) a /= al; else a = Vec3(0, 1, 0);
        float h = std::max(b.halfExtents.y, 0.01f);
        float r = std::max(b.radius, 0.01f);
        Vec3 c = b.com();
        Vec3 u = anyPerp(a), v = glm::cross(a, u);
        for (int ring = 0; ring < 3; ++ring) {
            float s = (ring == 0) ? -h : (ring == 1 ? 0.0f : h);
            for (int k = 0; k < 8; ++k) {
                float ang = float(k) * (6.28318530718f / 8.0f);
                add(c + a * s + (u * std::cos(ang) + v * std::sin(ang)) * r);
            }
        }
    } else {
        const Mat3 R = b.rotationMatrix();
        const Vec3 c = b.com();
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
                for (int sz = -1; sz <= 1; sz += 2)
                    add(c + R[0] * (b.halfExtents.x * sx) + R[1] * (b.halfExtents.y * sy) + R[2] * (b.halfExtents.z * sz));
    }
    if (nc == 0) return;
    std::sort(cand, cand + nc, [](const Cand& x, const Cand& y) { return x.depth > y.depth; });
    float maxDepth = cand[0].depth;
    int outCount = 0;
    for (int i = 0; i < nc && outCount < 4; ++i) {
        if (cand[i].depth < maxDepth - 0.03f) break;
        addContact(-1, bi, cand[i].p, cand[i].n, cand[i].depth);
        outCount++;
    }
}

// ---------------------------------------------------------------------- body vs body
void PhysicsWorld::collidePair(int ia, int ib) {
    RigidBody& A = bodies_[size_t(ia)];
    RigidBody& B = bodies_[size_t(ib)];
    if (ia == ib) return;
    const bool aSph = A.shape == BodyShape::Sphere, bSph = B.shape == BodyShape::Sphere;
    const bool aBox = A.shape == BodyShape::Box, bBox = B.shape == BodyShape::Box;

    if (aSph && bSph) {
        Vec3 d = B.com() - A.com();
        float dist2 = glm::dot(d, d);
        float rs = A.radius + B.radius;
        if (dist2 > rs * rs) return;
        float dist = std::sqrt(std::max(dist2, 1e-12f));
        Vec3 n = dist > 1e-6f ? d / dist : Vec3(0, 1, 0);
        Vec3 pt = A.com() + n * A.radius;
        addContact(ia, ib, pt, n, rs - dist);
        return;
    }
    if (aSph && bBox) {
        Vec3 n, pt; float depth;
        if (sphereOBB(A.com(), A.radius, boxOf(B), n, pt, depth))
            addContact(ia, ib, pt, -n, depth);       // n points B -> A, flip to A -> B
        return;
    }
    if (aBox && bSph) {
        Vec3 n, pt; float depth;
        if (sphereOBB(B.com(), B.radius, boxOf(A), n, pt, depth))
            addContact(ia, ib, pt, n, depth);
        return;
    }
    if (aBox && bBox) {
        Vec3 n, pts[4]; float depth[4];
        int cnt = obbContact(boxOf(A), boxOf(B), n, pts, depth);
        for (int i = 0; i < cnt; ++i) addContact(ia, ib, pts[i], n, depth[i]);
        return;
    }

    // At least one cylinder: represent it by sphere samples along its axis (two end spheres
    // plus the centre) and test those against the partner shape.  The exact cylinder contact
    // lives on the static path (floor, walls, crates), where it matters most.
    auto cylinderSamples = [](const RigidBody& r, Vec3 out[3], float& rad) {
        Mat3 R = r.rotationMatrix();
        Vec3 ax = R[1];
        float al = glm::length(ax);
        if (al < 1e-6f) ax = Vec3(0, 1, 0); else ax /= al;
        float h = std::max(r.halfExtents.y, 0.01f);
        rad = std::max(r.radius, 0.01f);
        float seg = std::max(0.0f, h - rad);
        Vec3 c = r.com();
        out[0] = c - ax * seg;
        out[1] = c;
        out[2] = c + ax * seg;
    };
    Vec3 sa[3], sb[3];
    float ra = 0, rb = 0;
    int na = 0, nb = 0;
    if (A.shape == BodyShape::Cylinder) { cylinderSamples(A, sa, ra); na = 3; }
    else if (aSph) { sa[0] = A.com(); ra = A.radius; na = 1; }
    if (B.shape == BodyShape::Cylinder) { cylinderSamples(B, sb, rb); nb = 3; }
    else if (bSph) { sb[0] = B.com(); rb = B.radius; nb = 1; }
    if (na == 0 || nb == 0) return;
    const OBB boxA = aBox ? boxOf(A) : OBB{};
    const OBB boxB = bBox ? boxOf(B) : OBB{};

    Vec3 cp[3]; Vec3 cn[3]; float cd[3];
    int cc = 0;
    auto push = [&](const Vec3& p, const Vec3& n, float d) {
        // Two contacts are plenty for a pair: keep the deepest two, skipping near-duplicates.
        for (int i = 0; i < cc; ++i) {
            if (glm::length(cp[i] - p) < 0.05f) {
                if (d > cd[i]) { cp[i] = p; cn[i] = n; cd[i] = d; }
                return;
            }
        }
        if (cc < 2) { cp[cc] = p; cn[cc] = n; cd[cc] = d; cc++; return; }
        int lo = cd[0] < cd[1] ? 0 : 1;
        if (d > cd[lo]) { cp[lo] = p; cn[lo] = n; cd[lo] = d; }
    };
    for (int i = 0; i < na; ++i) {
        for (int j = 0; j < nb; ++j) {
            Vec3 d = sb[j] - sa[i];
            float dist2 = glm::dot(d, d);
            float rs = ra + rb;
            if (dist2 > rs * rs) continue;
            float dist = std::sqrt(std::max(dist2, 1e-12f));
            Vec3 n = dist > 1e-6f ? d / dist : Vec3(0, 1, 0);
            push(sa[i] + n * ra, n, rs - dist);
        }
        if (bBox) {
            // sphereOBB reports the normal from the box towards the sphere: B -> A here, so
            // the A -> B contact normal is its negation.
            Vec3 n, pt; float depth;
            if (sphereOBB(sa[i], ra, boxB, n, pt, depth)) push(pt, -n, depth);
        }
    }
    if (B.shape == BodyShape::Cylinder && aBox) {
        for (int j = 0; j < nb; ++j) {
            // Normal reported box A -> sphere sample of B is already the A -> B normal.
            Vec3 n, pt; float depth;
            if (sphereOBB(sb[j], rb, boxA, n, pt, depth)) push(pt, n, depth);
        }
    }
    for (int i = 0; i < cc; ++i) addContact(ia, ib, cp[i], cn[i], cd[i]);
}

// ------------------------------------------------------------------------- solver setup
void PhysicsWorld::prepareContacts(float h) {
    for (auto& c : contacts_) {
        RigidBody& B = bodies_[size_t(c.b)];
        RigidBody* A = c.a >= 0 ? &bodies_[size_t(c.a)] : nullptr;
        c.rB = c.point - B.com();
        c.rA = A ? (c.point - A->com()) : Vec3(0);
        // A body that is still asleep is immovable for this substep: it neither receives
        // impulses nor contributes inverse mass to the effective-mass denominator.
        const bool bMove = B.dynamic && !B.sleeping;
        const bool aMove = A && A->dynamic && !A->sleeping;
        auto kOf = [&](const Vec3& dir) {
            float k = 0.0f;
            if (bMove) k += B.invMass + glm::dot(glm::cross(B.invInertia * glm::cross(c.rB, dir), c.rB), dir);
            if (aMove) k += A->invMass + glm::dot(glm::cross(A->invInertia * glm::cross(c.rA, dir), c.rA), dir);
            return k;
        };
        c.kn = kOf(c.normal);
        c.t1 = anyPerp(c.normal);
        c.t2 = glm::cross(c.normal, c.t1);
        c.kt1 = kOf(c.t1);
        c.kt2 = kOf(c.t2);
        float e = B.restitution;
        float mu = B.friction;
        if (A) {
            e = std::max(e, A->restitution);
            mu = std::sqrt(std::max(0.0f, A->friction * B.friction));
        }
        c.mu = mu * frictionScale_;
        Vec3 vA = aMove ? A->linVel + glm::cross(A->angVel, c.rA) : Vec3(0);
        Vec3 vB = bMove ? B.linVel + glm::cross(B.angVel, c.rB) : Vec3(0);
        float vn = glm::dot(vB - vA, c.normal);
        c.bounce = (vn < -kRestThreshold) ? (-e * vn) : 0.0f;
        c.bias = 0.0f;
        c.jn = c.jt1 = c.jt2 = 0.0f;
    }
}

void PhysicsWorld::solveContacts() {
    for (int iter = 0; iter < kIterations; ++iter) {
        for (auto& c : contacts_) {
            RigidBody& B = bodies_[size_t(c.b)];
            RigidBody* A = c.a >= 0 ? &bodies_[size_t(c.a)] : nullptr;
            if (c.kn <= 1e-9f) continue;
            // ---- normal impulse (accumulated, clamped to >= 0) ----
            {
                const bool bMove = B.dynamic && !B.sleeping;
                const bool aMove = A && A->dynamic && !A->sleeping;
                Vec3 vA = aMove ? A->linVel + glm::cross(A->angVel, c.rA) : Vec3(0);
                Vec3 vB = bMove ? B.linVel + glm::cross(B.angVel, c.rB) : Vec3(0);
                float vn = glm::dot(vB - vA, c.normal);
                float dj = (c.bounce - vn) / c.kn;
                float old = c.jn;
                c.jn = std::max(0.0f, old + dj);
                dj = c.jn - old;
                if (dj != 0.0f) {
                    Vec3 imp = c.normal * dj;
                    if (bMove) { B.linVel += imp * B.invMass; B.angVel += B.invInertia * glm::cross(c.rB, imp); }
                    if (aMove) { A->linVel -= imp * A->invMass; A->angVel -= A->invInertia * glm::cross(c.rA, imp); }
                }
            }
            // ---- friction (two tangent axes, Coulomb-clamped to mu * jn) ----
            float maxF = c.mu * c.jn;
            if (maxF > 1e-9f && c.kt1 > 1e-9f && c.kt2 > 1e-9f) {
                const bool bMoveF = B.dynamic && !B.sleeping;
                const bool aMoveF = A && A->dynamic && !A->sleeping;
                Vec3 vA = aMoveF ? A->linVel + glm::cross(A->angVel, c.rA) : Vec3(0);
                Vec3 vB = bMoveF ? B.linVel + glm::cross(B.angVel, c.rB) : Vec3(0);
                Vec3 rv = vB - vA;
                float j1 = c.jt1 - glm::dot(rv, c.t1) / c.kt1;
                float j2 = c.jt2 - glm::dot(rv, c.t2) / c.kt2;
                float len = std::sqrt(j1 * j1 + j2 * j2);
                if (len > maxF) { float s = maxF / std::max(len, 1e-9f); j1 *= s; j2 *= s; }
                float d1 = j1 - c.jt1, d2 = j2 - c.jt2;
                c.jt1 = j1; c.jt2 = j2;
                if (d1 != 0.0f || d2 != 0.0f) {
                    Vec3 imp = c.t1 * d1 + c.t2 * d2;
                    if (bMoveF) { B.linVel += imp * B.invMass; B.angVel += B.invInertia * glm::cross(c.rB, imp); }
                    if (aMoveF) { A->linVel -= imp * A->invMass; A->angVel -= A->invInertia * glm::cross(c.rA, imp); }
                }
            }
        }
    }
}

// Positional correction: push interpenetrating bodies out along the contact normals
// without touching their velocities (a split impulse).  Baumgarte-style bias in the velocity
// solver injects energy (a resting box kept gaining speed and never settled); translating
// the bodies instead removes the penetration and leaves the velocities clean.
void PhysicsWorld::solvePositions() {
    for (auto& c : contacts_) {
        RigidBody& B = bodies_[size_t(c.b)];
        RigidBody* A = c.a >= 0 ? &bodies_[size_t(c.a)] : nullptr;
        float pen = c.depth - kSlop;
        if (pen <= 0.0f) continue;
        float wB = (B.dynamic && !B.sleeping) ? B.invMass : 0.0f;
        float wA = (A && A->dynamic && !A->sleeping) ? A->invMass : 0.0f;
        float wSum = wA + wB;
        if (wSum <= 1e-9f) continue;
        float corr = std::min(pen, 0.25f) * kPositionCorrection;
        Vec3 move = c.normal * (corr / wSum);
        if (wB > 0.0f) B.pos += move * wB;
        if (wA > 0.0f) A->pos -= move * wA;
    }
}

// Is a sleeping body still resting on something?  A downward probe plus an overlap test
// against the other dynamic bodies: cheap enough to run once per step for every sleeper.
bool PhysicsWorld::supportCheck(int idx) {
    const RigidBody& b = bodies_[size_t(idx)];
    if (!b.collidesStatics) return true;
    // A mesh body can rest on a face that is not underneath its bounding box (a rifle
    // leaning on a crate edge, a stock hooked over a rail).  Contacts it had on the step it
    // fell asleep are the reliable record of that support; the straight-down probe below
    // only covers the box-shaped case.
    if (b.shape == BodyShape::Mesh && b.contacts > 0) return true;
    const Vec3 c = b.com();
    const float below = b.worldHalfExtents().y;
    if (hasBounds_ && c.y <= boundsMin_.y + 0.01f) return true;
    Vec3 hit, nrm;
    if (raycastStatic(c, Vec3(0, -1, 0), below + 0.12f, hit, nrm)) return true;
    // A mesh body can rest on a static mesh below its bounding-box bottom (an irregular
    // shape's lowest probe is what touches).  Probe the nearest static triangle.
    if (b.shape == BodyShape::Mesh && b.mesh && !staticMeshes_.empty()) {
        AABB sq = bodyAABB(b, 0.14f);
        gridQueryMeshes(sq, meshScratch_);
        for (int idx : meshScratch_) {
            const StaticMesh& sm = staticMeshes_[size_t(idx)];
            if (!sm.mesh) continue;
            Vec3 lp = Vec3(sm.invXform * Vec4(c, 1.0f));
            Vec3 lq, ln; float lsd;
            if (sm.mesh->closest(lp, (below + 0.14f) / std::max(sm.scale, 1e-4f), lq, ln, lsd)) return true;
        }
    }
    if (terrain_) {
        float g = terrain_(c.x, c.z);
        if (g > -1e8f && (c.y - below) <= g + 0.12f) return true;
    }
    const AABB q{c - Vec3(below + 0.12f), c + Vec3(below + 0.12f)};
    for (size_t i = 0; i < bodies_.size(); ++i) {
        if (int(i) == idx) continue;
        const RigidBody& o = bodies_[i];
        if (o.kind != BodyKind::Dynamic) continue;
        Vec3 he = o.worldHalfExtents();
        Vec3 oc = o.com();
        if (oc.x + he.x < q.min.x || oc.x - he.x > q.max.x) continue;
        if (oc.y + he.y < q.min.y || oc.y - he.y > q.max.y) continue;
        if (oc.z + he.z < q.min.z || oc.z - he.z > q.max.z) continue;
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------- step
void PhysicsWorld::step(float dt) {
    dt *= timeScale_;
    if (dt <= 0.0f) return;
    if (!gridBuilt_) buildGrid();
    dt = std::min(dt, 0.05f);
    // phys_substeps pins the substep count (1..8); 0 keeps the adaptive rule (dt / 7 ms).
    int substeps = substeps_ > 0 ? std::max(1, std::min(8, substeps_))
                                 : std::max(3, std::min(8, int(std::ceil(dt / 0.007f))));
    float h = dt / float(substeps);
    stats_ = Stats{};
    stats_.substeps = substeps;

    for (int s = 0; s < substeps; ++s) {
        // ---- integrate the awake bodies ----
        for (size_t i = 0; i < bodies_.size(); ++i) {
            RigidBody& b = bodies_[i];
            if (b.kind == BodyKind::Static || !b.dynamic) continue;
            if (b.sleeping) continue;
            b.linVel += gravity_ * h;
            b.linVel *= std::max(0.0f, 1.0f - b.linearDamping * airScale_ * h);
            b.angVel *= std::max(0.0f, 1.0f - b.angularDamping * airScale_ * h);
            stats_.awake++;
            float speed = glm::length(b.linVel);
            if (speed > 40.0f) b.linVel *= 40.0f / speed;
            float ang = glm::length(b.angVel);
            if (ang > 30.0f) b.angVel *= 30.0f / ang;
            b.prevPos = b.pos;
            b.prevWorldHalfExtents = b.worldHalfExtents();
            b.pos += b.linVel * h;
            // glm::quat is (w, x, y, z): the angular-velocity quaternion is (0, wx, wy, wz).
            // Passing (wx, wy, wz, 0) made it (w=wx, x=wy, y=wz, z=0) - a scrambled rotation
            // whose axis had nothing to do with the real angular velocity.
            Quat wq(0.0f, b.angVel.x, b.angVel.y, b.angVel.z);
            Quat q = b.orient + 0.5f * h * (wq * b.orient);
            float ql = glm::length(q);
            if (ql > 1e-8f) b.orient = q / ql;
            Mat3 R = b.rotationMatrix();
            b.invInertia = R * b.invInertiaLocal * glm::transpose(R);
            b.contacts = 0;
            b.grounded = false;
        }

        // ---- generate contacts: awake bodies against the static world / terrain ----
        contacts_.clear();
        for (size_t i = 0; i < bodies_.size(); ++i) {
            RigidBody& b = bodies_[i];
            if (b.kind == BodyKind::Static || !b.dynamic || b.sleeping) continue;
            if (b.collidesStatics) {
                Vec3 he = b.worldHalfExtents();
                Vec3 c = b.com();
                AABB q{c - he - Vec3(0.06f), c + he + Vec3(0.06f)};
                gridQuery(q, scratch_);
                for (int idx : scratch_) collideBodyStatic(int(i), staticGeometry_[size_t(idx)].box);
                collideBodyStaticMeshes(int(i));
                collideBodyTerrain(int(i));
            }
        }

        // ---- body/body contacts (AABB broadphase, sleepers wake on contact) ----
        for (size_t i = 0; i < bodies_.size(); ++i) {
            RigidBody& ai = bodies_[i];
            if (ai.kind != BodyKind::Dynamic) continue;
            const bool iAwake = ai.dynamic && !ai.sleeping;
            if (!ai.dynamic && !iAwake) continue;
            for (size_t j = i + 1; j < bodies_.size(); ++j) {
                RigidBody& bj = bodies_[j];
                const bool jAwake = bj.dynamic && !bj.sleeping;
                if (!iAwake && !jAwake) continue;
                // AABB reject before doing any shape work.
                Vec3 ha = ai.worldHalfExtents(), hb = bj.worldHalfExtents();
                Vec3 ca = ai.com(), cb = bj.com();
                if (ca.x + ha.x < cb.x - hb.x || ca.x - ha.x > cb.x + hb.x) continue;
                if (ca.y + ha.y < cb.y - hb.y || ca.y - ha.y > cb.y + hb.y) continue;
                if (ca.z + ha.z < cb.z - hb.z || ca.z - ha.z > cb.z + hb.z) continue;
                stats_.pairTests++;
                // A sleeping partner wakes only when the moving one is actually moving: a
                // settled body still gets small per-substep contact spikes, and letting
                // those wake its neighbours kept a whole pile awake forever.
                auto reallyMoving = [](const RigidBody& r) {
                    return glm::length(r.linVel) > 0.30f || glm::length(r.angVel) > 0.9f;
                };
                if (!iAwake && reallyMoving(bj)) { ai.sleeping = false; ai.sleepTimer = 0; }
                if (!jAwake && reallyMoving(ai)) { bj.sleeping = false; bj.sleepTimer = 0; }
                // Contacts are generated either way; the solver treats a body that is still
                // asleep as immovable (zero inverse mass).  Skipping the pair instead made
                // a body resting ON a sleeping one lose its support every other substep: it
                // fell a millimetre, woke its neighbour, was pushed back, fell again - the
                // "settled weapons never sleep" jitter.
                if (ai.shape == BodyShape::Mesh || bj.shape == BodyShape::Mesh) collideMeshPair(int(i), int(j));
                else collidePair(int(i), int(j));
            }
        }

        // ---- solve ----
        prepareContacts(h);
        solveContacts();
        solvePositions();

        // ---- rolling resistance for spheres / cylinders touching the ground ----
        // On a flat contact plane a clean roll satisfies v = w x n * r on the tangent
        // plane.  The mismatch d = w_t + n x v / r is what friction acts on; rolling
        // resistance is a second, weaker drag on the SAME mismatch (a real tyre's rolling
        // loss), so it slows a rolling ball without ever reversing its spin.
        for (auto& b : bodies_) {
            if (b.kind == BodyKind::Static || !b.dynamic || b.sleeping) continue;
            if (b.contacts <= 0 || !b.grounded) continue;
            if (b.shape == BodyShape::Box) continue;
            float k = b.shape == BodyShape::Sphere ? kRollSphere : kRollCylinder;
            Vec3 n(0, 1, 0);
            // A clean roll on the ground plane: w_t = n x v / r.  The angular velocity's
            // component along the normal is spin-in-place, not rolling, so it is left alone.
            Vec3 rollW = glm::cross(n, b.linVel) / std::max(b.radius, 1e-3f);
            Vec3 wT = b.angVel - n * glm::dot(b.angVel, n);
            float s = std::max(0.0f, glm::dot(wT, rollW)) / std::max(glm::dot(rollW, rollW), 1e-6f);
            s = std::min(s, 1.0f);   // w_t can never outrun the clean-roll value
            // Ease w_t towards s * rollW (the rolling part matching the current velocity);
            // the mismatch (a skid) bleeds into linear damping through friction, so scale the
            // rolling component down uniformly (never past zero) - that is the rolling drag.
            Vec3 target = rollW * s;
            Vec3 drift = wT - target;
            float decay = std::exp(-k * h);
            b.angVel = target * decay + drift * std::exp(-6.0f * h) + n * glm::dot(b.angVel, n);
        }

        // ---- settle damping: a body in contact that is already slow loses its residual
        // rocking (a gun balanced on one corner of its neighbour ticks back and forth at
        // ~1 rad/s for ever).  This only touches bodies that are touching something and
        // moving slowly, so a falling, sliding or thrown body is unaffected.
        for (auto& b : bodies_) {
            if (b.kind == BodyKind::Static || !b.dynamic || b.sleeping) continue;
            if (b.contacts <= 0) continue;
            float v2 = glm::length(b.linVel), w2 = glm::length(b.angVel);
            if (v2 < 0.30f && w2 < 1.6f) {
                float kd = std::exp(-5.0f * h);
                b.angVel *= kd;
                b.linVel *= std::exp(-2.5f * h);
            }
        }

        // ---- sleep bookkeeping ----
        for (auto& b : bodies_) {
            if (b.kind == BodyKind::Static || !b.dynamic || b.sleeping) continue;
            float lin = glm::length(b.linVel), ang = glm::length(b.angVel);
            float k = std::min(1.0f, h / 0.15f);
            b.sleepAvgLin += (lin - b.sleepAvgLin) * k;
            b.sleepAvgAng += (ang - b.sleepAvgAng) * k;
            bool still = b.sleepAvgLin < kSleepLinear && b.sleepAvgAng < kSleepAngular;
            b.contactGrace -= h;
            bool supported = b.contacts > 0 || b.grounded || b.contactGrace > 0.0f;
            if (still && supported) {
                b.sleepTimer += h;
                if (b.sleepTimer > kSleepTime) {
                    b.sleeping = true;
                    b.linVel = Vec3(0); b.angVel = Vec3(0);
                    b.sleepPos = b.pos;
                    b.sleepAvgLin = 0; b.sleepAvgAng = 0;
                    b.contactGrace = 0;
                }
            } else {
                // Decay instead of a hard reset: in a dense pile a body gets an isolated
                // nudge every few hundred ms from a neighbour settling, and resetting the
                // timer on every such spike kept a handful of bodies awake forever.
                b.sleepTimer = std::max(0.0f, b.sleepTimer - h * 2.0f);
            }
        }

        // Bodies whose sleep position was changed from outside (console teleport, map hack)
        // wake up on the next substep.
        for (auto& b : bodies_) {
            if (!b.sleeping) continue;
            if (glm::length(b.pos - b.sleepPos) > 0.05f) { b.sleeping = false; b.sleepTimer = 0; }
        }
    }

    // ---- once per step: drop sleepers that lost their support ----
    for (size_t i = 0; i < bodies_.size(); ++i) {
        RigidBody& b = bodies_[i];
        if (b.kind != BodyKind::Dynamic || !b.dynamic || !b.sleeping) continue;
        if (!supportCheck(int(i))) { b.sleeping = false; b.sleepTimer = 0; }
    }

    // Out-of-bounds guard (kept outside the substep loop: a clamp is a teleport, not a
    // contact, and it should not be repeated for every substep of the same frame).
    for (auto& b : bodies_) {
        if (b.kind == BodyKind::Static || !b.dynamic) continue;
        clampToBounds(b);
    }
}

bool PhysicsWorld::raycastStatic(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal) const {
    if (!gridBuilt_) return false;
    // March the ray through the grid cells (3D DDA) and test only the boxes in them.
    Vec3 end = origin + dir * maxDist;
    AABB seg{glm::min(origin, end), glm::max(origin, end)};
    std::vector<int> cand;
    gridQuery(seg, cand);
    std::sort(cand.begin(), cand.end());
    cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    bool found = false;
    float best = maxDist;
    // Triangle meshes first, so the box pass can start from their closest hit.
    {
        Vec3 mh, mn; int mm = 0;
        if (raycastStaticMeshes(origin, dir, maxDist, mh, mn, mm)) {
            float t = glm::dot(mh - origin, dir);
            if (t <= best) { best = t; hit = mh; normal = mn; found = true; }
        }
    }
    for (int idx : cand) {
        const auto& b = staticGeometry_[size_t(idx)].box;
        float tmin = 0, tmax = best;
        Vec3 nrm(0,1,0);
        bool ok = true;
        for (int i = 0; i < 3; ++i) {
            if (std::abs(dir[i]) < 1e-7f) {
                if (origin[i] < b.min[i] || origin[i] > b.max[i]) { ok = false; break; }
            } else {
                float inv = 1.0f / dir[i];
                float t1 = (b.min[i] - origin[i]) * inv;
                float t2 = (b.max[i] - origin[i]) * inv;
                float tnear = std::min(t1, t2), tfar = std::max(t1, t2);
                float sign = -1.0f;
                if (t1 > t2) sign = 1.0f;
                if (tnear > tmin) { tmin = tnear; nrm = Vec3(0); nrm[i] = sign; }
                tmax = std::min(tmax, tfar);
                if (tmin > tmax) { ok = false; break; }
            }
        }
        if (ok && tmin <= best) { best = tmin; hit = origin + dir * tmin; normal = nrm; found = true; }
    }
    return found;
}


bool PhysicsWorld::raycastStaticMeshes(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit,
                                       Vec3& normal, int& material) const {
    if (staticMeshes_.empty()) return false;
    Vec3 end = origin + dir * maxDist;
    AABB seg{glm::min(origin, end), glm::max(origin, end)};
    std::vector<int> cand;
    gridQueryMeshes(seg, cand);
    bool found = false;
    float best = maxDist;
    for (int idx : cand) {
        const StaticMesh& sm = staticMeshes_[size_t(idx)];
        if (!sm.mesh) continue;
        // Cheap world-AABB reject before the local ray.
        Vec3 inv(std::abs(dir.x) > 1e-9f ? 1.0f / dir.x : 1e9f,
                 std::abs(dir.y) > 1e-9f ? 1.0f / dir.y : 1e9f,
                 std::abs(dir.z) > 1e-9f ? 1.0f / dir.z : 1e9f);
        float tn;
        bool inside = origin.x >= sm.box.min.x && origin.x <= sm.box.max.x &&
                      origin.y >= sm.box.min.y && origin.y <= sm.box.max.y &&
                      origin.z >= sm.box.min.z && origin.z <= sm.box.max.z;
        if (!inside) {
            float t1 = (sm.box.min.x - origin.x) * inv.x, t2 = (sm.box.max.x - origin.x) * inv.x;
            float tmin = std::min(t1, t2), tmax = std::max(t1, t2);
            t1 = (sm.box.min.y - origin.y) * inv.y; t2 = (sm.box.max.y - origin.y) * inv.y;
            tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
            t1 = (sm.box.min.z - origin.z) * inv.z; t2 = (sm.box.max.z - origin.z) * inv.z;
            tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
            if (tmax < std::max(tmin, 0.0f) || tmin > best) continue;
            tn = tmin;
        } else tn = 0.0f;
        (void)tn;
        Vec3 lo = Vec3(sm.invXform * Vec4(origin, 1.0f));
        Vec3 ld = glm::mat3(sm.invXform) * dir;
        float ldl = glm::length(ld);
        if (ldl < 1e-9f) continue;
        ld /= ldl;
        float lt; Vec3 ln; int tri;
        if (!sm.mesh->raycast(lo, ld, best * ldl, lt, ln, tri)) continue;
        float t = lt / ldl;
        if (t < 0 || t > best) continue;
        Vec3 nW = glm::transpose(glm::mat3(sm.invXform)) * ln;
        float nl = glm::length(nW);
        if (nl > 1e-9f) nW /= nl;
        if (glm::dot(nW, dir) > 0.0f) nW = -nW;             // face the ray origin
        best = t; found = true;
        hit = origin + dir * t;
        normal = nW;
        material = sm.boundary ? -1 : sm.material;
    }
    return found;
}

bool PhysicsWorld::capsuleVsMeshes(const Vec3& foot, float radius, float height, Vec3& push) const {
    if (staticMeshes_.empty()) return false;
    const float r = radius;
    float segMinY = foot.y + r;
    float segMaxY = foot.y + height - r;
    if (segMaxY < segMinY) { float mid = foot.y + height * 0.5f; segMinY = segMaxY = mid; }
    // The capsule is the axis segment swept by radius r, so its bounding box spans the
    // WHOLE capsule: [foot.y, foot.y + height] in Y, not just the axis segment
    // [foot.y + r, foot.y + height - r].  With the segment range as the query box, a
    // surface under the feet (a car roof at foot.y, a boulder top) was outside the query,
    // the mesh instance was rejected by its box test, and the capsule fell through the
    // very thing it was standing on; it only got pushed back once its axis dropped below
    // the roof, teleporting between "in the roof" and "on the roof" every few frames.
    AABB q;
    q.min = Vec3(foot.x - r, foot.y, foot.z - r);
    q.max = Vec3(foot.x + r, foot.y + height, foot.z + r);
    std::vector<int> cand;
    gridQueryMeshes(q, cand);
    bool hitAny = false;
    float bestD = 1e30f;              // nearest WORLD distance found so far
    std::vector<int> tris;
    for (int idx : cand) {
        const StaticMesh& sm = staticMeshes_[size_t(idx)];
        if (!sm.mesh) continue;
        if (sm.box.max.x < q.min.x || sm.box.min.x > q.max.x) continue;
        if (sm.box.max.y < q.min.y || sm.box.min.y > q.max.y) continue;
        if (sm.box.max.z < q.min.z || sm.box.min.z > q.max.z) continue;
        Vec3 l0 = Vec3(sm.invXform * Vec4(Vec3(foot.x, segMinY, foot.z), 1.0f));
        Vec3 l1 = Vec3(sm.invXform * Vec4(Vec3(foot.x, segMaxY, foot.z), 1.0f));
        float rLocal = r / std::max(sm.scale, 1e-4f);
        tris.clear();
        Vec3 pad(rLocal + 0.02f);
        sm.mesh->queryAABB(glm::min(l0, l1) - pad, glm::max(l0, l1) + pad, tris);
        for (int ti : tris) {
            const Vec3& a = sm.mesh->verts[sm.mesh->tris[size_t(ti) * 3]];
            const Vec3& b = sm.mesh->verts[sm.mesh->tris[size_t(ti) * 3 + 1]];
            const Vec3& c = sm.mesh->verts[sm.mesh->tris[size_t(ti) * 3 + 2]];
            Vec3 cs, ct;
            float d = closestSegmentTriangle(l0, l1, a, b, c, cs, ct);
            // `d` is in MESH-LOCAL units and the instance is scaled (`sm.scale`), so every
            // comparison and every penetration below must be done in world metres: the
            // old code compared the local distance with the local radius (fine) but then
            // computed `r - d` with the WORLD radius and the LOCAL distance.  On a scaled
            // boulder (scale 2.04) a 0.006 m contact became a 0.22 m shove, and the
            // capsule was thrown back and forth along the mesh slope every few frames -
            // the "sawtooth" jitter (dz ~ +0.10 / -0.08) when walking into a rock.
            const float dW = d * sm.scale;
            const float rW = r;
            if (d >= rLocal || dW >= bestD) continue;
            // Push in world space.  The direction must come from the triangle's authored
            // outward normal, not from "triangle -> capsule axis point": when the axis is
            // INSIDE a closed mesh (a car cabin, a trunk, a boulder) the closest triangle
            // can be behind the point, so "away from the triangle" pushed the capsule
            // deeper inside - the player got stuck in / spat out of the model.  The signed
            // distance along the outward normal tells which side the capsule is on, and an
            // interior point is pushed out through the nearest face by (r + d).
            const Vec3 nL = sm.mesh->triNormals[size_t(ti)];
            const Mat3 N3 = glm::transpose(glm::inverse(Mat3(sm.xform)));
            Vec3 nW = N3 * nL;
            float nl = glm::length(nW);
            nW = nl > 1e-6f ? nW / nl : Vec3(0, 1, 0);
            Vec3 ws = Vec3(sm.xform * Vec4(cs, 1.0f));
            Vec3 wt = Vec3(sm.xform * Vec4(ct, 1.0f));
            Vec3 delta = ws - wt;
            float dl = glm::length(delta);
            const float sd = glm::dot(delta, nW);
            Vec3 dir;
            float amount;
            if (sd < 0.0f) {
                // The axis is behind the outward face: the capsule is inside the solid.
                dir = nW;
                amount = rW + dW;                  // clear the face and the radius
            } else {
                dir = dl > 1e-6f ? delta / dl : nW;
                amount = rW - dW;
            }
            bestD = dW;
            push = dir * (amount + 1e-4f);
            hitAny = true;
        }
    }
    return hitAny;
}

bool PhysicsWorld::raycastBodies(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal, RigidBody** body) const {
    bool found = false;
    float best = maxDist;
    if (body) *body = nullptr;
    for (auto& rb : bodies_) {
        if (rb.kind == BodyKind::Static) continue;
        if (!rb.collidesBodies) continue;                      // collision proxy duplicates statics
        if (rb.shape == BodyShape::Mesh && rb.mesh) {
            // Exact triangle ray in the body's local frame.
            const Mat4 m = rb.transform();
            const Mat4 inv = glm::inverse(m);
            Vec3 lo = Vec3(inv * Vec4(origin, 1.0f));
            Vec3 ld = glm::mat3(inv) * dir;
            float ldl = glm::length(ld);
            if (ldl < 1e-9f) continue;
            ld /= ldl;
            float lt; Vec3 ln; int tri;
            if (!rb.mesh->raycast(lo, ld, maxDist / ldl, lt, ln, tri)) continue;
            float t = lt / ldl;
            if (t < 0 || t > best) continue;
            Vec3 nW = glm::transpose(glm::mat3(inv)) * ln;
            float nl = glm::length(nW);
            if (nl > 1e-9f) nW /= nl;
            if (glm::dot(nW, dir) > 0.0f) nW = -nW;            // face the shooter
            best = t; found = true;
            hit = origin + dir * t;
            normal = nW;
            if (body) *body = const_cast<RigidBody*>(&rb);
            continue;
        }
        Vec3 oc = origin - rb.com();
        float r = rb.supportRadius() * 0.95f;
        float bq = glm::dot(oc, dir), cq = glm::dot(oc, oc) - r*r;
        float disc = bq*bq - cq;
        if (disc < 0) continue;
        float t = -bq - std::sqrt(disc);
        if (t < 0 || t > best) continue;
        best = t; found = true;
        hit = origin + dir * t;
        Vec3 d = hit - rb.com();
        normal = glm::length(d) > 1e-5f ? glm::normalize(d) : Vec3(0, 1, 0);
        if (body) *body = const_cast<RigidBody*>(&rb);
    }
    return found;
}

} // namespace enc
