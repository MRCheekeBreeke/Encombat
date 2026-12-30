#pragma once
#include "common.hpp"
namespace enc {
struct Camera {
    Vec3 pos{0, 1.7f, 0};
    float yaw = 0, pitch = 0, fov = 75.0f;
    Mat4 view() const;
    Mat4 proj(float aspect) const;
    Vec3 forward() const;
    Vec3 right() const;
};
}
