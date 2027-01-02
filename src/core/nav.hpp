#pragma once
#include "common.hpp"

namespace enc {

// Axis-aligned solid obstacle used for navigation (from the level's solid boxes).
struct NavBox { float minX, minY, minZ, maxX, maxY, maxZ; };

// Walkable grid on the ground plane for scripted opponents. Built once per survival run
// from the level geometry: a cell is blocked when a solid box (standing height, 0.05..1.9 m)
// lies within `clearance` of it. Paths are 8-way A* with no corner cutting.
class NavGrid {
public:
    void build(const std::vector<NavBox>& boxes, Vec3 boundsMin, Vec3 boundsMax,
               float cell = 1.0f, float clearance = 0.45f);
    bool built() const { return nx_ > 0; }
    int width() const { return nx_; }
    int depth() const { return nz_; }
    bool walkableAt(Vec3 p) const;
    // Path from `from` to `to` (feet positions). Returns false when no path exists within
    // the search budget. `out` receives waypoints at cell centres, ending at `to`.
    bool findPath(Vec3 from, Vec3 to, std::vector<Vec3>& out, int maxNodes = 6000) const;
private:
    int idx(int ix, int iz) const { return iz * nx_ + ix; }
    bool cellOf(Vec3 p, int& ix, int& iz) const;
    Vec3 centreOf(int ix, int iz, float y) const;
    float cell_ = 1.0f;
    float x0_ = 0.0f, z0_ = 0.0f;
    int nx_ = 0, nz_ = 0;
    std::vector<uint8_t> free_;   // 1 = walkable
    float y_ = 0.0f;
};

} // namespace enc
