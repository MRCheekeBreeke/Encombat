#include "physics.hpp"

namespace enc {

void RigidBody::setMass(float m) {
    mass = m;
    invMass = m > 0.0001f ? 1.0f / m : 0.0f;
    dynamic = invMass > 0;
    updateInertia();
}

void RigidBody::updateInertia() {
    if (!dynamic) { invInertiaLocal = Mat3(0.0f); invInertia = Mat3(0.0f); return; }
    float x = halfExtents.x * 2, y = halfExtents.y * 2, z = halfExtents.z * 2;
    Vec3 I;
    if (shape == BodyShape::Sphere || shape == BodyShape::Cylinder) {
        float r = shape == BodyShape::Sphere ? radius : std::max(radius, halfExtents.y);
        I = Vec3(0.4f * mass * r * r);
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

void PhysicsWorld::addStaticBox(const Vec3& center, const Vec3& size, const std::string& tag) {
    statics_.push_back({center - size * 0.5f, center + size * 0.5f});
    staticTags_.push_back(tag);
}

RigidBody& PhysicsWorld::addBody(const RigidBody& b) {
    bodies_.push_back(b);
    RigidBody& r = bodies_.back();
    r.id = int(bodies_.size());
    r.updateInertia();
    return r;
}

void PhysicsWorld::clear() {
    bodies_.clear(); statics_.clear(); staticTags_.clear();
}

void PhysicsWorld::applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) {
    if (!b.dynamic) return;
    Vec3 r = worldPoint - b.pos;
    b.linVel += impulse * b.invMass;
    b.angVel += b.invInertia * glm::cross(r, impulse);
    b.sleeping = false;
    b.sleepTimer = 0;
}

void PhysicsWorld::resolveStatic(RigidBody& b, const AABB& box) {
    // Full 15-axis SAT test between the oriented body box and the static AABB:
    // 3 world axes, 3 body axes, 9 cross products. Uses the minimum-penetration axis.
    Mat3 R = b.rotationMatrix();
    Vec3 axes[3] = {R[0], R[1], R[2]};
    Vec3 boxCenter = (box.min + box.max) * 0.5f;
    Vec3 half = (box.max - box.min) * 0.5f;

    Vec3 bestN(0, 1, 0);
    float bestDepth = 1e9f;
    bool separated = false;

    auto testAxis = [&](const Vec3& rawAxis) {
        float len = glm::length(rawAxis);
        if (len < 1e-5f) return;               // degenerate cross product
        Vec3 axis = rawAxis / len;
        float rA = 0.0f;
        for (int i = 0; i < 3; ++i) rA += b.halfExtents[i] * std::abs(glm::dot(axis, axes[i]));
        float rB = half.x * std::abs(axis.x) + half.y * std::abs(axis.y) + half.z * std::abs(axis.z);
        float dist = glm::dot(b.pos - boxCenter, axis);
        float depth = rA + rB - std::abs(dist);
        if (depth <= 0.0f) { separated = true; return; }
        if (depth < bestDepth) {
            bestDepth = depth;
            bestN = dist >= 0.0f ? axis : -axis;
        }
    };

    testAxis(Vec3(1,0,0)); testAxis(Vec3(0,1,0)); testAxis(Vec3(0,0,1));
    testAxis(axes[0]); testAxis(axes[1]); testAxis(axes[2]);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            testAxis(glm::cross(axes[i], Vec3(j == 0 ? 1.0f : 0.0f, j == 1 ? 1.0f : 0.0f, j == 2 ? 1.0f : 0.0f)));

    if (separated || bestDepth > 1e8f) return;

    // Support point (deepest corner of the body along -bestN)
    Vec3 support(0);
    for (int i = 0; i < 3; ++i) {
        float sgn = glm::dot(-bestN, axes[i]) > 0 ? 1.0f : -1.0f;
        support += axes[i] * (b.halfExtents[i] * sgn);
    }
    // Guard against absurd depths (should never happen with correct SAT)
    float depth = std::min(bestDepth, 1.0f);
    b.pos += bestN * (depth + 0.0005f);

    Vec3 contact = b.pos + support;
    Vec3 r = contact - b.pos;
    Vec3 velAtContact = b.linVel + glm::cross(b.angVel, r);
    float vn = glm::dot(velAtContact, bestN);
    if (vn >= 0) return;

    float rn = glm::dot(glm::cross(b.invInertia * glm::cross(r, bestN), r), bestN);
    float denom = b.invMass + rn;
    if (denom <= 1e-8f) return;
    float e = std::abs(vn) > 1.0f ? b.restitution : 0.0f;
    float j = -(1.0f + e) * vn / denom;
    applyImpulse(b, bestN * j, contact);

    // Coulomb friction
    Vec3 vt = velAtContact - bestN * vn;
    float vtLen = glm::length(vt);
    if (vtLen > 1e-5f) {
        Vec3 t = vt / vtLen;
        float rt = glm::dot(glm::cross(b.invInertia * glm::cross(r, t), r), t);
        float jt = -vtLen / (b.invMass + rt);
        jt = clampf(jt, -j * b.friction, j * b.friction);
        applyImpulse(b, t * jt, contact);
    }
}

void PhysicsWorld::resolvePair(RigidBody& a, RigidBody& b) {
    Vec3 delta = b.pos - a.pos;
    float dist = glm::length(delta);
    float ra = a.supportRadius() * 0.85f, rb = b.supportRadius() * 0.85f;
    float combined = (ra + rb);
    if (dist >= combined || dist < 1e-5f) return;
    Vec3 n = delta / dist;
    float depth = combined - dist;
    float totalInv = a.invMass + b.invMass;
    if (totalInv <= 0) return;
    a.pos -= n * (depth * a.invMass / totalInv);
    b.pos += n * (depth * b.invMass / totalInv);
    Vec3 contact = a.pos + n * ra;
    Vec3 rv = b.linVel + glm::cross(b.angVel, contact - b.pos)
            - a.linVel - glm::cross(a.angVel, contact - a.pos);
    float vn = glm::dot(rv, n);
    if (vn >= 0) return;
    float raN = glm::dot(glm::cross(a.invInertia * glm::cross(contact - a.pos, n), contact - a.pos), n);
    float rbN = glm::dot(glm::cross(b.invInertia * glm::cross(contact - b.pos, n), contact - b.pos), n);
    float j = -(1.0f + 0.18f) * vn / (totalInv + raN + rbN);
    applyImpulse(a, -n * j, contact);
    applyImpulse(b,  n * j, contact);
}

void PhysicsWorld::step(float dt) {
    const int substeps = 2;
    float h = dt / substeps;
    for (int s = 0; s < substeps; ++s) {
        for (auto& b : bodies_) {
            if (!b.dynamic) continue;
            if (b.sleeping) {
                // A sleeping body still has to notice when the ground under it is gone
                // or when it was teleported: cheap check against statics only.
                bool supported = false;
                for (const auto& box : statics_) {
                    if (b.pos.x + b.halfExtents.x >= box.min.x && b.pos.x - b.halfExtents.x <= box.max.x &&
                        b.pos.z + b.halfExtents.z >= box.min.z && b.pos.z - b.halfExtents.z <= box.max.z &&
                        std::abs(b.pos.y - b.halfExtents.y - box.max.y) < 0.35f) { supported = true; break; }
                }
                if (supported) continue;
                b.sleeping = false; b.sleepTimer = 0;
            }
            b.linVel += gravity_ * h;
            b.linVel *= std::max(0.0f, 1.0f - b.linearDamping * h);
            b.angVel *= std::max(0.0f, 1.0f - b.angularDamping * h);
            b.pos += b.linVel * h;
            // integrate quaternion: dq = 0.5 * omega_quat * q
            Quat wq(b.angVel.x, b.angVel.y, b.angVel.z, 0.0f);
            b.orient = glm::normalize(b.orient + 0.5f * h * (wq * b.orient));
            Mat3 R = b.rotationMatrix();
            b.invInertia = R * b.invInertiaLocal * glm::transpose(R);

            for (const auto& box : statics_) resolveStatic(b, box);
        }
        for (size_t i = 0; i < bodies_.size(); ++i)
            for (size_t j = i + 1; j < bodies_.size(); ++j)
                resolvePair(bodies_[i], bodies_[j]);

        for (auto& b : bodies_) {
            if (!b.dynamic) continue;
            if (glm::length(b.linVel) < 0.05f && glm::length(b.angVel) < 0.05f) {
                b.sleepTimer += h;
                if (b.sleepTimer > 1.0f) { b.sleeping = true; b.linVel = Vec3(0); b.angVel = Vec3(0); }
            } else b.sleepTimer = 0;
        }
    }
}

bool PhysicsWorld::raycastStatic(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal) const {
    bool found = false;
    float best = maxDist;
    for (const auto& b : statics_) {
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

} // namespace enc
