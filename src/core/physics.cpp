#include "physics.hpp"
#include "log.hpp"
#include "globals.hpp"
#include <algorithm>

namespace enc {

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

RigidBody& PhysicsWorld::addBody(const RigidBody& b) {
    bodies_.push_back(b);
    RigidBody& r = bodies_.back();
    r.id = int(bodies_.size());
    r.homePos = b.pos;
    r.sleepPos = b.pos;
    if (r.kind == BodyKind::Static) { r.dynamic = false; r.invMass = 0; r.invInertiaLocal = Mat3(0.0f); r.invInertia = r.invInertiaLocal; }
    else r.updateInertia();
    if (r.shape == BodyShape::Cylinder) r.radius = std::max(r.radius, std::max(r.halfExtents.x, r.halfExtents.z));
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
    grid_.clear(); gridBuilt_ = false;
    respawnCount_ = 0;
    terrain_ = nullptr;
}

// Removes only the bodies that gameplay spawned (props, dropped weapons, debris) and keeps
// the map's static geometry and its broadphase grid intact — `clear()` is for map unload.
void PhysicsWorld::clearDynamic() {
    bodies_.clear();
    respawnCount_ = 0;
}

// ------------------------------------------------------------------ static broadphase
// Uniform grid: maps a world AABB to a contiguous range of cells and stores overlapping
// static box indices in each cell. Traces and body contacts only visit the cells a query
// touches instead of scanning every level box / prop collider in the map.
void PhysicsWorld::buildGrid() {
    grid_.clear(); gridBuilt_ = false;
    if (staticGeometry_.empty()) return;
    Vec3 mn(1e9f), mx(-1e9f);
    for (const auto& sb : staticGeometry_) {
        mn = glm::min(mn, sb.box.min);
        mx = glm::max(mx, sb.box.max);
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
    gridBuilt_ = true;
    for (int i = 0; i < int(staticGeometry_.size()); ++i) gridInsert(i, staticGeometry_[size_t(i)].box);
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

// Box/sphere body vs the terrain heightfield: push the body up onto the ground under its
// footprint corners (sampling all four corners keeps tilted boxes from balancing on a pixel).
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
    // Terrain friction: bleed horizontal slide so objects settle instead of gliding forever.
    float fr = std::max(0.0f, 1.0f - b.friction * frictionScale_ * 0.55f);
    b.linVel.x *= fr; b.linVel.z *= fr;
    b.angVel *= 0.90f;
    b.grounded = true;
    b.contacts++;
}

void PhysicsWorld::applyImpulse(RigidBody& b, const Vec3& impulse, const Vec3& worldPoint) {
    if (!b.dynamic) return;
    Vec3 r = worldPoint - b.pos;
    b.linVel += impulse * b.invMass;
    b.angVel += b.invInertia * glm::cross(r, impulse);
    // Only a real kick wakes a body. The contact solver pushes every resting body out of the
    // floor with a tiny supporting impulse on each substep; resetting the sleep timer there
    // meant a settled body never accumulated the 0.45 s it needs to fall asleep - the sleep
    // code below was effectively dead and every resting gun stayed awake forever (60 of
    // them -> 100+ ms per tick after a long session).
    // The supporting impulse of a resting contact is about g*h (~0.05 m/s per substep), so
    // the wake threshold has to sit clearly above that: a real bullet hit or blast is 10x+.
    float dv = glm::length(impulse) * b.invMass;
    if (dv > 0.25f) {
        b.sleeping = false;
        b.sleepTimer = 0;
    }
}

void PhysicsWorld::clampToBounds(RigidBody& b) {
    if (!hasBounds_) return;
    bool escaped = false;
    if (b.pos.y < boundsMin_.y) escaped = true;
    if (b.pos.x < boundsMin_.x || b.pos.x > boundsMax_.x) escaped = true;
    if (b.pos.z < boundsMin_.z || b.pos.z > boundsMax_.z) escaped = true;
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

// Exact surface contact for a sphere against a box: the closest point on the box to the
// sphere centre gives the contact normal, the penetration is radius - distance.
// The old code tested the box bound of the sphere, so a ball came to rest hovering at
// `radius` above a floor when it hit off-centre on a box edge.
bool PhysicsWorld::contactStatic(RigidBody& b, const AABB& box, Vec3& n, float& depth, Vec3& contact) const {
    if (b.shape == BodyShape::Sphere) {
        Vec3 c = b.pos;
        Vec3 q(clampf(c.x, box.min.x, box.max.x),
               clampf(c.y, box.min.y, box.max.y),
               clampf(c.z, box.min.z, box.max.z));
        Vec3 d = c - q;
        float d2 = glm::dot(d, d);
        if (d2 > b.radius * b.radius) return false;
        if (d2 > 1e-10f) {
            float dist = std::sqrt(d2);
            n = d / dist;
            depth = b.radius - dist;
            contact = q;
        } else {
            // Centre inside the box: exit through the nearest face.
            float pen[6] = { c.x + b.radius - box.min.x, box.max.x - (c.x - b.radius),
                             c.y + b.radius - box.min.y, box.max.y - (c.y - b.radius),
                             c.z + b.radius - box.min.z, box.max.z - (c.z - b.radius) };
            int best = 0;
            for (int i = 1; i < 6; ++i) if (pen[i] < pen[best]) best = i;
            static const Vec3 dirs[6] = { Vec3(-1,0,0), Vec3(1,0,0), Vec3(0,-1,0), Vec3(0,1,0), Vec3(0,0,-1), Vec3(0,0,1) };
            n = dirs[best]; depth = pen[best];
            contact = c - n * b.radius;
        }
        return depth > 0.0f;
    }
    if (b.shape == BodyShape::Cylinder) {
        // Flat-capped vertical cylinder: radius r, half height hh. Its side contacts the box
        // when the axis is closer than r to the box footprint in XZ and the spans overlap in
        // Y; its flat caps contact the box top/bottom when the circular footprint overlaps.
        float hh = b.halfExtents.y > 0.01f ? b.halfExtents.y : b.radius;
        float r = b.radius;
        float yLo = b.pos.y - hh, yHi = b.pos.y + hh;
        if (yHi < box.min.y || yLo > box.max.y) return false;      // no vertical overlap
        float cx = clampf(b.pos.x, box.min.x, box.max.x);
        float cz = clampf(b.pos.z, box.min.z, box.max.z);
        float dx = b.pos.x - cx, dz = b.pos.z - cz;
        float hd = std::sqrt(dx * dx + dz * dz);
        if (hd >= r) return false;
        float best = 1e9f;
        Vec3 bn(0, 1, 0);
        // vertical candidates: push out through the top or the bottom face
        float dTop = box.max.y - yLo;        // > 0 when the bottom cap is below box top
        float dBot = yHi - box.min.y;
        if (dTop > 0.0f && dTop < best) { best = dTop; bn = Vec3(0, 1, 0); }
        if (dBot > 0.0f && dBot < best) { best = dBot; bn = Vec3(0, -1, 0); }
        // horizontal candidates
        if (hd > 1e-6f) {
            float dSide = r - hd;
            if (dSide < best) { best = dSide; bn = Vec3(dx / hd, 0.0f, dz / hd); }
        } else {
            float pxm = b.pos.x + r - box.min.x, pxp = box.max.x - (b.pos.x - r);
            float pzm = b.pos.z + r - box.min.z, pzp = box.max.z - (b.pos.z - r);
            if (pxm < best) { best = pxm; bn = Vec3(-1, 0, 0); }
            if (pxp < best) { best = pxp; bn = Vec3(1, 0, 0); }
            if (pzm < best) { best = pzm; bn = Vec3(0, 0, -1); }
            if (pzp < best) { best = pzp; bn = Vec3(0, 0, 1); }
        }
        if (best <= 0.0f || best > 1e8f) return false;
        n = bn; depth = best;
        if (n.y > 0.5f) contact = Vec3(b.pos.x, yLo, b.pos.z);
        else if (n.y < -0.5f) contact = Vec3(b.pos.x, yHi, b.pos.z);
        else contact = Vec3(cx, clampf(b.pos.y, box.min.y, box.max.y), cz);
        return true;
    }
    return false;
}

void PhysicsWorld::resolveStaticBox(RigidBody& b, const AABB& box) {
    if (!b.collidesStatics) return;
    // Exact contact for round shapes; the box test below only runs for box bodies.
    if (b.shape != BodyShape::Box) {
        Vec3 n(0); float depth = 0.0f; Vec3 contact(0);
        if (!contactStatic(b, box, n, depth, contact)) return;
        b.pos += n * (depth + 0.0005f);
        if (n.y > 0.5f) b.grounded = true;
        b.contacts++;
        stats_.contacts++;
        Vec3 r = contact - b.pos;
        Vec3 velAtContact = b.linVel + glm::cross(b.angVel, r);
        float vn = glm::dot(velAtContact, n);
        if (vn >= 0) return;
        float rn = glm::dot(glm::cross(b.invInertia * glm::cross(r, n), r), n);
        float denom = b.invMass + rn;
        if (denom <= 1e-8f) return;
        float e = (vn < -1.6f) ? b.restitution : 0.0f;
        float j = -(1.0f + e) * vn / denom;
        applyImpulse(b, n * j, contact);
        Vec3 vt = velAtContact - n * vn;
        float vtLen = glm::length(vt);
        if (vtLen > 1e-4f) {
            Vec3 t = vt / vtLen;
            float rt = glm::dot(glm::cross(b.invInertia * glm::cross(r, t), r), t);
            float jt = -vtLen / (b.invMass + rt);
            float mu = b.friction * frictionScale_;
            jt = clampf(jt, -j * mu, j * mu);
            applyImpulse(b, t * jt, contact);
        }
        // Rolling resistance: a sphere/cylinder on a surface loses spin progressively.
        if (n.y > 0.5f) {
            b.angVel *= (b.shape == BodyShape::Sphere) ? 0.985f : 0.93f;
            if (glm::length(b.linVel) < 0.06f) b.linVel *= 0.90f;
        }
        return;
    }
    Vec3 he = b.worldHalfExtents();
    Vec3 pmin = b.pos - he, pmax = b.pos + he;
    if (pmin.x >= box.max.x || pmax.x <= box.min.x ||
        pmin.y >= box.max.y || pmax.y <= box.min.y ||
        pmin.z >= box.max.z || pmax.z <= box.min.z) return;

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

    // Entry side from the previous substep position: the axis that was separated then and is
    // overlapping now is the true contact normal (a body that sank half-way into a slab gets
    // pushed back out of the face it came from, not through the floor).
    int axis = -1;
    float bestGap = 1e9f;
    Vec3 phe = b.prevWorldHalfExtents;
    Vec3 pprevMin = b.prevPos - phe, pprevMax = b.prevPos + phe;
    auto enter = [&](int idx, float gap) {
        if (gap > 0.001f && gap < bestGap) { bestGap = gap; axis = idx; }
    };
    enter(1, pprevMin.x - box.max.x);
    enter(0, box.min.x - pprevMax.x);
    enter(3, pprevMin.y - box.max.y);
    enter(2, box.min.y - pprevMax.y);
    enter(5, pprevMin.z - box.max.z);
    enter(4, box.min.z - pprevMax.z);
    if (axis < 0) {
        axis = 0;
        for (int i = 1; i < 6; ++i) if (depth[i] < depth[axis]) axis = i;
    }
    float d = depth[axis];
    if (d <= 0.0f) return;
    Vec3 n = dirs[axis];
    b.pos += n * (d + 0.0005f);
    if (n.y > 0.5f) b.grounded = true;
    b.contacts++;
    stats_.contacts++;

    // Contact point: for boxes use the centroid of the supporting corners.
    Vec3 contact;
    {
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
        contact = Vec3(0);
        int cn = 0;
        for (int i = 0; i < 8; ++i)
            if (proj[i] <= minProj + 0.01f) { contact += corners[i]; cn++; }
        if (cn > 0) contact /= float(cn);
        else contact = b.pos - n * glm::dot(he, glm::abs(n));
    }

    Vec3 r = contact - b.pos;
    Vec3 velAtContact = b.linVel + glm::cross(b.angVel, r);
    float vn = glm::dot(velAtContact, n);
    if (vn >= 0) return;

    float rn = glm::dot(glm::cross(b.invInertia * glm::cross(r, n), r), n);
    float denom = b.invMass + rn;
    if (denom <= 1e-8f) return;
    float e = (vn < -1.6f) ? b.restitution : 0.0f;
    float j = -(1.0f + e) * vn / denom;
    applyImpulse(b, n * j, contact);

    Vec3 vt = velAtContact - n * vn;
    float vtLen = glm::length(vt);
    if (vtLen > 1e-4f) {
        Vec3 t = vt / vtLen;
        float rt = glm::dot(glm::cross(b.invInertia * glm::cross(r, t), r), t);
        float jt = -vtLen / (b.invMass + rt);
        float mu = b.friction * frictionScale_;
        jt = clampf(jt, -j * mu, j * mu);
        applyImpulse(b, t * jt, contact);
        b.angVel *= 0.90f;
    }
    // Rolling resistance / settle damping for tiny residual motion in contact.
    if (glm::length(b.linVel) < 0.14f) b.linVel *= 0.90f;
    if (glm::length(b.angVel) < 0.7f) b.angVel *= 0.82f;
}

void PhysicsWorld::resolveStatic(RigidBody& b, const StaticBox& sb) {
    resolveStaticBox(b, sb.box);
}

void PhysicsWorld::resolvePair(RigidBody& a, RigidBody& b) {
    if (!a.dynamic && !b.dynamic) return;
    // Broadphase: quick AABB rejection.
    Vec3 ha = a.worldHalfExtents(), hb = b.worldHalfExtents();
    Vec3 delta = b.pos - a.pos;
    Vec3 overlap = ha + hb - glm::abs(delta);
    if (overlap.x <= 0 || overlap.y <= 0 || overlap.z <= 0) return;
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
    a.contacts++; b.contacts++;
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
    Vec3 vt = rv - n * vn;
    float vtLen = glm::length(vt);
    if (vtLen > 1e-4f) {
        Vec3 t = vt / vtLen;
        float rtA = glm::dot(glm::cross(a.invInertia * glm::cross(ra, t), ra), t);
        float rtB = glm::dot(glm::cross(b.invInertia * glm::cross(rb, t), rb), t);
        float dt = totalInv + rtA + rtB;
        if (dt > 1e-8f) {
            float mu = 0.45f * frictionScale_;
            float jt = clampf(-vtLen / dt, -j * mu, j * mu);
            applyImpulse(a, -t * jt, contact);
            applyImpulse(b,  t * jt, contact);
        }
    }
}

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
        for (auto& b : bodies_) {
            if (b.kind == BodyKind::Static) continue;
            if (!b.dynamic) continue;
            if (b.sleeping) {
                if (glm::length(b.pos - b.sleepPos) > 0.02f) { b.sleeping = false; b.sleepTimer = 0; }
                else if (b.collidesStatics) {
                    // Still supported? Query only the statics under the body's footprint.
                    bool supported = false;
                    float bottom = b.bottom();
                    AABB q{b.pos - Vec3(2.0f, 0.5f, 2.0f), b.pos + Vec3(2.0f, 2.5f, 2.0f)};
                    gridQuery(q, scratch_);
                    for (int idx : scratch_) {
                        const AABB& box = staticGeometry_[size_t(idx)].box;
                        if (b.pos.x + b.halfExtents.x >= box.min.x && b.pos.x - b.halfExtents.x <= box.max.x &&
                            b.pos.z + b.halfExtents.z >= box.min.z && b.pos.z - b.halfExtents.z <= box.max.z &&
                            std::abs(bottom - box.max.y) < 0.25f) { supported = true; break; }
                    }
                    if (!supported && terrain_) {
                        float g = terrain_(b.pos.x, b.pos.z);
                        if (g > -1e8f && std::abs(bottom - g) < 0.25f) supported = true;
                    }
                    if (!supported) { b.sleeping = false; b.sleepTimer = 0; }
                }
                if (b.sleeping) continue;
            }
            b.linVel += gravity_ * h;
            b.linVel *= std::max(0.0f, 1.0f - b.linearDamping * airScale_ * h);
            b.angVel *= std::max(0.0f, 1.0f - b.angularDamping * airScale_ * h);
            stats_.awake++;
            float speed = glm::length(b.linVel);
            if (speed > 40.0f) b.linVel *= 40.0f / speed;
            float ang = glm::length(b.angVel);
            if (ang > 40.0f) b.angVel *= 40.0f / ang;
            b.prevPos = b.pos;
            b.prevWorldHalfExtents = b.worldHalfExtents();
            b.pos += b.linVel * h;
            Quat wq(b.angVel.x, b.angVel.y, b.angVel.z, 0.0f);
            b.orient = glm::normalize(b.orient + 0.5f * h * (wq * b.orient));
            Mat3 R = b.rotationMatrix();
            b.invInertia = R * b.invInertiaLocal * glm::transpose(R);

            b.contacts = 0;
            b.grounded = false;
            if (b.collidesStatics) {
                // Broadphase: only the static cells the body's AABB touches.
                Vec3 he = b.worldHalfExtents();
                AABB q{b.pos - he - Vec3(0.05f), b.pos + he + Vec3(0.05f)};
                gridQuery(q, scratch_);
                Vec3 pBefore = b.pos;
                for (int idx : scratch_) resolveStatic(b, staticGeometry_[size_t(idx)]);
                // Second pass only when the first one actually pushed the body (corner resting
                // on two faces): an untouched body pays for one pass, not two.
                if (glm::length(b.pos - pBefore) > 1e-4f)
                    for (int idx : scratch_) resolveStatic(b, staticGeometry_[size_t(idx)]);
                resolveTerrain(b);
            }
            clampToBounds(b);
        }
        // Body/body contacts. The world can hold hundreds of bodies (map props + every dropped
        // weapon), so the pair loop is O(n^2): skip a pair outright when NEITHER side can move.
        // Two sleeping bodies cannot touch each other into motion; a static/sleeping pair only
        // wakes the sleeping one if the static body moved, which never happens here.
        for (size_t i = 0; i < bodies_.size(); ++i) {
            RigidBody& ai = bodies_[i];
            bool iCanMove = ai.dynamic && !ai.sleeping;
            for (size_t j = i + 1; j < bodies_.size(); ++j) {
                RigidBody& bj = bodies_[j];
                bool jCanMove = bj.dynamic && !bj.sleeping;
                // Neither side can move: static-static, static-sleeping, sleeping-sleeping.
                // A sleeping body is re-checked against the statics by the support test above,
                // and a wake-up (impulse, contact with a moving body) resets its timer.
                if (!iCanMove && !jCanMove) continue;
                stats_.pairTests++;
                resolvePair(ai, bj);
            }
        }
        for (auto& b : bodies_) {
            if (b.kind == BodyKind::Static || !b.dynamic || b.sleeping) continue;
            bool still = glm::length(b.linVel) < 0.08f && glm::length(b.angVel) < 0.35f;
            // The support test has to survive the contact solver's separation epsilon: a body
            // resting on a floor is pushed out by `depth + 0.0005` every substep, so on the
            // next substep it is 0.5 mm clear of the surface and reports contacts == 0 (the
            // bookkeeping is reset per substep).  The old `contacts > 0` gate therefore broke
            // on every other substep and the sleep timer never reached its threshold - settled
            // guns stayed awake forever, and 60 of them made every later tick cost 100+ ms.
            // A body that is not falling and has not moved from sleepPos is at rest even on a
            // substep where the solver does not touch it.
            bool supported = b.contacts > 0 || b.grounded || (std::abs(b.linVel.y) < 0.08f);
            if (still && supported) {
                b.sleepTimer += h;
                if (b.sleepTimer > 0.45f) {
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

bool PhysicsWorld::raycastBodies(const Vec3& origin, const Vec3& dir, float maxDist, Vec3& hit, Vec3& normal, RigidBody** body) const {
    bool found = false;
    float best = maxDist;
    if (body) *body = nullptr;
    for (auto& rb : bodies_) {
        if (rb.kind == BodyKind::Static) continue;
        Vec3 oc = origin - rb.pos;
        float r = rb.supportRadius() * 0.95f;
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
