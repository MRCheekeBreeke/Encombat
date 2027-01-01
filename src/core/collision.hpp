#pragma once
#include "common.hpp"

namespace enc {

class Model;

// Triangle mesh used for real mesh-vs-mesh collision: static scenery (cars, boulders, tree
// trunks, lamps, towers) and dynamic props (weapons, barrels, crates) are collided by their
// actual triangles, not by their bounding boxes.
//
// The .emd assets use mixed winding (the mesh generators emit faces in both directions and
// rely on two-sided rendering), so every triangle is re-oriented from its authored vertex
// normals at build time.  A BVH accelerates ray casts and closest-point queries, and a
// reduced probe set (support points + voxel-cluster fill) gives the contact generator a
// small, well distributed sample of the surface to test against the other shape.
struct TriMesh {
    std::vector<Vec3> verts;          // welded vertices
    std::vector<uint32_t> tris;       // 3 indices per triangle
    std::vector<Vec3> triNormals;     // outward unit normal per triangle
    std::vector<uint32_t> hullIdx;    // vertices extreme along the sampled support directions
    std::vector<uint32_t> probeIdx;   // hull + voxel-cluster representatives
    std::vector<Vec3> probes;         // world-ready positions of probeIdx (local space)
    struct Node {
        Vec3 mn{0}, mx{0};
        int left = -1, right = -1;
        int first = 0, count = 0;     // leaf: triangles triOrder[first .. first+count)
    };
    std::vector<Node> nodes;
    std::vector<uint32_t> triOrder;
    Vec3 bmin{0}, bmax{0};

    size_t triangleCount() const { return tris.size() / 3; }
    bool empty() const { return tris.empty(); }
    float boundRadius() const { return glm::length(bmax - bmin) * 0.5f; }
    // Signed volume of the closed solid (positive for outward-oriented meshes); used for a
    // rough mass estimate when a body is spawned from a command.
    float signedVolume() const;

    // Builds the mesh from flat triangle data.  `normals` (optional, 3 per triangle) is used
    // to recover the outward orientation; without it the input winding is trusted.
    void build(std::vector<Vec3> vertices, std::vector<Vec3> normals,
               std::vector<uint32_t> indices, int probeBudget = 192);
    void buildBVH();
    void buildProbes(int budget);
    void transformInPlace(const Mat4& m);
    bool raycast(const Vec3& o, const Vec3& d, float maxDist, float& tHit, Vec3& normal, int& tri) const;
    // Nearest point on the surface; `sd` is signed (negative = inside, on the inner side of
    // the nearest triangle's outward normal).  Returns false if farther than maxDist.
    bool closest(const Vec3& p, float maxDist, Vec3& cp, Vec3& n, float& sd) const;
    // Collects the triangles whose bounds overlap [mn, mx].
    void queryAABB(const Vec3& mn, const Vec3& mx, std::vector<int>& out) const;
};

// Submeshes carrying foliage (needle cones, leaf cards) are visual only: trees collide with
// their trunks, bushes not at all.
bool isFoliageTexture(const std::string& tex);
// Builds a collision mesh from a loaded .emd model.
TriMesh buildMeshFromModel(const Model& m, bool skipFoliage = true, int probeBudget = 192);
// Subdivided box mesh centred on the origin: the exact collider of a rotated level box.
TriMesh buildBoxMesh(const Vec3& size, int subdiv = 4);
// Shared collision mesh for a model path ("models/barrel.emd"), built once and cached.  The
// mesh is independent of the Model object (it owns its triangles), so clearing the model
// cache never invalidates it.  Returns null for missing or foliage-only models.
std::shared_ptr<const TriMesh> sharedTriMesh(const std::string& modelName, int probeBudget = 192);
// Number of cached meshes (diagnostics / tests).
size_t sharedTriMeshCount();

// Solid mass properties of a closed triangle mesh (outward-oriented): volume, centroid and
// the inertia tensor per unit mass about the centroid, in mesh space.
bool computeMeshMassProps(const TriMesh& m, Vec3& centroid, float& volume, Mat3& inertiaUnit);

// Closest points between a segment [p0,p1] and a triangle; returns the squared distance (0
// when they intersect).  `outSeg`/`outTri` receive the closest points.
float closestSegmentTriangle(const Vec3& p0, const Vec3& p1, const Vec3& a, const Vec3& b, const Vec3& c,
                             Vec3& outSeg, Vec3& outTri);

} // namespace enc
