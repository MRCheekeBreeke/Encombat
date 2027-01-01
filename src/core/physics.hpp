#pragma once
#include "common.hpp"
#include <functional>

namespace enc {

struct AABB { Vec3 min, max; };

// Static scene geometry used for collision, ray casts and spatial queries.
// Level boxes, terrain and prop fields are packed into one flat array and indexed by a
// BVH so traces and capsule sweeps no longer walk thousands of AABBs per query.
struct StaticBox { AABB box; int material = 0; bool boundary = false; int tag = 0; };

// Two kinds of physical entities exist in Encombat:
//   * Dynamic: simulated rigid bodies (crates, barrels, thrown weapons, debris) — full
//     6-DOF integration with impulses, friction, restitution and sleeping.
//   * Static: never move, provide collision to everything else (level geometry, terrain,
//     solid props). They can be queried but do not participate in the solver.
enum class BodyKind { Dynamic, Static };
enum class BodyShape { Box, Sphere, Cylinder };

// Custom 6-DOF rigid body...
struct RigidBody {
    int id = 0;
    BodyKind kind = BodyKind::Dynamic;
    BodyShape shape = BodyShape::Box;
    Vec3 halfExtents{0.5f};
    // Centre of the collision shape in the body's local frame. Weapons are authored with
    // the origin at the receiver, so their bounding box is NOT centred on the origin; the
    // box is fitted to the mesh bounds and this offset keeps the two aligned (rendering
    // still uses `pos`/`orient` as the mesh origin).
    Vec3 localCenter{0};
    float radius = 0.5f;
    float mass = 1.0f, invMass = 1.0f;
    Vec3 pos{0};
    Quat orient = Quat(1,0,0,0);
    Vec3 linVel{0}, angVel{0};
    Mat3 invInertiaLocal = Mat3(1.0f);
    Mat3 invInertia = Mat3(1.0f);
    float restitution = 0.20f, friction = 0.70f;
    float linearDamping = 0.06f, angularDamping = 0.14f;
    bool sleeping = false;
    float sleepTimer = 0;
    // Smoothed speed used by the sleep test.  A body perched on another body rocks: its
    // velocity spikes to ~0.1 m/s for one substep and drops back to zero.  An instantaneous
    // threshold either lets the spikes keep it awake forever (the pile jitter) or puts a
    // genuinely moving body to sleep.  Averaged over ~0.15 s the spikes vanish and only
    // sustained motion counts.
    float sleepAvgLin = 0.0f, sleepAvgAng = 0.0f;
    // Grace period after the last contact.  A resting body is pushed out of the floor by
    // the position solver every other substep and then falls ~1 mm back: it misses a
    // contact for one substep, which used to count as "not supported" and kept resetting
    // the sleep timer of a perfectly motionless body.
    float contactGrace = 0.0f;
    std::string model;
    std::string material;
    Vec3 color{0.5f};
    bool dynamic = true;
    // Physics bookkeeping
    Vec3 homePos{0};
    Vec3 sleepPos{0};
    Vec3 prevPos{0};
    Vec3 prevWorldHalfExtents{0.5f};
    bool collidesStatics = true;
    int contacts = 0;
    bool grounded = false;
    // Owner tag used by gameplay (weapon pickups spawn bodies here; 0 = generic prop)
    int ownerKind = 0;
    uint32_t ownerId = 0;
    // Set after the first bounds clamp so a body that starts outside the playable box is
    // relocated once instead of spamming a warning every substep.
    bool boundsWarned = false;

    void setMass(float m);
    void updateInertia();
    Mat3 rotationMatrix() const { return glm::mat3_cast(orient); }
    Mat4 transform() const {
        return glm::translate(glm::identity<Mat4>(), pos) * glm::mat4_cast(orient);
    }
    // World-space centre of mass (= centre of the collision shape).
    Vec3 com() const { return pos + rotationMatrix() * localCenter; }
    float supportRadius() const {
        return shape == BodyShape::Box ? glm::length(halfExtents) : std::max(radius, halfExtents.y);
    }
    Vec3 worldHalfExtents() const {
        Mat3 R = rotationMatrix();
        Vec3 he = shape == BodyShape::Box ? halfExtents : Vec3(radius, halfExtents.y > 0 ? halfExtents.y : radius, radius);
        return Vec3(
            std::abs(R[0].x) * he.x + std::abs(R[1].x) * he.y + std::abs(R[2].x) * he.z,
            std::abs(R[0].y) * he.x + std::abs(R[1].y) * he.y + std::abs(R[2].y) * he.z,
            std::abs(R[0].z) * he.x + std::abs(R[1].z) * he.y + std::abs(R[2].z) * he.z);
    }
    float bottom() const { return com().y - worldHalfExtents().y; }
};

// Vertical capsule versus static AABB resolution (used by the player controller).
// `foot` is the FEET position; the capsule occupies [y, y+height].
inline bool capsuleVsAABB(const Vec3& foot, float radius, float height, const AABB& box, Vec3& push) {
    push = Vec3(0);
    const float r = radius;
    float segMinY = foot.y + r;
    float segMaxY = foot.y + height - r;
    if (segMaxY < segMinY) { float mid = foot.y + height * 0.5f; segMinY = segMaxY = mid; }
    float dx = 0.0f;
    if (foot.x < box.min.x) dx = box.min.x - foot.x;
    else if (foot.x > box.max.x) dx = foot.x - box.max.x;
    float dz = 0.0f;
    if (foot.z < box.min.z) dz = box.min.z - foot.z;
    else if (foot.z > box.max.z) dz = foot.z - box.max.z;
    float dy = 0.0f;
    bool yOverlap = !(segMaxY < box.min.y || segMinY > box.max.y);
    if (!yOverlap) dy = segMinY > box.max.y ? (segMinY - box.max.y) : (box.min.y - segMaxY);
    if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist >= r) return false;
        Vec3 dir(0);
        if (!yOverlap) dir.y = (segMinY > box.max.y) ? 1.0f : -1.0f;
        if (foot.x < box.min.x) dir.x = -1.0f; else if (foot.x > box.max.x) dir.x = 1.0f;
        if (foot.z < box.min.z) dir.z = -1.0f; else if (foot.z > box.max.z) dir.z = 1.0f;
        float l = glm::length(dir);
        if (l < 1e-6f) return false;
        push = dir * ((r - dist) / l);
        return true;
    }
    float pen[6] = {
        foot.x + r - box.min.x,
        box.max.x - (foot.x - r),
        foot.z + r - box.min.z,
        box.max.z - (foot.z - r),
        foot.y + height - box.min.y,
        box.max.y - foot.y,
    };
    static const Vec3 dirs[6] = {
        Vec3(-1,0,0), Vec3(1,0,0), Vec3(0,0,-1), Vec3(0,0,1), Vec3(0,-1,0), Vec3(0,1,0)
    };
    int best = 0;
    for (int i = 1; i < 6; ++i) if (pen[i] < pen[best]) best = i;
    if (pen[best] <= 0.0f) return false;
    push = dirs[best] * pen[best];
    return true;
}

// One contact point produced while a substep is assembled and consumed by the sequential
// impulse solver.  `a` is the index of body A (-1 = static world geometry), `b` the index
// of body B; `normal` is a unit vector pointing from A to B, so a normal impulse +J*normal
// is applied to B and -J*normal to A.  `depth` is the penetration at the moment the contact
// was created; `jn`, `jt1`, `jt2` are the impulses accumulated over the solver iterations.
struct PhysContact {
    int a = -1, b = -1;
    Vec3 point{0}, normal{0, 1, 0};
    float depth = 0.0f;
    float mu = 0.6f;                 // Coulomb friction coefficient (already scaled)
    float bounce = 0.0f;             // restitution target speed (m/s)
    float bias = 0.0f;               // Baumgarte penetration-correction speed (m/s)
    float jn = 0.0f, jt1 = 0.0f, jt2 = 0.0f;
    Vec3 rA{0}, rB{0};               // contact arms from each centre of mass
    Vec3 t1{1, 0, 0}, t2{0, 0, 1};   // tangent basis of the contact plane
    float kn = 0.0f, kt1 = 0.0f, kt2 = 0.0f;   // inverse effective masses
};

class PhysicsWorld {
public:
    void setGravity(const Vec3& g) { gravity_ = g; }
    const Vec3& gravity() const { return gravity_; }
    // Global solver knobs (cvars phys_*): friction scaling, aerodynamic drag scale, the
    // fixed substep count (0 = automatic from dt) and a simulation timescale that scales the
    // dt handed to step() without touching gameplay timers.
    void setFrictionScale(float s) { frictionScale_ = std::max(0.0f, s); }
    float frictionScale() const { return frictionScale_; }
    void setAirScale(float s) { airScale_ = std::max(0.0f, s); }
    float airScale() const { return airScale_; }
    void setSubsteps(int n) { substeps_ = std::max(0, n); }
    int substeps() const { return substeps_; }
    void setTimeScale(float s) { timeScale_ = std::max(0.0f, s); }
    float timeScale() const { return timeScale_; }
    // Diagnostics: number of body/substep contact resolutions and pairs tested in the last step.
    struct Stats { int substeps = 0, contacts = 0, pairTests = 0, awake = 0; };
    Stats lastStats() const { return stats_; }
    void addStaticBox(const Vec3& center, const Vec3& size, const std::string& tag = "", int material = 0);
    RigidBody& addBody(const RigidBody& b);
    void removeBodyById(uint32_t ownerId, int ownerKind);
    void clear();                 // everything, including map statics (map unload only)
    void clearDynamic();          // gameplay entities only: keeps map statics + broadphase
    void step(float dt);
    void applyImpulseAt(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) { applyImpulse(b, impulse, worldPoint); }
    bool raycastStatic(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal) const;
    const std::vector<RigidBody>& bodies() const { return bodies_; }
    std::vector<RigidBody>& bodiesMut() { return bodies_; }
    const std::vector<AABB>& statics() const { return staticBoxes_; }
    const std::vector<StaticBox>& staticGeometry() const { return staticGeometry_; }
    size_t bodyCount() const { return bodies_.size(); }
    size_t staticCount() const { return staticBoxes_.size(); }
    void setBounds(const Vec3& min, const Vec3& max) { boundsMin_ = min; boundsMax_ = max; hasBounds_ = true; }
    void clearBounds() { hasBounds_ = false; }
    void setTerrain(std::function<float(float, float)> fn) { terrain_ = std::move(fn); }
    int respawns() const { return respawnCount_; }
    bool raycastBodies(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal, RigidBody** body) const;
    // Broadphase: returns indices of static boxes whose AABB overlaps `q`.
    void queryStatics(const AABB& q, std::vector<int>& out) const;
    RigidBody* bodyById(uint32_t ownerId, int ownerKind);
    // Spatial hash build (called once per map load / after prop spawns).
    void rebuildBroadphase();
private:
    Vec3 gravity_{0, -9.81f, 0};
    std::vector<AABB> staticBoxes_;
    std::vector<StaticBox> staticGeometry_;
    std::vector<std::string> staticTags_;
    std::vector<RigidBody> bodies_;
    Vec3 boundsMin_{-1e9f}, boundsMax_{1e9f};
    bool hasBounds_ = false;
    int respawnCount_ = 0;
    std::function<float(float, float)> terrain_;
    // Uniform grid broadphase over static geometry: cell -> list of static indices.
    float gridCell_ = 8.0f;
    Vec3 gridOrigin_{0};
    int gx_ = 0, gy_ = 0, gz_ = 0;
    bool gridBuilt_ = false;
    std::vector<std::vector<int>> grid_;
    mutable std::vector<int> scratch_;
    std::vector<PhysContact> contacts_;
    void buildGrid();
    void gridInsert(int idx, const AABB& box);
    void gridQuery(const AABB& q, std::vector<int>& out) const;
    // --- contact generation (runs once per substep, before the solver) --------------------
    // `collideBodyStatic` tests one body's shape against one static AABB; `collideBodyTerrain`
    // against the heightfield; `collidePair` against another body. All three append to
    // `contacts_` through `addContact` (which also maintains the grounded/contact counters).
    void collideBodyStatic(int bi, const AABB& box);
    void collideBodyTerrain(int bi);
    void collidePair(int ia, int ib);
    void addContact(int a, int b, const Vec3& point, const Vec3& normal, float depth);
    void prepareContacts(float h);
    void solveContacts();
    void solvePositions();
    bool supportCheck(int idx);
    void applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint);
    void clampToBounds(RigidBody& b);
    float frictionScale_ = 1.0f;
    float airScale_ = 1.0f;
    int substeps_ = 0;
    float timeScale_ = 1.0f;
    Stats stats_;
};

} // namespace enc
