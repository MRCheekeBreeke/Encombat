#include "nav.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>

namespace enc {

void NavGrid::build(const std::vector<NavBox>& boxes, Vec3 bmin, Vec3 bmax, float cell, float clearance) {
    cell_ = std::max(0.25f, cell);
    x0_ = bmin.x; z0_ = bmin.z;
    nx_ = std::max(1, int(std::ceil((bmax.x - bmin.x) / cell_)));
    nz_ = std::max(1, int(std::ceil((bmax.z - bmin.z) / cell_)));
    free_.assign(size_t(nx_) * size_t(nz_), 1);
    y_ = 0.0f;
    for (const NavBox& b : boxes) {
        // only what stands in the walking band blocks the ground
        if (b.maxY < 0.05f || b.minY > 1.9f) continue;
        float ax = b.minX - clearance, bx = b.maxX + clearance;
        float az = b.minZ - clearance, bz = b.maxZ + clearance;
        int ix0 = std::max(0, int(std::floor((ax - x0_) / cell_)));
        int ix1 = std::min(nx_ - 1, int(std::floor((bx - x0_) / cell_)));
        int iz0 = std::max(0, int(std::floor((az - z0_) / cell_)));
        int iz1 = std::min(nz_ - 1, int(std::floor((bz - z0_) / cell_)));
        for (int iz = iz0; iz <= iz1; ++iz)
            for (int ix = ix0; ix <= ix1; ++ix) free_[size_t(idx(ix, iz))] = 0;
    }
}

bool NavGrid::cellOf(Vec3 p, int& ix, int& iz) const {
    ix = int(std::floor((p.x - x0_) / cell_));
    iz = int(std::floor((p.z - z0_) / cell_));
    return ix >= 0 && iz >= 0 && ix < nx_ && iz < nz_;
}

Vec3 NavGrid::centreOf(int ix, int iz, float y) const {
    return Vec3(x0_ + (float(ix) + 0.5f) * cell_, y, z0_ + (float(iz) + 0.5f) * cell_);
}

bool NavGrid::walkableAt(Vec3 p) const {
    int ix, iz;
    if (!cellOf(p, ix, iz)) return false;
    return free_[size_t(idx(ix, iz))] != 0;
}

bool NavGrid::findPath(Vec3 from, Vec3 to, std::vector<Vec3>& out, int maxNodes) const {
    out.clear();
    if (!built()) return false;
    int sx, sz, gx, gz;
    if (!cellOf(from, sx, sz) || !cellOf(to, gx, gz)) return false;
    // A blocked goal (a body standing next to a wall) is replaced by the nearest free cell.
    if (!free_[size_t(idx(gx, gz))]) {
        bool found = false;
        for (int r = 1; r <= 3 && !found; ++r)
            for (int dz = -r; dz <= r && !found; ++dz)
                for (int dx = -r; dx <= r && !found; ++dx) {
                    int x = gx + dx, z = gz + dz;
                    if (x < 0 || z < 0 || x >= nx_ || z >= nz_) continue;
                    if (free_[size_t(idx(x, z))]) { gx = x; gz = z; found = true; }
                }
        if (!found) return false;
    }
    const int N = nx_ * nz_;
    std::vector<float> g(size_t(N), 1e30f);
    std::vector<int> parent(size_t(N), -1);
    std::vector<uint8_t> closed(size_t(N), 0);
    using Node = std::pair<float, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    auto h = [&](int ix, int iz) {
        float dx = float(std::abs(ix - gx)), dz = float(std::abs(iz - gz));
        return (dx + dz) + (1.41421356f - 2.0f) * std::min(dx, dz);   // octile
    };
    int start = idx(sx, sz), goal = idx(gx, gz);
    g[size_t(start)] = 0.0f;
    open.push({h(sx, sz), start});
    int expanded = 0;
    bool reached = false;
    static const int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static const int DZ[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    while (!open.empty() && expanded < maxNodes) {
        int cur = open.top().second;
        open.pop();
        if (closed[size_t(cur)]) continue;
        closed[size_t(cur)] = 1;
        expanded++;
        if (cur == goal) { reached = true; break; }
        int cx = cur % nx_, cz = cur / nx_;
        for (int k = 0; k < 8; ++k) {
            int nx = cx + DX[k], nz = cz + DZ[k];
            if (nx < 0 || nz < 0 || nx >= nx_ || nz >= nz_) continue;
            int n = idx(nx, nz);
            if (!free_[size_t(n)] || closed[size_t(n)]) continue;
            if (k >= 4) {   // diagonal: both orthogonal neighbours must be free (no corner cutting)
                if (!free_[size_t(idx(cx + DX[k], cz))] || !free_[size_t(idx(cx, cz + DZ[k]))]) continue;
            }
            float step = (k >= 4) ? 1.41421356f : 1.0f;
            float ng = g[size_t(cur)] + step;
            if (ng < g[size_t(n)]) {
                g[size_t(n)] = ng;
                parent[size_t(n)] = cur;
                open.push({ng + h(nx, nz), n});
            }
        }
    }
    if (!reached) return false;
    std::vector<int> rev;
    for (int c = goal; c != -1; c = parent[size_t(c)]) rev.push_back(c);
    std::reverse(rev.begin(), rev.end());
    // skip the start cell and keep the goal as the exact target
    for (size_t i = 1; i < rev.size(); ++i) out.push_back(centreOf(rev[i] % nx_, rev[i] / nx_, from.y));
    if (!out.empty()) out.back() = Vec3(to.x, from.y, to.z);
    return true;
}

} // namespace enc
