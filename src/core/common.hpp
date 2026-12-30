#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>
#include <vector>
#include <map>
#include <array>
#include <memory>
#include <functional>
#include <unordered_map>
#include <algorithm>
#include <cmath>

namespace enc {

using Vec2 = glm::vec2;
using Vec3 = glm::vec3;
using Vec4 = glm::vec4;
using Mat3 = glm::mat3;
using Mat4 = glm::mat4;
using Quat = glm::quat;

inline float clampf(float v, float a, float b) { return std::max(a, std::min(b, v)); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float randf(float a = 0.0f, float b = 1.0f) {
    static unsigned s = 123456789u;
    s = s * 1664525u + 1013904223u;
    return a + (b - a) * float((s >> 8) & 0xFFFFFF) / float(0xFFFFFF);
}
inline std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}
inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
inline std::vector<std::string> split(const std::string& s, char delim = ' ') {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == delim) { if (!cur.empty()) { out.push_back(cur); cur.clear(); } }
        else cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

struct Color {
    float r = 1, g = 1, b = 1, a = 1;
    Color() = default;
    Color(float v) : r(v), g(v), b(v), a(1) {}
    Color(float r_, float g_, float b_, float a_ = 1) : r(r_), g(g_), b(b_), a(a_) {}
    static Color hex(uint32_t h, float a = 1) {
        return Color(((h >> 16) & 255) / 255.0f, ((h >> 8) & 255) / 255.0f, (h & 255) / 255.0f, a);
    }
    Vec3 rgb() const { return Vec3(r, g, b); }
};

} // namespace enc
