#include "physics.hpp"
#include "log.hpp"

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
    r.homePos = b.pos;
    r.sleepPos = b.pos;
    r.updateInertia();
    return r;
}

void PhysicsWorld::clear() {
    bodies_.clear(); statics_.clear(); staticTags_.clear();
    respawnCount_ = 0;
    terrain_ = nullptr;
}

// Box/sphere body vs the terrain heightfield: push the body up onto the ground under its
// four footprint corners (a tilted support keeps boxes from balancing on a single pixel).
void PhysicsWorld::resolveTerrain(RigidBody& b) {
    if (!terrain_ || !b.collidesStatics) return;
    Vec3 he = b.worldHalfExtents();
    float hs[4] = { terrain_(b.pos.x + he.x, b.pos.z + he.z), terrain_(b.pos.x - he.x, b.pos.z + he.z),
                    terrain_(b.pos.x + he.x, b.pos.z - he.z), terrain_(b.pos.x - he.x, b.pos.z - he.z) };
    float ground = -1e9f;
    for (float h : hs) if (h > ground) ground = h;
    if (ground < -1e8f) return;
    float bottom = b.pos.y - he.y;
    if (bottom >= ground) return;
    b.pos.y += (ground - bottom);
    if (b.linVel.y < 0) b.linVel.y = 0;
    b.grounded = true;
    b.contacts++;
}

void PhysicsWorld::applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) {
    if (!b.dynamic) return;
    Vec3 r = worldPoint - b.pos;
    b.linVel += impulse * b.invMass;
    b.angVel += b.invInertia * glm::cross(r, impulse);
    b.sleeping = false;
    b.sleepTimer = 0;
}

void PhysicsWorld::clampToBounds(RigidBody& b) {
    if (!hasBounds_) return;
    bool escaped = false;
    if (b.pos.y < boundsMin_.y) escaped = true;
    if (b.pos.x < boundsMin_.x || b.pos.x > boundsMax_.x) escaped = true;
    if (b.pos.z < boundsMin_.z || b.pos.z > boundsMax_.z) escaped = true;
    if (!escaped) return;
    // Something knocked the body out of the level (deep penetration, huge impulse):
    // put it back where it spawned instead of letting it fall forever.
    b.pos = b.homePos;
    b.orient = Quat(1, 0, 0, 0);
    b.linVel = Vec3(0); b.angVel = Vec3(0);
    b.sleeping = false; b.sleepTimer = 0;
    b.invInertia = b.invInertiaLocal;
    respawnCount_++;
    LOGW_C("physics", "body " + std::to_string(b.id) + " left the level, restored to spawn");
}

void PhysicsWorld::resolveStatic(RigidBody& b, const AABB& box) {
    if (!b.collidesStatics) return;
    // Oriented box vs static AABB. The resolution axis is chosen from the *entry side*:
    // whichever world axis separated the body from the box at the start of the substep.
    // Without that, a body whose centre sank past the middle of a thick ground slab would
    // be pushed out of the bottom face and fall through the map.
    Vec3 he = b.worldHalfExtents();
    Vec3 pmin = b.pos - he, pmax = b.pos + he;
    if (pmin.x >= box.max.x || pmax.x <= box.min.x ||
        pmin.y >= box.max.y || pmax.y <= box.min.y ||
        pmin.z >= box.max.z || pmax.z <= box.min.z) return;

    // Penetration depth along each world axis (push distance to fully separate).
    float depth[6] = {
        pmax.x - box.min.x,   // push -X
        box.max.x - pmin.x,   // push +X
        pmax.y - box.min.y,   // push -Y (down)
        box.max.y - pmin.y,   // push +Y (up)
        pmax.z - box.min.z,   // push -Z
        box.max.z - pmin.z,   // push +Z
    };
    static const Vec3 dirs[6] = {
        Vec3(-1,0,0), Vec3(1,0,0), Vec3(0,-1,0), Vec3(0,1,0), Vec3(0,0,-1), Vec3(0,0,1)
    };

    // Entry side from the previous substep position (smallest separation gap wins).
    int axis = -1;
    float bestGap = 1e9f;
    Vec3 phe = b.prevWorldHalfExtents;
    Vec3 pprevMin = b.prevPos - phe, pprevMax = b.prevPos + phe;
    auto enter = [&](int idx, float gap) {
        // Only "was outside on this side, now overlapping" counts, and gaps below a
        // small tolerance mean the body was already resting/penetrating there (in
        // which case another axis is the true entry side).
        if (gap > 0.001f && gap < bestGap) { bestGap = gap; axis = idx; }
    };
    enter(1, pprevMin.x - box.max.x);     // came from +X side => push +X (axis 1)
    enter(0, box.min.x - pprevMax.x);     // came from -X side => push -X (axis 0)
    enter(3, pprevMin.y - box.max.y);     // came from above     => push +Y (axis 3)
    enter(2, box.min.y - pprevMax.y);     // came from below     => push -Y (axis 2)
    enter(5, pprevMin.z - box.max.z);     // came from +Z side => push +Z (axis 5)
    enter(4, box.min.z - pprevMax.z);     // came from -Z side => push -Z (axis 4)
    if (axis < 0) {
        // Already overlapping last substep: push out along the shallowest world axis.
        axis = 0;
        for (int i = 1; i < 6; ++i) if (depth[i] < depth[axis]) axis = i;
    }
    float d = depth[axis];
    if (d <= 0.0f) return;
    Vec3 n = dirs[axis];
    b.pos += n * (d + 0.0005f);
    if (n.y > 0.5f) b.grounded = true;
    b.contacts++;

    // Contact manifold: average of the body's corners that lie on the contact face (the
    // corners with the smallest projection along the contact normal). A box landing flat
    // touches on four corners whose centroid is under its centre of mass -> no spurious
    // torque; a box tipping over an edge touches on two -> it tips around the edge.
    Mat3 R = b.rotationMatrix();
    Vec3 axes[3] = {R[0], R[1], R[2]};
    float minProj = 1e9f;
    Vec3 corners[8];
    float proj[8];
    int ci = 0;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2) {
                Vec3 local(b.halfExtents.x * sx, b.halfExtents.y * sy, b.halfExtents.z * sz);
                Vec3 w = b.pos + axes[0] * local.x + axes[1] * local.y + axes[2] * local.z;
                corners[ci] = w;
                proj[ci] = glm::dot(w, n);
                if (proj[ci] < minProj) minProj = proj[ci];
                ci++;
            }
    Vec3 contact(0);
    int cn = 0;
    for (int i = 0; i < 8; ++i)
        if (proj[i] <= minProj + 0.01f) { contact += corners[i]; cn++; }
    if (cn > 0) contact /= float(cn);
    else contact = b.pos - n * glm::dot(he, glm::abs(n));

    Vec3 r = contact - b.pos;
    Vec3 velAtContact = b.linVel + glm::cross(b.angVel, r);
    float vn = glm::dot(velAtContact, n);
    if (vn >= 0) return;

    float rn = glm::dot(glm::cross(b.invInertia * glm::cross(r, n), r), n);
    float denom = b.invMass + rn;
    if (denom <= 1e-8f) return;
    // Restitution only for genuine impacts; resting boxes get zero bounce.
    float e = (vn < -1.5f) ? b.restitution : 0.0f;
    float j = -(1.0f + e) * vn / denom;
    applyImpulse(b, n * j, contact);

    // Coulomb friction clamped to the normal impulse.
    Vec3 vt = velAtContact - n * vn;
    float vtLen = glm::length(vt);
    if (vtLen > 1e-4f) {
        Vec3 t = vt / vtLen;
        float rt = glm::dot(glm::cross(b.invInertia * glm::cross(r, t), r), t);
        float jt = -vtLen / (b.invMass + rt);
        float mu = b.friction;
        jt = clampf(jt, -j * mu, j * mu);
        applyImpulse(b, t * jt, contact);
        // Rolling resistance: bleed a little angular momentum while in contact so crates
        // and barrels settle instead of spinning on the spot forever.
        b.angVel *= 0.94f;
    }
    // Extra damping for tiny residual motion in contact.
    if (glm::length(b.linVel) < 0.12f) b.linVel *= 0.92f;
    if (glm::length(b.angVel) < 0.6f) b.angVel *= 0.85f;
}

void PhysicsWorld::resolvePair(RigidBody& a, RigidBody& b) {
    if (!a.dynamic && !b.dynamic) return;
    // Oriented box vs oriented box through a conservative sphere bound is too coarse for
    // crates (they visibly interpenetrate), so use the minimum-translation-vector between
    // the two boxes along the world axes of their shared bounding volumes.
    Vec3 ha = a.worldHalfExtents(), hb = b.worldHalfExtents();
    Vec3 delta = b.pos - a.pos;
    Vec3 overlap = ha + hb - glm::abs(delta);
    if (overlap.x <= 0 || overlap.y <= 0 || overlap.z <= 0) return;
    // Smallest overlap axis
    int axis = 0;
    if (overlap.y < overlap[axis]) axis = 1;
    if (overlap.z < overlap[axis]) axis = 2;
    Vec3 n(0);
    n[axis] = delta[axis] >= 0 ? 1.0f : -1.0f;
    float depth = overlap[axis];
    float totalInv = a.invMass + b.invMass;
    if (totalInv <= 0) return;
    a.pos -= n * (depth * a.invMass / totalInv);
    b.pos += n * (depth * b.invMass / totalInv);
    if (n.y > 0.5f) a.grounded = true;
    if (n.y < -0.5f) b.grounded = true;
    Vec3 contact = (a.pos + b.pos) * 0.5f;
    Vec3 ra = contact - a.pos, rb = contact - b.pos;
    Vec3 rv = b.linVel + glm::cross(b.angVel, rb) - a.linVel - glm::cross(a.angVel, ra);
    float vn = glm::dot(rv, n);
    if (vn >= 0) return;
    float raN = glm::dot(glm::cross(a.invInertia * glm::cross(ra, n), ra), n);
    float rbN = glm::dot(glm::cross(b.invInertia * glm::cross(rb, n), rb), n);
    float denom = totalInv + raN + rbN;
    if (denom <= 1e-8f) return;
    float e = (vn < -1.2f) ? 0.15f : 0.0f;
    float j = -(1.0f + e) * vn / denom;
    applyImpulse(a, -n * j, contact);
    applyImpulse(b,  n * j, contact);
    // tangential friction between bodies
    Vec3 vt = rv - n * vn;
    float vtLen = glm::length(vt);
    if (vtLen > 1e-4f) {
        Vec3 t = vt / vtLen;
        float rtA = glm::dot(glm::cross(a.invInertia * glm::cross(ra, t), ra), t);
        float rtB = glm::dot(glm::cross(b.invInertia * glm::cross(rb, t), rb), t);
        float dt = totalInv + rtA + rtB;
        if (dt > 1e-8f) {
            float jt = clampf(-vtLen / dt, -j * 0.4f, j * 0.4f);
            applyImpulse(a, -t * jt, contact);
            applyImpulse(b,  t * jt, contact);
        }
    }
}

void PhysicsWorld::step(float dt) {
    if (dt <= 0.0f) return;
    // Fixed timestep with a bounded substep count: frame hitches (or a paused game with a
    // huge dt) can no longer launch bodies across the map.
    dt = std::min(dt, 0.05f);
    int substeps = std::max(3, std::min(8, int(std::ceil(dt / 0.007f))));
    float h = dt / float(substeps);
    for (int s = 0; s < substeps; ++s) {
        for (auto& b : bodies_) {
            if (!b.dynamic) continue;
            if (b.sleeping) {
                // Wake up when something moved the body since it went to sleep (a bullet
                // impulse, a command, a teleport) or when the ground under it is gone.
                if (glm::length(b.pos - b.sleepPos) > 0.02f) { b.sleeping = false; b.sleepTimer = 0; }
                else if (b.collidesStatics) {
                    bool supported = false;
                    float bottom = b.bottom();
                    for (const auto& box : statics_) {
                        if (b.pos.x + b.halfExtents.x >= box.min.x && b.pos.x - b.halfExtents.x <= box.max.x &&
                            b.pos.z + b.halfExtents.z >= box.min.z && b.pos.z - b.halfExtents.z <= box.max.z &&
                            std::abs(bottom - box.max.y) < 0.25f) { supported = true; break; }
                    }
                    if (!supported) { b.sleeping = false; b.sleepTimer = 0; }
                }
                if (b.sleeping) continue;
            }
            b.linVel += gravity_ * h;
            b.linVel *= std::max(0.0f, 1.0f - b.linearDamping * h);
            b.angVel *= std::max(0.0f, 1.0f - b.angularDamping * h);
            // clamp ridiculous speeds (a bug or an enormous impulse must not tunnel through walls)
            float speed = glm::length(b.linVel);
            if (speed > 40.0f) b.linVel *= 40.0f / speed;
            float ang = glm::length(b.angVel);
            if (ang > 40.0f) b.angVel *= 40.0f / ang;
            b.prevPos = b.pos;
            b.prevWorldHalfExtents = b.worldHalfExtents();
            b.pos += b.linVel * h;
            // integrate quaternion: dq = 0.5 * omega_quat * q
            Quat wq(b.angVel.x, b.angVel.y, b.angVel.z, 0.0f);
            b.orient = glm::normalize(b.orient + 0.5f * h * (wq * b.orient));
            Mat3 R = b.rotationMatrix();
            b.invInertia = R * b.invInertiaLocal * glm::transpose(R);

            b.contacts = 0;
            b.grounded = false;
            if (b.collidesStatics) {
                for (const auto& box : statics_) resolveStatic(b, box);
                resolveTerrain(b);
            }
            clampToBounds(b);
        }
        for (size_t i = 0; i < bodies_.size(); ++i)
            for (size_t j = i + 1; j < bodies_.size(); ++j) {
                if (!bodies_[i].dynamic && !bodies_[j].dynamic) continue;
                resolvePair(bodies_[i], bodies_[j]);
            }
        for (auto& b : bodies_) {
            if (!b.dynamic || b.sleeping) continue;
            bool still = glm::length(b.linVel) < 0.08f && glm::length(b.angVel) < 0.35f;
            if (still && (b.contacts > 0 || b.grounded)) {
                b.sleepTimer += h;
                if (b.sleepTimer > 0.5f) {
                    b.sleeping = true;
                    b.linVel = Vec3(0); b.angVel = Vec3(0);
                    b.sleepPos = b.pos;
                }
            } else {
                b.sleepTimer = 0;
            }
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

bool PhysicsWorld::raycastBodies(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal, RigidBody** body) const {
    bool found = false;
    float best = maxDist;
    if (body) *body = nullptr;
    for (auto& rb : bodies_) {
        Vec3 oc = origin - rb.pos;
        float r = rb.supportRadius() * 0.9f;
        float bq = glm::dot(oc, dir), cq = glm::dot(oc, oc) - r*r;
        float disc = bq*bq - cq;
        if (disc < 0) continue;
        float t = -bq - std::sqrt(disc);
        if (t < 0 || t > best) continue;
        best = t; found = true;
        hit = origin + dir * t;
        Vec3 d = hit - rb.pos;
        normal = glm::length(d) > 1e-5f ? glm::normalize(d) : Vec3(0, 1, 0);
        if (body) *body = const_cast<RigidBody*>(&rb);
    }
    return found;
}

} // namespace enc
