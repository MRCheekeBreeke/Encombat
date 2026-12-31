#pragma once
#include "common.hpp"
#include <functional>

namespace enc {

struct AABB { Vec3 min, max; };

enum class BodyShape { Box, Sphere, Cylinder };

// Custom 6-DOF rigid body: position, orientation quaternion, linear & angular velocity,
// world-space inverse inertia tensor, impulse solver with Coulomb friction.
struct RigidBody {
    int id = 0;
    BodyShape shape = BodyShape::Box;
    Vec3 halfExtents{0.5f};
    float radius = 0.5f;
    float mass = 1.0f, invMass = 1.0f;
    Vec3 pos{0};
    Quat orient = Quat(1,0,0,0);
    Vec3 linVel{0}, angVel{0};
    Mat3 invInertiaLocal = Mat3(1.0f);
    Mat3 invInertia = Mat3(1.0f);
    float restitution = 0.25f, friction = 0.55f;
    float linearDamping = 0.02f, angularDamping = 0.05f;
    bool sleeping = false;
    float sleepTimer = 0;
    std::string model;
    std::string material;
    Vec3 color{0.5f};
    bool dynamic = true;
    // Physics bookkeeping
    Vec3 homePos{0};             // spawn position: restored if the body escapes the level
    Vec3 sleepPos{0};            // position when it went to sleep (external teleport wakes it)
    Vec3 prevPos{0};             // position at the start of the current substep (entry-side tests)
    Vec3 prevWorldHalfExtents{0.5f};
    bool collidesStatics = true; // false for decorative levitating objects
    int contacts = 0;            // contacts resolved this step (for sleeping)
    bool grounded = false;       // had an upward-facing contact this step

    void setMass(float m);
    void updateInertia();
    Mat3 rotationMatrix() const { return glm::mat3_cast(orient); }
    Mat4 transform() const {
        return glm::translate(glm::identity<Mat4>(), pos) * glm::mat4_cast(orient);
    }
    float supportRadius() const {
        return shape == BodyShape::Box ? glm::length(halfExtents) : radius;
    }
    // World-space half extents of the oriented bounding box along the world axes.
    Vec3 worldHalfExtents() const {
        Mat3 R = rotationMatrix();
        Vec3 he = shape == BodyShape::Box ? halfExtents : Vec3(radius);
        return Vec3(
            std::abs(R[0].x) * he.x + std::abs(R[1].x) * he.y + std::abs(R[2].x) * he.z,
            std::abs(R[0].y) * he.x + std::abs(R[1].y) * he.y + std::abs(R[2].y) * he.z,
            std::abs(R[0].z) * he.x + std::abs(R[1].z) * he.y + std::abs(R[2].z) * he.z);
    }
    // Lowest point of the body along -Y (used for sleeping support checks).
    float bottom() const { return pos.y - worldHalfExtents().y; }
};

// Vertical capsule (hemispherical caps approximated by a line segment with radius) versus
// static AABB resolution. `foot` is the FEET position; the capsule occupies [y, y+height].
// Returns true and fills `push` with the smallest translation that separates them.
inline bool capsuleVsAABB(const Vec3& foot, float radius, float height, const AABB& box, Vec3& push) {
    push = Vec3(0);
    const float r = radius;
    float segMinY = foot.y + r;
    float segMaxY = foot.y + height - r;
    if (segMaxY < segMinY) { float mid = foot.y + height * 0.5f; segMinY = segMaxY = mid; }
    // Signed distance from the vertical segment axis to the box along each axis.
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
        // Direction from the closest box point towards the segment.
        Vec3 dir(0);
        if (!yOverlap) dir.y = (segMinY > box.max.y) ? 1.0f : -1.0f;
        if (foot.x < box.min.x) dir.x = -1.0f; else if (foot.x > box.max.x) dir.x = 1.0f;
        if (foot.z < box.min.z) dir.z = -1.0f; else if (foot.z > box.max.z) dir.z = 1.0f;
        float l = glm::length(dir);
        if (l < 1e-6f) return false;
        push = dir * ((r - dist) / l);
        return true;
    }
    // The segment axis is inside the box: leave through the nearest face. The capsule is
    // rounded in X/Z, so the horizontal faces include the radius too.
    float pen[6] = {
        foot.x + r - box.min.x,          // -X
        box.max.x - (foot.x - r),        // +X
        foot.z + r - box.min.z,          // -Z
        box.max.z - (foot.z - r),        // +Z
        foot.y + height - box.min.y,     // down (lowest point clears the box floor)
        box.max.y - foot.y,              // up   (highest point clears the box ceiling)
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

class PhysicsWorld {
public:
    void setGravity(const Vec3& g) { gravity_ = g; }
    const Vec3& gravity() const { return gravity_; }
    void addStaticBox(const Vec3& center, const Vec3& size, const std::string& tag = "");
    RigidBody& addBody(const RigidBody& b);
    void clear();
    void step(float dt);
    void applyImpulseAt(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) { applyImpulse(b, impulse, worldPoint); }
    // sphere/ray cast against static geometry and dynamic bodies
    bool raycastStatic(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal) const;
    const std::vector<RigidBody>& bodies() const { return bodies_; }
    std::vector<RigidBody>& bodiesMut() { return bodies_; }
    const std::vector<AABB>& statics() const { return statics_; }
    size_t bodyCount() const { return bodies_.size(); }
    size_t staticCount() const { return statics_.size(); }
    // World limits: bodies are clamped horizontally and restored to their spawn point when
    // they fall out of the level, so props can never "fly off the map" forever.
    void setBounds(const Vec3& min, const Vec3& max) { boundsMin_ = min; boundsMax_ = max; hasBounds_ = true; }
    void clearBounds() { hasBounds_ = false; }
    // Terrain heightfield support: returns the ground height at (x,z), or <= -1e8 where there
    // is no terrain. Rigid bodies resolve against it (props settle on hills, not through them).
    void setTerrain(std::function<float(float, float)> fn) { terrain_ = std::move(fn); }
    int respawns() const { return respawnCount_; }
    bool raycastBodies(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal, RigidBody** body) const;
private:
    Vec3 gravity_{0, -9.81f, 0};
    std::vector<AABB> statics_;
    std::vector<std::string> staticTags_;
    std::vector<RigidBody> bodies_;
    Vec3 boundsMin_{-1e9f}, boundsMax_{1e9f};
    bool hasBounds_ = false;
    int respawnCount_ = 0;
    std::function<float(float, float)> terrain_;
    void resolveTerrain(RigidBody& b);
    void applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint);
    void resolveStatic(RigidBody& b, const AABB& box);
    void resolvePair(RigidBody& a, RigidBody& b);
    void clampToBounds(RigidBody& b);
};

} // namespace enc
