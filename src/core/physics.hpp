#pragma once
#include "common.hpp"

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

    void setMass(float m);
    void updateInertia();
    Mat3 rotationMatrix() const { return glm::mat3_cast(orient); }
    Mat4 transform() const {
        return glm::translate(glm::identity<Mat4>(), pos) * glm::mat4_cast(orient);
    }
    float supportRadius() const {
        return shape == BodyShape::Box ? glm::length(halfExtents) : radius;
    }
};

class PhysicsWorld {
public:
    void setGravity(const Vec3& g) { gravity_ = g; }
    void addStaticBox(const Vec3& center, const Vec3& size, const std::string& tag = "");
    RigidBody& addBody(const RigidBody& b);
    void clear();
    void step(float dt);
    void applyImpulseAt(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) { applyImpulse(b, impulse, worldPoint); }
    // sphere/ray cast against static geometry and dynamic bodies
    bool raycastStatic(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal) const;
    const std::vector<RigidBody>& bodies() const { return bodies_; }
    const std::vector<AABB>& statics() const { return statics_; }
    size_t bodyCount() const { return bodies_.size(); }
    size_t staticCount() const { return statics_.size(); }
private:
    Vec3 gravity_{0, -9.81f, 0};
    std::vector<AABB> statics_;
    std::vector<std::string> staticTags_;
    std::vector<RigidBody> bodies_;
    void applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint);
    void resolveStatic(RigidBody& b, const AABB& box);
    void resolvePair(RigidBody& a, RigidBody& b);
};

} // namespace enc
