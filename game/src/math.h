#pragma once

#include <algorithm>
#include <cmath>

inline constexpr float kPi = 3.14159265f;

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3& operator+=(Vec3& a, Vec3 b) { return a = a + b; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(Vec3 a) {
    const float l = length(a);
    return l > 1e-9f ? a * (1 / l) : Vec3{0, 1, 0};
}
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline Vec3 mix(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
// How much of the way to go in `dt`, whatever the frame rate.
inline float ease(float rate, float dt) { return 1 - std::exp(-rate * dt); }
inline float turn_to(float from, float to, float t) { return from + std::remainder(to - from, 2 * kPi) * t; }

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
inline Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat unit_turn(Quat q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-9f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}
inline Quat around(Vec3 axis, float angle) {
    const float s = std::sin(angle / 2);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle / 2)};
}
inline Quat blend(Quat a, Quat b, float t) {
    const float sign = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -1.0f : 1.0f;
    return unit_turn(Quat{mix(a.x, b.x * sign, t), mix(a.y, b.y * sign, t), mix(a.z, b.z * sign, t), mix(a.w, b.w * sign, t)});
}
inline Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2;
    return v + t * q.w + cross(u, t);
}
inline Quat inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// Column-major, as OpenGL wants it.
struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};
inline Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < 4; ++i)
            r.m[c * 4 + i] = a.m[i] * b.m[c * 4] + a.m[4 + i] * b.m[c * 4 + 1] + a.m[8 + i] * b.m[c * 4 + 2] + a.m[12 + i] * b.m[c * 4 + 3];
    return r;
}
inline Vec3 point(const Mat4& a, Vec3 v) {
    return {a.m[0] * v.x + a.m[4] * v.y + a.m[8] * v.z + a.m[12], a.m[1] * v.x + a.m[5] * v.y + a.m[9] * v.z + a.m[13],
            a.m[2] * v.x + a.m[6] * v.y + a.m[10] * v.z + a.m[14]};
}
inline Vec3 vector(const Mat4& a, Vec3 v) { return point(a, v) - Vec3{a.m[12], a.m[13], a.m[14]}; }
inline Mat4 move(Vec3 v) {
    Mat4 r;
    r.m[12] = v.x, r.m[13] = v.y, r.m[14] = v.z;
    return r;
}
inline Mat4 scale(Vec3 v) {
    Mat4 r;
    r.m[0] = v.x, r.m[5] = v.y, r.m[10] = v.z;
    return r;
}
inline Mat4 scale(float s) { return scale(Vec3{s, s, s}); }
inline Mat4 turn(Quat q) {
    const Vec3 a = rotate(q, {1, 0, 0}), b = rotate(q, {0, 1, 0}), c = rotate(q, {0, 0, 1});
    return {{a.x, a.y, a.z, 0, b.x, b.y, b.z, 0, c.x, c.y, c.z, 0, 0, 0, 0, 1}};
}
inline Mat4 turn_x(float a) { return turn(around({1, 0, 0}, a)); }
inline Mat4 turn_y(float a) { return turn(around({0, 1, 0}, a)); }
inline Mat4 turn_z(float a) { return turn(around({0, 0, 1}, a)); }
// A y axis pointing along `up`, for standing things on slopes.
inline Quat upright(Vec3 up) {
    const Vec3 axis = cross({0, 1, 0}, up);
    return unit_turn(Quat{axis.x, axis.y, axis.z, 1 + up.y});
}
inline Mat4 perspective(float focal, float aspect, float near, float far) {
    return {{focal / aspect, 0, 0, 0, 0, focal, 0, 0, 0, 0, (far + near) / (near - far), -1, 0, 0, 2 * far * near / (near - far), 0}};
}
inline Mat4 orthographic(float half, float near, float far) {
    return {{1 / half, 0, 0, 0, 0, 1 / half, 0, 0, 0, 0, -2 / (far - near), 0, 0, 0, -(far + near) / (far - near), 1}};
}
// Looking along `ahead` from the origin.
inline Mat4 look(Vec3 ahead, Vec3 up) {
    const Vec3 f = normalize(ahead), s = normalize(cross(f, up)), u = cross(s, f);
    return {{s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0, 0, 0, 0, 1}};
}

// The six sides of what a camera sees, for skipping what it does not.
struct Frustum {
    float planes[6][4];
    explicit Frustum(const Mat4& m) {
        for (int i = 0; i < 6; ++i) {
            const int row = i / 2;
            const float sign = i % 2 ? -1.0f : 1.0f;
            for (int c = 0; c < 4; ++c) planes[i][c] = m.m[c * 4 + 3] + sign * m.m[c * 4 + row];
            const float l = std::hypot(planes[i][0], planes[i][1], planes[i][2]);
            for (float& v : planes[i]) v /= l;
        }
    }
    // `nearest` is false to keep what is behind the camera, such as things that cast shadows into view.
    bool sees(Vec3 center, float radius, bool nearest = true) const {
        for (int i = 0; i < 6; ++i) {
            if (i == 4 && !nearest) continue;
            const auto* p = planes[i];
            if (p[0] * center.x + p[1] * center.y + p[2] * center.z + p[3] < -radius) return false;
        }
        return true;
    }
};
