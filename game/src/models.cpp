#include "models.h"

#include <cave.h>
#include <station.h>
#include <world.h>

#include <array>
#include <map>

// ---- shapes ----

int Shape::vertex(Vec3 position, Vec3 normal) {
    const Vec3 p = point(at, position);
    // Right for uneven scaling along the axes too.
    const Vec3 a = vector(at, {1, 0, 0}), b = vector(at, {0, 1, 0}), c = vector(at, {0, 0, 1});
    const Vec3 n = normalize(a * (normal.x / dot(a, a)) + b * (normal.y / dot(b, b)) + c * (normal.z / dot(c, c)));
    const auto small = [](float v) { return static_cast<std::int8_t>(std::lround(v * 127)); };
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
    vertices.push_back({p.x, p.y, p.z, small(n.x), small(n.y), small(n.z), 0, byte(paint.r), byte(paint.g), byte(paint.b), byte(paint.glow),
                        byte(paint.metal), byte(paint.rough), byte(paint.tint), byte(paint.rock)});
    return static_cast<int>(vertices.size()) - 1;
}

template <class F>
void Shape::sheet(int across, int along, F surface) {
    const auto first = static_cast<std::uint32_t>(vertices.size());
    for (int j = 0; j <= along; ++j)
        for (int i = 0; i <= across; ++i) {
            const auto [p, n] = surface(static_cast<float>(i) / static_cast<float>(across), static_cast<float>(j) / static_cast<float>(along));
            vertex(p, n);
        }
    const auto w = static_cast<std::uint32_t>(across + 1);
    for (std::uint32_t j = 0; j < static_cast<std::uint32_t>(along); ++j)
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(across); ++i) {
            const std::uint32_t a = first + j * w + i;
            for (const auto v : {a, a + w, a + 1, a + 1, a + w, a + w + 1}) indices.push_back(v);
        }
}

// Two sheets over the same grid, which meet where the rock begins.
void Shape::rock_faces() {
    constexpr int across = static_cast<int>(cave::kWide), down = static_cast<int>(cave::kLong);
    constexpr float e = 0.4f;
    std::vector<int> made(static_cast<std::size_t>((across + 1) * (down + 1)), -1);
    std::vector<float> inside(made.size());
    const auto cell = [](int i, int j) { return static_cast<std::size_t>(j * (across + 1) + i); };
    for (int j = 0; j <= down; ++j)
        for (int i = 0; i <= across; ++i) inside[cell(i, j)] = cave::at(cave::kWest + static_cast<float>(i), cave::kNorth + static_cast<float>(j)).inside;
    const auto corner = [&](int i, int j) {
        int& at = made[cell(i, j)];
        if (at >= 0) return static_cast<std::uint32_t>(at);
        const float x = cave::kWest + static_cast<float>(i), z = cave::kNorth + static_cast<float>(j);
        const auto h = cave::at(x, z), x1 = cave::at(x - e, z), x2 = cave::at(x + e, z), z1 = cave::at(x, z - e), z2 = cave::at(x, z + e);
        const float px = x - cave::kStart.x, pz = z - cave::kStart.z, sunk = h.inside > 0 ? 0 : 0.5f;
        const float tone = 0.34f + 0.07f * world::noise(x / 9, z / 9, 65);
        paint = {tone * 1.04f, tone, tone * 0.95f, 0, 1, 0, false, true};
        at = vertex({px, h.floor - cave::kDeep, pz}, normalize({x1.floor - x2.floor, 2 * e, z1.floor - z2.floor}));
        vertex({px, h.roof - cave::kDeep - sunk, pz}, normalize({x2.roof - x1.roof, -2 * e, z2.roof - z1.roof}));
        return static_cast<std::uint32_t>(at);
    };
    for (int j = 0; j < down; ++j)
        for (int i = 0; i < across; ++i) {
            if (std::max({inside[cell(i, j)], inside[cell(i + 1, j)], inside[cell(i, j + 1)], inside[cell(i + 1, j + 1)]}) <= 0) continue;
            const std::uint32_t a = corner(i, j), b = corner(i + 1, j), c = corner(i, j + 1), d = corner(i + 1, j + 1);
            for (const auto v : {a, c, b, b, c, d, a + 1, b + 1, c + 1, b + 1, d + 1, c + 1}) indices.push_back(v);
        }
}

using Point = std::pair<Vec3, Vec3>;

void Shape::ball(Vec3 radius, int around, float squareness) {
    const auto bulge = [&](float v) { return std::copysign(std::pow(std::abs(v), squareness), v); };
    const auto flat = [&](float v) { return std::copysign(std::pow(std::abs(v), 2 - squareness), v); };
    sheet(around, around / 2, [&](float u, float v) -> Point {
        const float a = -u * 2 * kPi, b = (v - 0.5f) * kPi;
        const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
        return {{radius.x * bulge(cb) * bulge(ca), radius.y * bulge(sb), radius.z * bulge(cb) * bulge(sa)},
                {flat(cb) * flat(ca) / radius.x, flat(sb) / radius.y, flat(cb) * flat(sa) / radius.z}};
    });
}

void Shape::box(Vec3 half, float bevel) {
    bevel = std::min({bevel, half.x * 0.9f, half.y * 0.9f, half.z * 0.9f});
    const Vec3 in = half - Vec3{bevel, bevel, bevel};
    // Six faces, each a 3 by 3 grid whose outer strip leans over to meet its neighbour.
    for (int axis = 0; axis < 3; ++axis)
        for (const float side : {-1.0f, 1.0f}) {
            const auto place = [&](float out, float a, float b) {
                return axis == 0 ? Vec3{out, a * side, b} : axis == 1 ? Vec3{b, out, a * side} : Vec3{a * side, b, out};
            };
            const float ia = axis == 0 ? in.y : axis == 1 ? in.z : in.x, ib = axis == 0 ? in.z : axis == 1 ? in.x : in.y;
            const float o = axis == 0 ? half.x : axis == 1 ? half.y : half.z, lean = bevel * 0.293f;
            sheet(3, 3, [&](float u, float v) -> Point {
                const int i = static_cast<int>(std::lround(u * 3)), j = static_cast<int>(std::lround(v * 3));
                const bool ea = i == 0 || i == 3, eb = j == 0 || j == 3;
                const float sa = i < 2 ? -1.0f : 1.0f, sb = j < 2 ? -1.0f : 1.0f;
                const float a = sa * (ia + (ea ? bevel - lean : 0)), b = sb * (ib + (eb ? bevel - lean : 0));
                return {place(side * (o - (ea || eb ? lean : 0)), a, b), normalize(place(side, ea ? sa : 0, eb ? sb : 0))};
            });
        }
}

void Shape::tube(float bottom, float top, float height, int around, bool caps) {
    const float lean = (bottom - top) / height;
    sheet(around, 1, [&](float u, float v) -> Point {
        const float a = -u * 2 * kPi, r = mix(bottom, top, v);
        return {{r * std::cos(a), v * height, r * std::sin(a)}, normalize({std::cos(a), lean, std::sin(a)})};
    });
    if (!caps) return;
    for (const bool upper : {false, true}) {
        const float r = upper ? top : bottom, y = upper ? height : 0, sign = upper ? 1.0f : -1.0f;
        if (r < 1e-4f) continue;
        sheet(around, 1, [&](float u, float v) -> Point {
            const float a = -u * 2 * kPi * sign, d = r * (1 - v);
            return {{d * std::cos(a), y, d * std::sin(a)}, {0, sign, 0}};
        });
    }
}

void Shape::capsule(float radius, float height, int around) {
    sheet(around, 9, [&](float u, float v) -> Point {
        const float a = -u * 2 * kPi;
        const int row = static_cast<int>(std::lround(v * 9));
        const float b = row < 5 ? -kPi / 2 + static_cast<float>(row) * kPi / 8 : static_cast<float>(row - 5) * kPi / 8;
        const Vec3 n{std::cos(b) * std::cos(a), std::sin(b), std::cos(b) * std::sin(a)};
        return {n * radius + Vec3{0, row < 5 ? 0 : height, 0}, n};
    });
}

void Shape::ring(float radius, float thickness, int around, int across) {
    sheet(around, across, [&](float u, float v) -> Point {
        const float a = -u * 2 * kPi, b = v * 2 * kPi;
        const Vec3 n{std::cos(b) * std::cos(a), std::sin(b), std::cos(b) * std::sin(a)};
        return {Vec3{radius * std::cos(a), 0, radius * std::sin(a)} + n * thickness, n};
    });
}

void Shape::dish(float radius, float depth, int around) {
    for (const float side : {1.0f, -1.0f})
        sheet(around, 6, [&](float u, float v) -> Point {
            const float a = u * 2 * kPi * side, r = radius * std::max(1 - v, 0.001f);
            return {{r * std::cos(a), depth * r * r / (radius * radius) - (side < 0 ? 0.03f : 0), r * std::sin(a)},
                    normalize(Vec3{-2 * depth * r / (radius * radius) * std::cos(a), 1, -2 * depth * r / (radius * radius) * std::sin(a)} * side)};
        });
}

void Shape::beam(Vec3 from, Vec3 to, float radius, int around) {
    const Mat4 was = at;
    const Vec3 d = to - from;
    const Vec3 n = normalize(d);
    at = at * move(from) * turn(n.y < -0.999f ? around ? ::around({1, 0, 0}, kPi) : Quat{} : upright(n));
    tube(radius, radius, length(d), around);
    at = was;
}

void Shape::cloth(float width, float top, float bottom) {
    sheet(28, 3, [&](float u, float v) -> Point {
        const float x = u * width, e = 0.01f;
        return {{x, mix(bottom, top, v), fold(x)}, normalize({-(fold(x + e) - fold(x - e)) / (2 * e), 0, 1})};
    });
}

template <class F>
void Shape::sew(int across, int along, float above, F place) {
    for (const float side : {1.0f, -1.0f})
        sheet(across, along, [&](float u, float v) -> Point {
            const Vec3 q = place((u * 2 - 1) * side, v);
            const float slope = (fold(q.x + 0.01f) - fold(q.x - 0.01f)) / 0.02f;
            const Vec3 n = normalize({-slope, 0, 1}) * side;
            return {Vec3{q.x, q.y, fold(q.x)} + n * above, n};
        });
}

// A ball of triangles, pushed in and out and cut flat here and there.
void Shape::stone(std::uint32_t seed, int detail, float roughness) {
    const float g = 1.618034f;
    std::vector<Vec3> points = {{-1, g, 0}, {1, g, 0}, {-1, -g, 0}, {1, -g, 0}, {0, -1, g}, {0, 1, g}, {0, -1, -g}, {0, 1, -g}, {g, 0, -1}, {g, 0, 1}, {-g, 0, -1}, {-g, 0, 1}};
    std::vector<std::array<int, 3>> faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                             {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (auto& p : points) p = normalize(p);
    for (int k = 0; k < detail; ++k) {
        std::map<std::pair<int, int>, int> middles;
        const auto middle = [&](int a, int b) {
            const auto [it, added] = middles.try_emplace(std::minmax(a, b), static_cast<int>(points.size()));
            if (added) points.push_back(normalize(points[a] + points[b]));
            return it->second;
        };
        std::vector<std::array<int, 3>> finer;
        for (const auto& [a, b, c] : faces) {
            const int ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
            for (const auto& f : {std::array{a, ab, ca}, {b, bc, ab}, {c, ca, bc}, {ab, bc, ca}}) finer.push_back(f);
        }
        faces = std::move(finer);
    }
    const auto r = [&](int i) { return world::unit(world::hash(i, 3, seed)); };
    for (auto& p : points) {
        const Vec3 n = p;
        float d = 1 + roughness * (0.6f * world::noise(n.x * 1.7f + 9 * r(1), n.y * 1.7f + n.z * 1.3f, seed) + 0.35f * world::noise(n.z * 3.4f, n.x * 3.1f - n.y * 2.7f, seed + 1) +
                                   0.14f * world::noise(n.y * 8 + n.x * 3, n.z * 8 - n.x * 5, seed + 2));
        for (int k = 0; k < 7; ++k) {
            const Vec3 cut = normalize({r(k * 3 + 10) * 2 - 1, r(k * 3 + 11) * 2 - 0.7f, r(k * 3 + 12) * 2 - 1});
            const float along = dot(n, cut), limit = 0.72f + 0.25f * r(k + 60);
            if (along * d > limit) d = mix(d, limit / along, 0.85f);
        }
        p = {n.x * d, n.y * d * 0.8f, n.z * d};
    }
    std::vector<Vec3> normals(points.size());
    for (const auto& [a, b, c] : faces) {
        const Vec3 n = cross(points[b] - points[a], points[c] - points[a]);
        for (const int v : {a, b, c}) normals[v] += n;
    }
    const auto first = static_cast<std::uint32_t>(vertices.size());
    for (std::size_t i = 0; i < points.size(); ++i) vertex(points[i], normalize(normals[i]));
    for (const auto& f : faces)
        for (const int v : f) indices.push_back(first + static_cast<std::uint32_t>(v));
}

// ---- models ----

namespace model {
namespace {

constexpr Paint kSuit{0.93f, 0.93f, 0.91f, 0, 0.75f}, kGrey{0.55f, 0.57f, 0.6f, 0, 0.6f}, kDark{0.16f, 0.17f, 0.2f, 0, 0.5f};
constexpr Paint kOrange{1, 0.45f, 0.12f, 0, 0.5f};
constexpr Paint kStripe{1, 1, 1, 0, 0.6f, 0, true}, kSteel{0.82f, 0.83f, 0.85f, 0.9f, 0.32f}, kGold{1.0f, 0.78f, 0.36f, 1, 0.16f};
constexpr Paint kWhite{0.92f, 0.92f, 0.93f, 0, 0.45f}, kCell{0.07f, 0.1f, 0.3f, 0.5f, 0.14f}, kFoil{0.98f, 0.72f, 0.3f, 1, 0.34f};
constexpr Paint kWarm{1, 0.82f, 0.5f, 0, 0.4f, 0.55f}, kBlue{0.45f, 0.8f, 1, 0, 0.4f, 0.8f}, kRed{1, 0.3f, 0.2f, 0, 0.4f, 0.9f};
constexpr Paint kRock{0.44f, 0.43f, 0.42f, 0, 1, 0, false, true}, kGlow{1, 1, 1, 0, 0.5f, 0.6f, true};

Vec3 spot(float x, float y, float z) { return {x, y, z}; }

// A window or hatch ring on a wall that faces +z.
void porthole(Shape& s, const Mat4& at, float r) {
    s.put(at * turn_x(kPi / 2)).with(kSteel).ring(r, r * 0.16f, 20, 6);
    s.with(kWarm).tube(r * 0.95f, r * 0.95f, 0.02f, 20);
}

void solar_wing(Shape& s, const Mat4& at, int columns, int rows, float cell) {
    s.with(kSteel).put(at).box(spot(static_cast<float>(columns) * cell / 2 + 0.06f, 0.025f, static_cast<float>(rows) * cell / 2 + 0.06f), 0.01f);
    s.with(kCell);
    for (int i = 0; i < columns; ++i)
        for (int j = 0; j < rows; ++j)
            s.put(at * move(spot((static_cast<float>(i) - static_cast<float>(columns - 1) / 2) * cell, 0.035f, (static_cast<float>(j) - static_cast<float>(rows - 1) / 2) * cell))).box(spot(cell * 0.47f, 0.01f, cell * 0.47f), 0.004f);
}

void wheel_shape(Shape& s) {
    // Lies along x, as an axle does.
    const Mat4 side = turn_z(kPi / 2);
    s.put(side).with(kSteel).tube(0.13f, 0.13f, 0.12f, 14);
    s.put(move(spot(0.13f, 0, 0)) * side).with({0.4f, 0.41f, 0.44f, 0.75f, 0.45f}).tube(0.375f, 0.375f, 0.26f, 26, false);
    for (const float x : {-0.12f, 0.12f}) s.put(move(spot(x, 0, 0)) * side).with(kSteel).ring(0.37f, 0.022f, 26, 6);
    for (int i = 0; i < 18; ++i) {  // cleats
        s.put(turn_x(static_cast<float>(i) * 2 * kPi / 18) * move(spot(0, 0.385f, 0)) * turn_y(0.5f)).with({0.62f, 0.6f, 0.55f, 0.6f, 0.5f}).box(spot(0.12f, 0.012f, 0.025f), 0.005f);
    }
    for (int i = 0; i < 6; ++i) {
        const float a = static_cast<float>(i) * kPi / 3;
        s.put({}).with(kFoil).beam(spot(0, 0.08f * std::cos(a), 0.08f * std::sin(a)), spot(0, 0.36f * std::cos(a), 0.36f * std::sin(a)), 0.016f, 6);
    }
}

void rover_shape(Shape& s, bool wrecked) {
    // The origin is the middle of the frame. Forward is -z.
    const Paint frame = wrecked ? Paint{0.5f, 0.48f, 0.45f, 0.5f, 0.7f} : kSteel, body = wrecked ? kGrey : kWhite;
    s.with(frame);
    for (const float x : {-0.62f, 0.62f}) s.put(move(spot(x, 0, 0))).box(spot(0.045f, 0.05f, 1.65f), 0.015f);
    for (const float z : {-1.6f, -0.55f, 0.5f, 1.6f}) s.put(move(spot(0, 0, z))).box(spot(0.66f, 0.04f, 0.045f), 0.015f);
    s.with(kGrey).put(move(spot(0, 0.03f, 0))).box(spot(0.6f, 0.02f, 1.6f), 0.01f);
    s.with(body).put(move(spot(0, 0.13f, -1.42f))).box(spot(0.55f, 0.15f, 0.26f), 0.06f);
    if (!wrecked) s.with(kStripe).put(move(spot(0, 0.29f, -1.42f))).box(spot(0.18f, 0.008f, 0.255f), 0.005f);
    s.with(kFoil).put(move(spot(0, 0.12f, 1.5f))).box(spot(0.58f, 0.13f, 0.22f), 0.03f);
    for (const float z : {-0.42f, 0.72f})
        for (const float x : {-0.36f, 0.36f}) {
            s.with(kDark).put(move(spot(x, 0.28f, z))).box(spot(0.25f, 0.045f, 0.24f), 0.03f);
            s.put(move(spot(x, 0.58f, z + 0.27f)) * turn_x(0.16f)).box(spot(0.25f, 0.3f, 0.035f), 0.03f);
            if (!wrecked) s.with(kStripe).put(move(spot(x, 0.84f, z + 0.335f)) * turn_x(0.16f)).box(spot(0.2f, 0.03f, 0.012f), 0.005f);
            s.with(frame).put({}).beam(spot(x - 0.2f, 0.02f, z), spot(x - 0.2f, 0.25f, z), 0.02f);
            s.beam(spot(x + 0.2f, 0.02f, z), spot(x + 0.2f, 0.25f, z), 0.02f);
        }
    // The console, the bar over the seats, and the antenna.
    s.with(kDark).put(move(spot(0, 0.5f, -1.0f)) * turn_x(-0.5f)).box(spot(0.2f, 0.15f, 0.04f), 0.02f);
    if (!wrecked) s.with(kBlue).put(move(spot(0, 0.5f, -0.957f)) * turn_x(-0.5f)).box(spot(0.16f, 0.1f, 0.005f), 0.003f);
    s.with(frame).put({}).beam(spot(0, 0.05f, -1.08f), spot(0, 0.4f, -1.0f), 0.03f);
    for (const float x : {-0.62f, 0.62f}) {
        s.beam(spot(x, 0, 1.1f), spot(x, 1.45f, 1.2f), 0.03f);
        for (const float z : {-1.12f, 1.12f}) s.beam(spot(x * 0.9f, 0, z), spot(x * 1.38f, -0.12f, z), 0.035f);
        // Fenders.
        for (const float z : {-1.12f, 1.12f})
            for (int i = -2; i <= 2; ++i) {
                const float a = static_cast<float>(i) * 0.36f;
                s.put(move(spot(x * 1.52f, -0.17f + 0.52f * std::cos(a), z + 0.52f * std::sin(a))) * turn_x(a)).with(wrecked ? kGrey : kStripe).box(spot(0.19f, 0.012f, 0.1f), 0.008f);
                s.with(frame).put({});
            }
    }
    s.beam(spot(-0.62f, 1.45f, 1.2f), spot(0.62f, 1.45f, 1.2f), 0.03f);
    if (!wrecked) {
        s.beam(spot(-0.5f, 0.2f, -1.55f), spot(-0.5f, 1.25f, -1.6f), 0.016f);
        s.put(move(spot(-0.5f, 1.3f, -1.62f)) * turn_x(-0.9f)).with(kFoil).dish(0.33f, 0.1f, 20);
    }
    for (const float x : {-0.4f, 0.4f}) {
        s.with(kSteel).put(move(spot(x, 0.16f, -1.67f)) * turn_x(-kPi / 2)).tube(0.085f, 0.1f, 0.06f, 14);
        s.with(wrecked ? kDark : Paint{1, 0.95f, 0.82f, 0, 0.3f, 1}).put(move(spot(x, 0.16f, -1.735f)) * turn_x(-kPi / 2)).tube(0.08f, 0.08f, 0.01f, 14);
        s.with(wrecked ? kDark : kRed).put(move(spot(x, 0.12f, 1.73f))).box(spot(0.07f, 0.03f, 0.01f), 0.004f);
    }
}

void legs(Shape& s, int n, float top_r, float top_y, float foot_r, float radius) {
    for (int i = 0; i < n; ++i) {
        const float a = (static_cast<float>(i) + 0.5f) * 2 * kPi / static_cast<float>(n), c = std::cos(a), d = std::sin(a);
        s.put({}).with(kFoil).beam(spot(top_r * c, top_y, top_r * d), spot(foot_r * c, 0.08f, foot_r * d), radius);
        s.beam(spot(top_r * c, top_y * 0.45f, top_r * d), spot(mix(top_r, foot_r, 0.62f) * c, top_y * 0.4f, mix(top_r, foot_r, 0.62f) * d), radius * 0.6f);
        s.put(move(spot(foot_r * c, 0, foot_r * d))).with(kSteel).tube(radius * 5, radius * 4, 0.09f, 16);
    }
}

void mast_shape(Shape& s) {
    for (int i = 0; i < 3; ++i) {
        const float a = static_cast<float>(i) * 2 * kPi / 3 + 0.5f, b = a + 2 * kPi / 3;
        const auto at = [](float angle, float y) { const float r = mix(0.75f, 0.16f, y / 7); return spot(r * std::cos(angle), y, r * std::sin(angle)); };
        s.put({}).with(kSteel).beam(at(a, 0), at(a, 7), 0.045f);
        for (int k = 0; k < 6; ++k) {
            const float y = static_cast<float>(k) * 1.15f;
            s.beam(at(a, y), at(b, y + 1.15f), 0.02f, 6);
            s.beam(at(a, y + 1.15f), at(b, y + 1.15f), 0.02f, 6);
        }
        s.put(move(at(a, 0))).with(kGrey).tube(0.22f, 0.18f, 0.12f, 12);
    }
    s.put(move(spot(0, 7.2f, 0)) * turn_z(0.5f) * turn_x(0.9f)).with(kWhite).dish(1.15f, 0.36f);
    s.with(kSteel).put(move(spot(0, 7, 0))).ball(spot(0.2f, 0.2f, 0.2f), 14);
    s.with(kWhite).put(move(spot(0.95f, 0.6f, 0))).box(spot(0.28f, 0.55f, 0.36f), 0.05f);
    s.with(kDark).put(move(spot(1.24f, 0.7f, 0))).box(spot(0.01f, 0.3f, 0.26f), 0.01f);
    s.with(kGlow).put(move(spot(1.25f, 0.85f, 0))).box(spot(0.012f, 0.05f, 0.18f), 0.005f);
    s.put(move(spot(0, 7.9f, 0))).ball(spot(0.1f, 0.1f, 0.1f), 12);
}

void hab_shape(Shape& s) {
    s.with(kGrey).put({}).tube(6.6f, 6.2f, 0.5f, 40);
    s.with(kWhite).put(move(spot(0, 0.5f, 0))).tube(5.6f, 5.6f, 2.2f, 40, false);
    s.with(kStripe).put(move(spot(0, 2.0f, 0))).tube(5.63f, 5.63f, 0.28f, 40, false);
    s.with(kWhite).put(move(spot(0, 2.7f, 0))).ball(spot(5.6f, 3.1f, 5.6f), 40);
    s.with(kSteel).put(move(spot(0, 2.7f, 0))).ring(5.6f, 0.09f, 48, 6);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * kPi / 4 + kPi / 8;
        porthole(s, turn_y(a) * move(spot(0, 1.45f, 5.6f)), 0.42f);
        const float b = 0.72f;
        porthole(s, turn_y(a) * move(spot(0, 2.7f + 3.1f * std::sin(b), 5.6f * std::cos(b))) * turn_x(-1.0f), 0.55f);
        // Ribs over the dome.
        const float c = a + kPi / 8;
        for (int k = 0; k < 7; ++k) {
            const auto on = [&](int n) { const float e = static_cast<float>(n) * kPi / 14; return spot(5.63f * std::cos(e) * std::sin(c), 2.7f + 3.13f * std::sin(e), 5.63f * std::cos(e) * std::cos(c)); };
            s.put({}).with(kSteel).beam(on(k), on(k + 1), 0.05f, 6);
        }
    }
    s.with(kSteel).put(move(spot(0, 5.75f, 0))).tube(0.9f, 0.7f, 0.35f, 24);
    s.put({}).beam(spot(0.3f, 6, 0), spot(0.3f, 8.6f, 0), 0.035f);
    s.with(kRed).put(move(spot(0.3f, 8.65f, 0))).ball(spot(0.09f, 0.09f, 0.09f), 10);
    // The airlock, towards +z where people arrive.
    s.with(kWhite).put(move(spot(0, 1.6f, 5.0f)) * turn_x(kPi / 2)).tube(1.35f, 1.35f, 2.6f, 28);
    s.with(kStripe).put(move(spot(0, 1.6f, 7.3f)) * turn_x(kPi / 2)).tube(1.38f, 1.38f, 0.18f, 28);
    s.with(kDark).put(move(spot(0, 1.5f, 7.6f))).box(spot(0.62f, 1.02f, 0.06f), 0.05f);
    s.with(kWarm).put(move(spot(0, 1.95f, 7.67f))).box(spot(0.28f, 0.2f, 0.01f), 0.01f);
    s.with(kGrey).put(move(spot(0, 0.22f, 8.3f))).box(spot(1.0f, 0.1f, 0.8f), 0.04f);
    for (const float x : {-1.0f, 1.0f}) s.with(kWarm).put(move(spot(x, 2.75f, 7.5f))).ball(spot(0.1f, 0.1f, 0.1f), 12);
}

void greenhouse_shape(Shape& s) {
    s.with(kGrey).put(move(spot(0, 0.15f, 0))).box(spot(3.1f, 0.15f, 6.1f), 0.06f);
    for (int i = 0; i <= 6; ++i) {
        const float z = -6 + static_cast<float>(i) * 2;
        for (int k = 0; k < 10; ++k) {
            const auto on = [&](int n) { const float a = static_cast<float>(n) * kPi / 10; return spot(2.9f * std::cos(a), 0.3f + 2.7f * std::sin(a), z); };
            s.put({}).with(kSteel).beam(on(k), on(k + 1), 0.055f, 6);
            if (i < 6 && k % 2 == 0) s.beam(on(k), on(k) + spot(0, 0, 2), 0.03f, 6);
        }
    }
    for (const float x : {-1.7f, 0.0f, 1.7f}) {
        s.with(kWhite).put(move(spot(x, 0.6f, 0))).box(spot(0.5f, 0.3f, 5.5f), 0.05f);
        s.with({0.85f, 0.45f, 0.95f, 0, 0.5f, 0.8f}).put(move(spot(x, 2.3f, 0))).box(spot(0.06f, 0.03f, 5.4f), 0.01f);
        for (int i = 0; i < 16; ++i) {
            const float r = world::unit(world::hash(i, static_cast<int>(x * 10), 5));
            s.with({0.2f + 0.25f * r, 0.62f, 0.22f, 0, 0.7f, 0.04f}).put(move(spot(x + (r - 0.5f) * 0.3f, 1.0f + r * 0.15f, -5.1f + static_cast<float>(i) * 0.68f))).ball(spot(0.32f, 0.28f + 0.25f * r, 0.32f), 8);
        }
    }
}

void lander_shape(Shape& s) {
    legs(s, 4, 1.7f, 2.2f, 4.2f, 0.09f);
    s.put(move(spot(0, 1.3f, 0)) * turn_y(kPi / 8)).with(kFoil).tube(2.2f, 2.2f, 1.6f, 8);
    s.put(move(spot(0, 0.5f, 0))).with(kDark).tube(0.8f, 0.35f, 0.9f, 20, false);
    s.put(move(spot(0, 2.9f, 0)) * turn_y(kPi / 8)).with(kDark).tube(1.9f, 1.7f, 0.1f, 8);
    for (int i = 0; i < 9; ++i) s.put({}).with(kSteel).beam(spot(-0.25f, 0.3f + 0.28f * static_cast<float>(i), 3.9f - 0.2f * static_cast<float>(i)), spot(0.25f, 0.3f + 0.28f * static_cast<float>(i), 3.9f - 0.2f * static_cast<float>(i)), 0.02f, 6);
    // A flag, held out by a rod, bleached by the sun.
    s.beam(spot(6, 0, 3), spot(6, 2.3f, 3), 0.02f);
    s.beam(spot(6, 2.25f, 3), spot(7.2f, 2.25f, 3), 0.012f);
    s.with({0.95f, 0.94f, 0.92f, 0, 0.9f}).put(move(spot(6.6f, 1.88f, 3))).box(spot(0.58f, 0.36f, 0.008f), 0.004f);
}

// A blue flag with a strawberry, on a pole. It is held out by a rod, as there is no wind.
void flag_shape(Shape& s) {
    constexpr float kWide = 3.3f, kTall = 2.2f, kTop = 7.6f;
    s.with(kGrey).put({}).tube(0.5f, 0.35f, 0.25f, 20);
    s.with(kSteel).put({}).beam(spot(0, 0, 0), spot(0, kTop + 0.25f, 0), 0.055f, 14);
    s.beam(spot(0, kTop + 0.03f, 0), spot(kWide, kTop + 0.03f, 0), 0.018f);
    s.with(kFoil).put(move(spot(0, kTop + 0.32f, 0))).ball(spot(0.11f, 0.11f, 0.11f), 16);
    // Darker than on a screen, as the sun here is strong.
    s.put(move(spot(0.06f, kTop, 0)));
    s.with({0.03f, 0.16f, 0.62f, 0, 0.85f}).cloth(kWide, 0, -kTall);

    // Everything below is measured from the middle of the flag.
    const auto sew = [&](int across, int along, float above, auto place) {
        s.sew(across, along, above, [&](float u, float v) { return place(u, v) + spot(kWide / 2, -kTall / 2, 0); });
    };
    // Half as wide as this, `t` of the way from the top to the tip.
    const auto half = [](float t) { return 0.62f * std::pow(std::max(0.0f, std::sin(kPi * std::pow(t, 0.55f))), 0.75f); };
    constexpr float kFrom = 0.5f, kLong = 1.35f;
    s.with({0.8f, 0.03f, 0.06f, 0, 0.6f});
    sew(20, 28, 0.012f, [&](float u, float v) {
        const float t = 0.5f - 0.5f * std::cos(kPi * v);
        return spot(u * half(t), kFrom - kLong * t, 0);
    });
    s.with({0.95f, 0.75f, 0.25f, 0, 0.6f});
    for (int row = 0; row < 5; ++row) {
        const int count = 5 - row;
        const float t = 0.26f + 0.145f * static_cast<float>(row);
        for (int i = 0; i < count; ++i) {
            const float x = count == 1 ? 0 : (static_cast<float>(i) / static_cast<float>(count - 1) * 2 - 1) * half(t) * 0.74f, y = kFrom - kLong * t;
            sew(4, 6, 0.018f, [&](float u, float v) { return spot(x + u * 0.026f * std::sin(kPi * v), y + 0.048f - 0.096f * v, 0); });
        }
    }
    // The leaves and the stalk.
    s.with({0.05f, 0.45f, 0.1f, 0, 0.7f});
    for (int i = 0; i < 5; ++i) {
        const float a = (static_cast<float>(i) - 2) * 0.62f, length = i % 4 ? 0.44f : 0.52f, sa = std::sin(a), ca = std::cos(a);
        sew(6, 10, 0.024f + 0.003f * static_cast<float>(i % 2), [&](float u, float v) {
            const float w = u * 0.13f * std::pow(std::sin(kPi * std::pow(v, 0.8f)), 0.8f), d = v * length;
            return spot(sa * d + ca * w, kFrom + 0.04f - ca * d + sa * w, 0);
        });
    }
    sew(4, 6, 0.024f, [&](float u, float v) { return spot(0.09f * (1 - v) * (1 - v) + u * 0.035f, kFrom + 0.3f - 0.3f * v, 0); });
}

constexpr Paint kShell{0.27f, 0.2f, 0.36f, 0.25f, 0.3f}, kSkin{0.4f, 0.24f, 0.4f, 0, 0.45f}, kEye{1, 1, 1, 0, 0.3f, 0.9f, true};

// About 1.6 m long, facing -z, with its belly at the origin. Six legs go on separately.
void stalker_shape(Shape& s) {
    s.with(kShell).put(move(spot(0, 0.08f, 0.42f)) * turn_x(0.25f)).ball(spot(0.3f, 0.26f, 0.52f), 20);
    for (int i = 0; i < 4; ++i) s.put(move(spot(0, 0.3f - 0.025f * static_cast<float>(i * i), 0.12f + 0.2f * static_cast<float>(i))) * turn_x(0.9f)).tube(0.07f, 0, 0.26f, 8);
    s.put(move(spot(0, 0.05f, -0.15f))).ball(spot(0.26f, 0.2f, 0.32f), 18);
    s.with(kSkin).put(move(spot(0, 0, 0.1f))).ball(spot(0.2f, 0.17f, 0.5f), 16);
    s.with(kShell).put(move(spot(0, 0.12f, -0.55f)) * turn_x(-0.2f)).ball(spot(0.19f, 0.15f, 0.29f), 18, 0.8f);
    for (const float x : {-1.0f, 1.0f}) {
        s.with(kEye).put(move(spot(x * 0.1f, 0.19f, -0.72f))).ball(spot(0.05f, 0.04f, 0.06f), 10);
        s.put(move(spot(x * 0.15f, 0.2f, -0.6f))).ball(spot(0.028f, 0.028f, 0.04f), 8);
        s.put(move(spot(x * 0.2f, 0.2f, 0.42f))).ball(spot(0.05f, 0.05f, 0.24f), 10);
        s.with({0.75f, 0.68f, 0.55f, 0, 0.4f}).put(move(spot(x * 0.1f, 0.02f, -0.74f)) * turn_y(x * -0.35f) * turn_x(-kPi / 2 - 0.2f)).tube(0.04f, 0, 0.32f, 8);
    }
}

void mite_shape(Shape& s) {
    s.with(kShell).put({}).ball(spot(0.62f, 0.2f, 0.42f), 22);
    s.with(kSkin).put(move(spot(0, -0.08f, 0.05f))).ball(spot(0.4f, 0.2f, 0.36f), 16);
    for (const float x : {-1.0f, 1.0f}) {
        s.with(kShell).put(move(spot(x * 0.62f, 0.02f, 0.12f)) * turn_z(x * -0.35f) * turn_y(x * -0.5f)).ball(spot(0.55f, 0.045f, 0.24f), 14);
        s.with(kEye).put(move(spot(x * 0.17f, 0.08f, -0.36f))).ball(spot(0.07f, 0.06f, 0.06f), 10);
    }
    for (int i = -2; i <= 2; ++i) {
        const float x = static_cast<float>(i) * 0.14f;
        s.with(kSkin).put({}).beam(spot(x, -0.05f, 0.3f), spot(x * 1.5f, -0.12f, 0.95f), 0.03f, 6);
        s.with(kEye).put(move(spot(x * 1.5f, -0.12f, 0.98f))).ball(spot(0.045f, 0.045f, 0.045f), 8);
    }
}

void nest_shape(Shape& s) {
    s.with(kShell).put(move(spot(0, 0.2f, 0)) * scale(spot(3.4f, 3.1f, 3.4f))).stone(812, 4, 0.5f);
    for (int i = 0; i < 9; ++i) {
        const float a = static_cast<float>(i) * 2 * kPi / 9, r = world::unit(world::hash(i, 0, 61));
        s.with(kShell).put(move(spot(2.7f * std::cos(a), -0.3f, 2.7f * std::sin(a))) * turn_y(-a) * turn_z(0.55f - r * 0.3f)).tube(0.5f, 0.02f, 3.4f + 2 * r, 9);
        s.with(kEye).put(move(spot((2.5f + r) * std::cos(a + 0.35f), 0.7f + 1.2f * r, (2.5f + r) * std::sin(a + 0.35f)))).ball(spot(0.38f, 0.5f, 0.38f), 14);
    }
}

// Stands on its tail when at rest; the nose is at -z.
void rocket_shape(Shape& s) {
    const Mat4 up = turn_x(-kPi / 2);  // so that y runs from the tail to the nose
    s.with(kWhite).put(up * move(spot(0, -3.2f, 0))).tube(1.3f, 1.3f, 5.8f, 32);
    s.put(up * move(spot(0, 2.6f, 0))).tube(1.3f, 0.85f, 1.4f, 32);
    s.with(kSteel).put(up * move(spot(0, 4, 0))).tube(0.8f, 0.75f, 0.75f, 28);
    s.with(kStripe).put(up * move(spot(0, 4.75f, 0))).ring(0.72f, 0.09f, 32, 8);
    s.with(kDark).put(up * move(spot(0, 4.72f, 0))).tube(0.62f, 0.6f, 0.1f, 24);
    s.with(kStripe).put(up * move(spot(0, 1.6f, 0))).tube(1.315f, 1.315f, 0.5f, 32, false);
    s.put(up * move(spot(0, -2.6f, 0))).tube(1.315f, 1.315f, 0.25f, 32, false);
    for (int i = 0; i < 4; ++i) {
        const Mat4 side = up * turn_y(static_cast<float>(i) * kPi / 2 + kPi / 4);
        porthole(s, side * move(spot(0, 0.5f, 1.29f)), 0.3f);
        s.with(kGrey).put(side * move(spot(0, 2.1f, 1.32f))).box(spot(0.16f, 0.16f, 0.1f), 0.03f);
        s.with(kFoil).put(side).beam(spot(0, -1.4f, 1.25f), spot(0, -5.05f, 2.7f), 0.09f, 10);
        s.beam(spot(0, -3.1f, 1.2f), spot(0, -4.4f, 2.42f), 0.06f, 8);
        s.with(kSteel).put(side * move(spot(0, -5.2f, 2.75f))).tube(0.42f, 0.34f, 0.12f, 18);
    }
    s.with(kDark).put(up * move(spot(0, -4.6f, 0))).tube(0.95f, 0.42f, 1.4f, 26, false);
    s.with(kSteel).put(up * move(spot(0, -4.6f, 0))).ring(0.95f, 0.05f, 30, 6);
}

// A frame round an opening, in the plane across `axis`.
void opening(Shape& s, const ::station::Box& b, int axis, float wide, float deep) {
    const Mat4 turned = move(spot(b.middle.x, b.middle.y, b.middle.z)) * (axis == 0 ? turn_y(kPi / 2) : axis == 1 ? turn_x(kPi / 2) : Mat4{});
    const float across = axis == 0 ? b.half.z : b.half.x, high = axis == 1 ? b.half.z : b.half.y;
    for (const float side : {-1.0f, 1.0f}) {
        s.put(turned * move(spot(side * across, 0, 0))).box(spot(wide, high + wide, deep), 0.03f);
        s.put(turned * move(spot(0, side * high, 0))).box(spot(across + wide, wide, deep), 0.03f);
    }
}

void station_shape(Shape& s) {
    // Bright outside and in, with darker floors.
    for (const auto& w : ::station::walls()) {
        const auto& b = w.box;
        s.with(w.up < 0 ? Paint{0.62f, 0.64f, 0.68f, 0, 0.55f} : kWhite).put(move(spot(b.middle.x, b.middle.y, b.middle.z))).box(spot(b.half.x, b.half.y, b.half.z), 0.012f);
    }
    for (const auto& w : ::station::kWindows) {
        const int axis = w.half.x < 0.3f ? 0 : w.half.y < 0.3f ? 1 : 2;
        s.with(kSteel);
        opening(s, w, axis, 0.09f, 0.3f);
        // Bars, so that nobody takes the glass for a door.
        const float across = axis == 0 ? w.half.z : w.half.x, high = axis == 1 ? w.half.z : w.half.y;
        const Mat4 turned = move(spot(w.middle.x, w.middle.y, w.middle.z)) * (axis == 0 ? turn_y(kPi / 2) : axis == 1 ? turn_x(kPi / 2) : Mat4{});
        const int n = std::max(2, static_cast<int>(std::lround(across / 1.2f)));
        for (int i = 1; i < n; ++i) s.put(turned * move(spot(across * (2 * static_cast<float>(i) / static_cast<float>(n) - 1), 0, 0))).box(spot(0.045f, high, 0.1f), 0.01f);
        if (high > 1.5f)
            for (const float y : {-0.33f, 0.33f}) s.put(turned * move(spot(0, y * high, 0))).box(spot(across, 0.045f, 0.1f), 0.01f);
    }
    // Round the hangar: frames, and stripes at its mouth.
    for (int i = 0; i < 5; ++i) {
        const float z = -9.6f + static_cast<float>(i) * 4.6f;
        s.with(kSteel);
        for (const float y : {-5.1f, 5.1f}) s.put(move(spot(0, y, z))).box(spot(8.7f, 0.12f, 0.2f), 0.04f);
        for (const float x : {-8.6f, 8.6f})
            if (std::abs(z - 4) > 1.9f) s.put(move(spot(x, 0, z))).box(spot(0.12f, 5.1f, 0.2f), 0.04f);
    }
    s.with(kStripe);
    for (const float x : {-8.25f, 8.25f}) s.put(move(spot(x, 0, 10.5f))).box(spot(0.27f, 5, 0.05f), 0.02f);
    for (const float y : {-4.75f, 4.75f}) s.put(move(spot(0, y, 10.5f))).box(spot(8.5f, 0.27f, 0.05f), 0.02f);
    // The capsule that takes people home.
    const auto& c = ::station::kCapsule;
    s.with(kFoil).put(move(spot(c.x, c.y - 1.4f, c.z))).tube(1.35f, 0.7f, 2.3f, 24);
    s.with(kStripe).put(move(spot(c.x, c.y - 1.2f, c.z))).tube(1.36f, 1.2f, 0.4f, 24, false);
    s.with({0.3f, 1, 0.5f, 0, 0.4f, 0.8f}).put(move(spot(c.x, c.y + 0.95f, c.z))).ball(spot(0.16f, 0.1f, 0.16f), 12);
    // Tubes, docking nodes and their ports.
    for (const auto& p : ::station::kPorts) {
        s.with(kSteel).put(move(spot(p.x, p.y, p.z - 0.35f)) * turn_x(kPi / 2)).tube(1.1f, 0.95f, 0.35f, 30);
        s.with(kDark).put(move(spot(p.x, p.y, p.z)) * turn_x(kPi / 2)).tube(0.62f, 0.62f, 0.02f, 24);
        s.with({0.35f, 1, 0.55f, 0, 0.4f, 0.9f}).put(move(spot(p.x, p.y, p.z)) * turn_x(kPi / 2)).ring(0.95f, 0.06f, 40, 6);
        for (const float a : {0.0f, 1.0f, 2.0f, 3.0f}) {  // marks to line up with
            s.put(move(spot(p.x, p.y, p.z)) * turn_z(a * kPi / 2) * move(spot(1.7f, 0, 0.02f))).box(spot(0.45f, 0.05f, 0.03f), 0.01f);
        }
    }
    // The truss, its wings and the shaft of the ring.
    s.with(kSteel).put(move(spot(0, 6.6f, 0))).box(spot(0.8f, 1.7f, 0.8f), 0.05f);
    for (const float y : {-0.75f, 0.75f})
        for (const float z : {-0.75f, 0.75f}) s.put({}).beam(spot(-62, 9 + y, z), spot(62, 9 + y, z), 0.09f, 6);
    for (int i = -31; i < 31; ++i) {
        const float x = static_cast<float>(i) * 2, up = i % 2 ? 0.75f : -0.75f;
        for (const float z : {-0.75f, 0.75f}) s.put({}).beam(spot(x, 9 - up, z), spot(x + 2, 9 + up, z), 0.05f, 5);
        s.beam(spot(x, 9 + up, -0.75f), spot(x, 9 + up, 0.75f), 0.05f, 5);
    }
    for (std::size_t i = ::station::kFirstWing; i < std::size(::station::kOutside); ++i) {
        const auto& w = ::station::kOutside[i].middle;
        solar_wing(s, move(spot(w.x, w.y, w.z)) * turn_x(kPi / 2), 4, 9, 1.95f);
        s.with(kSteel).put({}).beam(spot(w.x, 9, 0), spot(w.x, w.y, 0), 0.12f);
    }
    // What the ring turns on.
    s.with(kSteel).put(move(spot(0, 0, -17.6f)) * turn_x(kPi / 2)).ring(3.3f, 0.3f, 40, 10);
    s.put(move(spot(0, 0, -20.4f)) * turn_x(kPi / 2)).ring(3.3f, 0.3f, 40, 10);
    for (const float x : {-61.5f, 61.5f}) s.with(x < 0 ? kRed : Paint{0.3f, 1, 0.4f, 0, 0.4f, 0.9f}).put(move(spot(x, 9, 0))).ball(spot(0.3f, 0.3f, 0.3f), 12);
    s.with(kWhite).put(move(spot(-5, 7.6f, -6)) * turn_x(-0.7f) * turn_z(0.4f)).dish(2.4f, 0.7f, 32);
    s.with(kSteel).put({}).beam(spot(-5, 5.3f, -6), spot(-5, 7.6f, -6), 0.12f);
}

// Along the upper edges of every room. Their colour changes, so they are apart.
void station_lights_shape(Shape& s) {
    s.with(kGlow);
    for (const auto& r : ::station::kRooms) {
        const bool level = r.along != 1;
        for (const float side : {-1.0f, 1.0f}) {
            const float in = r.along < 0 ? 0.35f : 0.12f, thick = r.along < 0 ? 0.09f : 0.05f;
            if (!level) s.put(move(spot(r.middle.x + side * (r.half.x - in), r.middle.y, r.middle.z - r.half.z + in))).box(spot(thick, r.half.y, thick), 0.02f);
            else if (r.along == 0) s.put(move(spot(r.middle.x, r.middle.y + r.half.y - in, r.middle.z + side * (r.half.z - in)))).box(spot(r.half.x, thick, thick), 0.02f);
            else s.put(move(spot(r.middle.x + side * (r.half.x - in), r.middle.y + r.half.y - in, r.middle.z))).box(spot(thick, thick, r.half.z * (r.along < 0 ? 0.92f : 1)), 0.02f);
        }
    }
}

void screen(Shape& s, const Mat4& at, float w, float h, Paint colour) {
    s.with(kDark).put(at).box(spot(w, h, 0.05f), 0.02f);
    s.with(colour).put(at * move(spot(0, 0, 0.045f))).box(spot(w * 0.9f, h * 0.86f, 0.012f), 0.005f);
    s.with(kDark);
    for (int i = 1; i < 4; ++i) s.put(at * move(spot(-w * 0.15f * static_cast<float>(i % 2 + 1), h * (0.5f * static_cast<float>(i) - 1), 0.06f))).box(spot(w * 0.5f, 0.018f, 0.004f), 0.002f);
}

void station_inside_shape(Shape& s) {
    using ::station::Look;
    constexpr Paint leaf{0.3f, 0.62f, 0.26f, 0, 0.8f}, bark{0.42f, 0.29f, 0.2f, 0, 0.9f}, soil{0.25f, 0.18f, 0.14f, 0, 1}, cloth{0.32f, 0.45f, 0.72f, 0, 0.9f}, wood{0.72f, 0.52f, 0.34f, 0, 0.6f}, mint{0.4f, 1, 0.75f, 0, 0.4f, 0.5f};
    const auto r = [](int i, int k) { return world::unit(world::hash(i, k, 71)); };
    // Doorways, and rails along the passages.
    for (const auto& c : ::station::kRooms) {
        if (c.along < 0) continue;
        for (const float side : {-1.0f, 1.0f}) {
            ::station::Box door{c.middle, c.half};
            (c.along == 0 ? door.middle.x : c.along == 1 ? door.middle.y : door.middle.z) += side * (::station::part(c.half, c.along) + 0.25f);
            (c.along == 0 ? door.half.x : c.along == 1 ? door.half.y : door.half.z) = 0.25f;
            s.with(kStripe);
            opening(s, door, c.along, 0.1f, 0.34f);
        }
        const Vec3 way{c.along == 0 ? c.half.x : 0, c.along == 1 ? c.half.y : 0, c.along == 2 ? c.half.z : 0}, m{c.middle.x, c.middle.y, c.middle.z};
        const Vec3 off = c.along == 1 ? spot(0, 0, c.half.z - 0.14f) : spot(0, -c.half.y + 0.5f, 0), wide = c.along == 0 ? spot(0, 0, c.half.z - 0.14f) : spot(c.half.x - 0.14f, 0, 0);
        s.with(kFoil).put({});
        for (const float side : {-1.0f, 1.0f}) s.beam(m - way + off + wide * side, m + way + off + wide * side, 0.035f, 8);
    }
    int n = 0;
    for (const auto& f : ::station::kFittings) {
        const auto& b = f.box;
        const Mat4 at = move(spot(b.middle.x, b.middle.y, b.middle.z));
        const Vec3 h{b.half.x, b.half.y, b.half.z};
        ++n;
        switch (f.look) {
            case Look::bed:
                s.with(kWhite).put(at * move(spot(0, -0.05f, 0))).box(spot(h.x, h.y - 0.05f, h.z), 0.1f);
                s.with(soil).put(at * move(spot(0, h.y - 0.06f, 0))).box(spot(h.x - 0.15f, 0.05f, h.z - 0.15f), 0.02f);
                for (int i = 0; i < 46; ++i) {
                    const float x = (r(i, n) * 2 - 1) * (h.x - 0.4f), z = (r(i, n + 40) * 2 - 1) * (h.z - 0.4f), tall = 0.3f + 0.7f * r(i, n + 80);
                    if (x * (b.middle.x < 0 ? 1 : -1) > h.x - 0.9f) continue;  // where the strawberries are
                    s.with({0.22f + 0.2f * r(i, 1), 0.5f + 0.25f * r(i, 2), 0.2f, 0, 0.8f}).put(at * move(spot(x, h.y, z)) * turn_y(r(i, 3) * 6) * turn_z(0.3f * r(i, 4))).ball(spot(0.16f + 0.2f * r(i, 5), tall * 0.6f, 0.14f), 8);
                    if (i % 4 == 0) s.with(i % 8 ? Paint{1, 0.55f, 0.75f, 0, 0.6f, 0.12f} : Paint{1, 0.85f, 0.35f, 0, 0.6f, 0.12f}).put(at * move(spot(x, h.y + tall * 0.7f, z))).ball(spot(0.11f, 0.08f, 0.11f), 8);
                }
                break;
            case Look::tree:
                s.with(bark).put(at * move(spot(0, -h.y, 0))).tube(0.26f, 0.14f, h.y * 2, 12);
                for (int i = 0; i < 9; ++i) {
                    const float a = static_cast<float>(i) * 2.4f, far = i ? 1.15f : 0, size = 1.0f + 0.5f * r(i, n + 9);
                    s.with({leaf.r + 0.1f * r(i, 6), leaf.g + 0.12f * r(i, 7), leaf.b, 0, 0.85f}).put(at * move(spot(far * std::cos(a), h.y + 0.2f + 1.1f * r(i, n), far * std::sin(a))) * scale(size)).stone(400 + static_cast<unsigned>(n * 10 + i), 2, 0.35f);
                }
                break;
            case Look::bench:
                s.with(kWhite).put(at).box(spot(h.x, h.y - 0.08f, h.z), 0.06f);
                s.with(kDark).put(at * move(spot(0, h.y - 0.05f, 0))).box(spot(h.x + 0.05f, 0.05f, h.z + 0.05f), 0.02f);
                if (b.middle.z < -42) {  // the chimes hang from a rail
                    s.with(kSteel).put(at * move(spot(0, 0, 0.4f)));
                    s.beam(spot(-5, h.y + 1.6f, 0), spot(3 + 2, h.y + 1.6f, 0), 0.05f, 10);
                    for (const float x : {-5.0f, 5.0f}) s.beam(spot(x, h.y, 0), spot(x, h.y + 1.6f, 0), 0.05f, 10);
                    break;
                }
                for (int i = 0; i < 5; ++i) {  // finds from below, in jars
                    const Mat4 jar = at * move(spot(-5.8f + static_cast<float>(i) * 1.9f, h.y, 0));
                    s.with(kSteel).put(jar).tube(0.42f, 0.42f, 0.14f, 20);
                    s.put(jar * move(spot(0, 1.3f, 0))).tube(0.42f, 0.36f, 0.12f, 20);
                    for (int k = 0; k < 3; ++k) s.put(jar).beam(spot(0.37f * std::cos(static_cast<float>(k) * 2.1f), 0.1f, 0.37f * std::sin(static_cast<float>(k) * 2.1f)), spot(0.37f * std::cos(static_cast<float>(k) * 2.1f), 1.3f, 0.37f * std::sin(static_cast<float>(k) * 2.1f)), 0.02f, 6);
                    if (i % 2) s.with(kRock).put(jar * move(spot(0, 0.7f, 0)) * scale(0.27f)).stone(500 + static_cast<unsigned>(i), 3, 0.4f);
                    else for (int k = 0; k < 4; ++k) s.with({0.4f, 0.85f, 1, 0.1f, 0.1f, 0.3f}).put(jar * move(spot(0, 0.35f, 0)) * turn_y(static_cast<float>(k) * 1.6f) * turn_z(0.4f * r(i, k))).tube(0.07f, 0.02f, 0.4f + 0.5f * r(i, k + 5), 6);
                }
                break;
            case Look::console: {
                const bool front = h.x > h.z;
                s.with(kGrey).put(at).box(h, 0.08f);
                const int screens = 5;
                for (int i = 0; i < screens; ++i) {
                    const float along = (static_cast<float>(i) - 2) * (front ? h.x : h.z) * 0.38f;
                    const Mat4 place = front ? at * move(spot(along, h.y + 0.42f, -0.35f)) * turn_x(-0.35f) : at * move(spot(b.middle.x < 0 ? -0.3f : 0.3f, h.y + 0.42f, along)) * turn_y(b.middle.x < 0 ? kPi / 2 : -kPi / 2) * turn_x(-0.35f);
                    screen(s, place, front ? 0.85f : 0.62f, 0.42f, i % 3 == 0 ? kWarm : i % 3 == 1 ? Paint{kBlue.r, kBlue.g, kBlue.b, 0, 0.4f, 0.45f} : mint);
                }
                break;
            }
            case Look::bunk:
                s.with(kWhite).put(at * move(spot(0, 0, -h.z + 0.08f))).box(spot(h.x, h.y, 0.08f), 0.04f);
                for (const float x : {-1.0f, 1.0f}) s.put(at * move(spot(x * (h.x - 0.08f), 0, 0))).box(spot(0.08f, h.y, h.z), 0.04f);
                for (const float y : {-h.y + 0.3f, 0.25f}) {
                    s.with(kGrey).put(at * move(spot(0, y, 0))).box(spot(h.x - 0.1f, 0.12f, h.z), 0.04f);
                    s.with(cloth).put(at * move(spot(0.3f, y + 0.27f, 0))).box(spot(h.x - 0.55f, 0.16f, h.z - 0.12f), 0.1f);
                    s.with(kSuit).put(at * move(spot(-h.x + 0.55f, y + 0.27f, 0))).ball(spot(0.32f, 0.16f, 0.6f), 14, 0.7f);
                    s.with(kWarm).put(at * move(spot(-h.x + 0.3f, y + 1.35f, -h.z + 0.2f))).box(spot(0.12f, 0.05f, 0.03f), 0.01f);
                }
                s.with(kGrey).put(at * move(spot(0, h.y - 0.06f, 0))).box(spot(h.x, 0.08f, h.z), 0.04f);
                break;
            case Look::table:
                s.with(wood).put(at * move(spot(0, h.y - 0.07f, 0))).box(spot(h.x, 0.07f, h.z), 0.04f);
                s.with(kSteel).put(at * move(spot(0, -h.y, 0))).tube(0.5f, 0.18f, h.y * 2 - 0.1f, 18);
                for (const float x : {-1.5f, 1.5f}) s.with(x < 0 ? kStripe : cloth).put(at * move(spot(x, h.y, 0.4f))).tube(0.13f, 0.16f, 0.26f, 14);
                break;
            case Look::jukebox:
                s.with({0.55f, 0.16f, 0.2f, 0, 0.3f}).put(at * move(spot(0, -0.35f, 0))).box(spot(h.x, h.y - 0.35f, h.z), 0.12f);
                s.put(at * move(spot(0, 0.75f, -h.z)) * turn_x(kPi / 2)).tube(h.x, h.x, h.z * 2, 30);
                s.with(kWarm).put(at * move(spot(0, 0.75f, -h.z - 0.02f)) * turn_x(kPi / 2)).ring(h.x - 0.14f, 0.05f, 30, 8);
                s.put(at * move(spot(0, 0.75f, h.z + 0.02f)) * turn_x(kPi / 2)).ring(h.x - 0.14f, 0.05f, 30, 8);
                for (int i = 0; i < 6; ++i) s.with(kGold).put(at * move(spot(-0.55f + 0.22f * static_cast<float>(i), -0.8f, -h.z))).box(spot(0.05f, 0.45f, 0.03f), 0.01f);
                for (int i = 0; i < 6; ++i) s.with(kGold).put(at * move(spot(-0.55f + 0.22f * static_cast<float>(i), -0.8f, h.z))).box(spot(0.05f, 0.45f, 0.03f), 0.01f);
                break;
            case Look::printer:
                s.with(kWhite).put(at * move(spot(0, -0.6f, 0))).box(spot(h.x, h.y - 0.6f, h.z), 0.1f);
                s.put(at * move(spot(0, h.y - 0.25f, 0))).box(spot(h.x, 0.25f, h.z), 0.1f);
                for (const float x : {-1.0f, 1.0f}) s.put(at * move(spot(x * (h.x - 0.1f), 0.75f, 0))).box(spot(0.1f, 0.75f, h.z), 0.04f);
                s.with(kSteel).put(at * move(spot(0, h.y - 0.75f, 0))).tube(0.05f, 0.14f, 0.3f, 14);
                s.with(kWarm).put(at * move(spot(0, 0.45f, 0))).box(spot(0.5f, 0.02f, 0.4f), 0.01f);
                break;
            case Look::pedestal:
                s.with(kGrey).put(at * move(spot(0, -h.y, 0))).tube(1.5f, 1.2f, h.y * 2, 36);
                s.with(kBlue).put(at * move(spot(0, h.y, 0))).ring(1.0f, 0.05f, 40, 8);
                break;
            case Look::telescope:
                s.with(kGrey).put(at * move(spot(0, -h.y, 0))).tube(0.6f, 0.25f, 3, 20);
                s.with(kWhite).put(at * move(spot(0, 1.4f, 0.55f)) * turn_x(-0.75f)).tube(0.34f, 0.42f, 3.6f, 26);
                s.with(kFoil).put(at * move(spot(0, 1.4f, 0.55f)) * turn_x(-0.75f) * move(spot(0, 1.2f, 0))).tube(0.44f, 0.46f, 0.4f, 26);
                s.with(kDark).put(at * move(spot(0, 1.4f, 0.55f)) * turn_x(-0.75f) * move(spot(0, -0.3f, 0))).tube(0.14f, 0.2f, 0.32f, 18);
                break;
            case Look::chair:
                s.with(cloth).put(at * move(spot(0, -0.1f, 0))).box(spot(0.45f, 0.1f, 0.42f), 0.08f);
                s.put(at * move(spot(0, 0.6f, 0.4f)) * turn_x(0.12f)).box(spot(0.42f, 0.62f, 0.08f), 0.07f);
                s.with(kSteel).put(at * move(spot(0, -h.y, 0))).tube(0.35f, 0.08f, h.y - 0.1f, 16);
                break;
        }
    }
    // Vines up the garden's corners.
    for (const float x : {-9.7f, 9.7f})
        for (const float z : {-30.4f, -53.6f})
            for (int i = 0; i < 26; ++i) s.with({0.2f + 0.15f * r(i, 11), 0.5f + 0.2f * r(i, 12), 0.2f, 0, 0.8f}).put(move(spot(x + 0.3f * (r(i, 13) - 0.5f), -7 + static_cast<float>(i) * 0.5f, z + 0.5f * (r(i, 14) - 0.5f))) * turn_x(r(i, 15) * 3) * turn_y(r(i, 16) * 3)).ball(spot(0.34f, 0.08f, 0.22f), 8);
    // The court: a line round the middle and a hoop at either end.
    const auto& court = ::station::kRooms[::station::kCourt];
    for (const float side : {-1.0f, 1.0f}) {
        s.with(kStripe).put(move(spot(side * (court.half.x - 0.12f), court.middle.y, court.middle.z)) * turn_z(kPi / 2)).ring(::station::kGoalSize, 0.12f, 48, 10);
        s.with(side < 0 ? kRed : kBlue).put(s.at).ring(::station::kGoalSize - 0.3f, 0.04f, 48, 8);
        s.with(kStripe).put(move(spot(0, court.middle.y - court.half.y + 0.01f, court.middle.z + side * 5))).box(spot(0.08f, 0.012f, 2.6f), 0.004f);
    }
    // Lockers in the hangar.
    for (int i = 0; i < 4; ++i) {
        const float z = -8 + static_cast<float>(i) * 2.5f;
        s.with(i % 2 ? kGrey : kWhite).put(move(spot(-7.6f, -2.6f, z))).box(spot(0.4f, 1.7f, 1.1f), 0.08f);
        s.with(kBlue).put(move(spot(-7.18f, -1.6f, z))).box(spot(0.02f, 0.25f, 0.6f), 0.01f);
        s.with(kGrey).put(move(spot(7.75f, 1.6f, z))).box(spot(0.25f, 1, 1), 0.08f);
        s.with(kWarm).put(move(spot(7.48f, 1.6f, z))).box(spot(0.02f, 0.1f, 0.7f), 0.01f);
    }
}

}  // namespace

Shape build(Id id) {
    Shape s;
    switch (id) {
        // The astronaut is about 1.9 m tall and faces -z. Limbs hang down from their joint.
        case torso:
            s.with(kSuit).put(move(spot(0, 0.33f, 0))).ball(spot(0.27f, 0.36f, 0.2f), 24, 0.72f);
            s.put(move(spot(0, 0.02f, 0))).ball(spot(0.215f, 0.17f, 0.17f), 20, 0.8f);
            s.with(kSteel).put(move(spot(0, 0.12f, 0)) * scale(spot(1, 1, 0.8f))).ring(0.225f, 0.02f, 28, 8);
            s.put(move(spot(0, 0.64f, -0.01f))).ring(0.165f, 0.024f, 26, 8);
            // Life support on the back, controls on the chest.
            s.with(kWhite).put(move(spot(0, 0.4f, 0.28f))).box(spot(0.24f, 0.33f, 0.12f), 0.05f);
            s.with(kStripe).put(move(spot(0, 0.62f, 0.4f))).box(spot(0.2f, 0.045f, 0.012f), 0.008f);
            s.with(kGrey).put(move(spot(0, 0.18f, 0.4f))).box(spot(0.12f, 0.07f, 0.02f), 0.01f);
            for (const float x : {-0.13f, 0.13f}) s.with(kSteel).put(move(spot(x, 0.02f, 0.3f)) * turn_x(kPi)).tube(0.035f, 0.055f, 0.07f, 12);
            s.with(kWhite).put(move(spot(0, 0.36f, -0.215f))).box(spot(0.12f, 0.085f, 0.04f), 0.02f);
            s.with(kBlue).put(move(spot(-0.04f, 0.375f, -0.257f))).box(spot(0.045f, 0.03f, 0.003f), 0.002f);
            s.with(kRed).put(move(spot(0.06f, 0.375f, -0.257f))).box(spot(0.014f, 0.014f, 0.004f), 0.002f);
            for (const float x : {-1.0f, 1.0f}) {
                s.with(kGrey).put({}).beam(spot(x * 0.1f, 0.34f, -0.24f), spot(x * 0.24f, 0.26f, -0.1f), 0.016f);
                s.beam(spot(x * 0.24f, 0.26f, -0.1f), spot(x * 0.22f, 0.3f, 0.2f), 0.016f);
                s.with(kStripe).put(move(spot(x * 0.255f, 0.5f, 0)) * turn_z(x * -0.5f)).ball(spot(0.1f, 0.06f, 0.115f), 14);
            }
            break;
        case helmet:
            s.with(kSuit).put(move(spot(0, 0.17f, 0.012f))).ball(spot(0.185f, 0.2f, 0.195f), 28);
            s.with(kGold).put(move(spot(0, 0.17f, -0.045f))).ball(spot(0.158f, 0.142f, 0.172f), 28, 0.92f);
            s.with(kStripe).put(move(spot(0, 0.25f, 0.02f)) * scale(spot(1, 1, 1.05f)) * turn_z(kPi / 2) * move(spot(0, -0.02f, 0))).ring(0.115f, 0.02f, 24, 6);
            for (const float x : {-0.19f, 0.19f}) {
                s.with(kGrey).put(move(spot(x, 0.24f, -0.04f))).box(spot(0.025f, 0.03f, 0.05f), 0.01f);
                s.with({1, 0.95f, 0.85f, 0, 0.3f, 1}).put(move(spot(x, 0.24f, -0.093f))).box(spot(0.018f, 0.02f, 0.004f), 0.003f);
            }
            break;
        case upper_arm:
            s.with(kSuit).put(move(spot(0, -0.27f, 0))).capsule(0.082f, 0.24f);
            s.with(kStripe).put(move(spot(0, -0.17f, 0))).tube(0.088f, 0.088f, 0.05f, 18, false);
            break;
        case lower_arm:
            s.with(kSuit).put(move(spot(0, -0.2f, 0))).capsule(0.072f, 0.19f);
            s.with(kSteel).put(move(spot(0, -0.24f, 0))).ring(0.066f, 0.014f, 18, 6);
            s.with(kGrey).put(move(spot(0, -0.32f, -0.01f))).ball(spot(0.055f, 0.085f, 0.07f), 14, 0.8f);
            s.put(move(spot(0, -0.28f, -0.07f)) * turn_x(0.5f)).ball(spot(0.022f, 0.05f, 0.022f), 8);
            break;
        case thigh:
            s.with(kSuit).put(move(spot(0, -0.38f, 0))).capsule(0.105f, 0.34f);
            s.with(kStripe).put(move(spot(0, -0.24f, 0))).tube(0.112f, 0.112f, 0.045f, 18, false);
            break;
        case shin:
            s.with(kSuit).put(move(spot(0, -0.3f, 0))).capsule(0.09f, 0.28f);
            s.with(kGrey).put(move(spot(0, -0.36f, 0))).capsule(0.088f, 0.1f);
            s.put(move(spot(0, -0.435f, -0.045f))).ball(spot(0.085f, 0.06f, 0.165f), 16, 0.7f);
            s.with(kDark).put(move(spot(0, -0.475f, -0.045f))).box(spot(0.083f, 0.02f, 0.16f), 0.015f);
            break;

        case rover: rover_shape(s, false); break;
        case wheel: wheel_shape(s); break;
        case cargo:
        case pod:
            s.with(kWhite).put(move(spot(0, 0.15f, 0))).tube(0.5f, 0.5f, 0.8f, 6);
            s.with(kFoil).put(move(spot(0, 0.3f, 0))).tube(0.515f, 0.515f, 0.12f, 6, false);
            s.with(kStripe).put(move(spot(0, 0.72f, 0))).tube(0.515f, 0.515f, 0.1f, 6, false);
            s.with(kSteel).put(move(spot(0, 0.95f, 0))).tube(0.42f, 0.2f, 0.1f, 6);
            s.put({}).tube(0.36f, 0.5f, 0.15f, 6);
            s.with(kGlow).put(move(spot(0, 1.07f, 0))).ball(spot(0.07f, 0.07f, 0.07f), 10);
            if (id == cargo) break;
            legs(s, 3, 0.45f, 0.5f, 0.95f, 0.035f);
            break;

        case rock1: s.with(kRock).stone(11, 3, 0.42f); break;
        case rock2: s.with(kRock).stone(23, 3, 0.55f); break;
        case rock3: s.with(kRock).stone(37, 3, 0.36f); break;
        case pebble: s.with(kRock).stone(41, 1, 0.4f); break;

        case ring:
            s.with(kGlow).put({}).ring(1, 0.025f, 64, 6);
            s.put({}).ring(0.8f, 0.01f, 64, 6);
            break;
        case sample:
            for (int i = 0; i < 6; ++i) {
                const float a = static_cast<float>(i) * 1.1f, lean = i ? 0.55f : 0;
                s.with({1, 1, 1, 0.1f, 0.12f, 0.35f, true}).put(move(spot(0.1f * std::cos(a), -0.05f, 0.1f * std::sin(a))) * turn_y(-a) * turn_z(-lean)).tube(0.055f, 0.075f, 0.2f + 0.03f * static_cast<float>(i % 3), 6);
                s.put(s.at * move(spot(0, 0.2f + 0.03f * static_cast<float>(i % 3), 0))).tube(0.075f, 0.0f, 0.12f, 6);
            }
            s.with(kRock).put(move(spot(0, -0.02f, 0)) * scale(spot(0.26f, 0.14f, 0.24f))).stone(5, 2, 0.4f);
            break;
        case mast: mast_shape(s); break;
        case sensor:
            legs(s, 3, 0.5f, 1.3f, 1.5f, 0.05f);
            s.with(kWhite).put(move(spot(0, 1.2f, 0))).tube(0.55f, 0.45f, 0.7f, 20);
            s.with(kGlow).put(move(spot(0, 1.6f, 0))).tube(0.515f, 0.505f, 0.08f, 20, false);
            s.with(kSteel).put({}).beam(spot(0, 1.9f, 0), spot(0, 3.2f, 0), 0.06f);
            s.with(kWhite).put(move(spot(0, 3.2f, 0)) * turn_x(-0.6f)).dish(1.5f, 0.42f);
            s.with(kSteel).put(move(spot(0, 3.2f, 0)) * turn_x(-0.6f)).beam(spot(0, 0, 0), spot(0, 0.95f, 0), 0.03f);
            break;

        case hab: hab_shape(s); break;
        case airlock:
            s.with(kWhite).put(move(spot(0, 1.6f, 0)) * turn_x(kPi / 2)).tube(1.15f, 1.15f, 8, 26);
            for (int i = 0; i < 5; ++i) s.with(kSteel).put(move(spot(0, 1.6f, static_cast<float>(i) * 2)) * turn_x(kPi / 2)).ring(1.15f, 0.07f, 26, 6);
            s.with(kGrey).put(move(spot(0, 0.25f, 4))).box(spot(0.7f, 0.25f, 3.4f), 0.05f);
            break;
        case solar:
            s.with(kSteel).put({}).beam(spot(0, 0, 0), spot(0, 2.4f, 0), 0.09f);
            s.with(kGrey).put({}).tube(0.55f, 0.4f, 0.2f, 16);
            // Turned to where the sun stands at noon.
            solar_wing(s, move(spot(0, 2.6f, 0)) * turn_y(-1.98f) * turn_z(-0.9f), 5, 9, 0.6f);
            break;
        case greenhouse: greenhouse_shape(s); break;
        case tower:
            for (const float x : {-1.0f, 1.0f})
                for (const float z : {-1.0f, 1.0f}) s.with(kSteel).put({}).beam(spot(x * 1.3f, 0, z * 1.3f), spot(x * 0.4f, 17, z * 0.4f), 0.08f);
            for (int k = 0; k < 8; ++k) {
                const float y = static_cast<float>(k) * 2.1f, r = mix(1.3f, 0.4f, y / 17), q = mix(1.3f, 0.4f, (y + 2.1f) / 17);
                for (int i = 0; i < 4; ++i) {
                    s.put(turn_y(static_cast<float>(i) * kPi / 2)).beam(spot(-r, y, r), spot(q, y + 2.1f, q), 0.035f, 6);
                    s.beam(spot(-q, y + 2.1f, q), spot(q, y + 2.1f, q), 0.035f, 6);
                }
            }
            s.with(kWhite).put(move(spot(0, 17.4f, 0)) * turn_x(-0.8f)).dish(2.6f, 0.75f, 36);
            s.with(kSteel).put(move(spot(0, 17.4f, 0)) * turn_x(-0.8f)).beam(spot(0, 0, 0), spot(0, 1.7f, 0), 0.05f);
            s.with(kRed).put(move(spot(0, 17.2f, 0))).ball(spot(0.22f, 0.22f, 0.22f), 12);
            break;
        case tank:
            for (const float x : {-1.7f, 1.7f}) {
                s.with(kWhite).put(move(spot(x, 2.3f, 0))).ball(spot(1.45f, 1.45f, 1.45f), 28);
                s.with(kStripe).put(move(spot(x, 2.3f, 0))).ring(1.45f, 0.05f, 36, 6);
                for (int i = 0; i < 4; ++i) {
                    const float a = static_cast<float>(i) * kPi / 2 + kPi / 4;
                    s.with(kSteel).put({}).beam(spot(x + 1.2f * std::cos(a), 0, 1.2f * std::sin(a)), spot(x + 1.05f * std::cos(a), 2.0f, 1.05f * std::sin(a)), 0.06f);
                }
            }
            s.with(kGrey).put({}).beam(spot(-1.7f, 0.9f, 0), spot(1.7f, 0.9f, 0), 0.1f);
            break;
        case pad:
            s.with(kGrey).put({}).tube(9.2f, 9, 0.12f, 48);
            s.with({0.28f, 0.29f, 0.32f, 0, 0.8f}).put(move(spot(0, 0.12f, 0))).tube(8.6f, 8.6f, 0.02f, 48);
            s.with(kWarm).put(move(spot(0, 0.15f, 0))).ring(8.0f, 0.03f, 64, 6);
            s.put(move(spot(0, 0.15f, 0))).ring(3.0f, 0.02f, 48, 6);
            for (int i = 0; i < 12; ++i) {
                const float a = static_cast<float>(i) * kPi / 6;
                s.with(kBlue).put(move(spot(8.9f * std::cos(a), 0.2f, 8.9f * std::sin(a)))).ball(spot(0.09f, 0.09f, 0.09f), 8);
            }
            break;
        case garage:
            for (int k = 0; k <= 5; ++k)
                for (int n = 0; n < 12; ++n) {
                    const auto on = [&](int i) { const float a = static_cast<float>(i) * kPi / 12; return spot(4 * std::cos(a), 3.4f * std::sin(a), static_cast<float>(k) * 1.6f - 4); };
                    s.with(kSteel).put({}).beam(on(n), on(n + 1), 0.09f, 6);
                    if (k == 5) continue;
                    const Vec3 a = on(n), b = on(n + 1), c = (a + b) * 0.5f;
                    s.with(n % 4 == 1 ? kStripe : kWhite).put(move(c + spot(0, 0, 0.8f)) * turn_z(std::atan2(b.y - a.y, b.x - a.x))).box(spot(length(b - a) / 2, 0.03f, 0.78f), 0.01f);
                }
            break;
        case observatory:
            s.with(kWhite).put({}).tube(2.6f, 2.5f, 2.6f, 32);
            s.with(kSteel).put(move(spot(0, 2.6f, 0))).ring(2.55f, 0.1f, 40, 6);
            s.with(kWhite).put(move(spot(0, 2.6f, 0))).ball(spot(2.5f, 2.5f, 2.5f), 32);
            s.with(kDark).put(move(spot(0, 2.6f, 0)) * turn_x(-0.75f)).box(spot(0.5f, 2.54f, 0.9f), 0.05f);
            s.with(kSteel).put(move(spot(0, 2.8f, 0)) * turn_x(-0.75f)).tube(0.42f, 0.46f, 3.1f, 20);
            s.with(kCell).put(move(spot(0, 2.8f, 0)) * turn_x(-0.75f) * move(spot(0, 3.1f, 0))).tube(0.4f, 0.4f, 0.02f, 20);
            porthole(s, turn_y(2.4f) * move(spot(0, 1.4f, 2.56f)), 0.35f);
            break;
        case lamp_post:
            s.with(kSteel).put({}).beam(spot(0, 0, 0), spot(0, 2.6f, 0), 0.04f);
            s.with(kGrey).put({}).tube(0.2f, 0.12f, 0.12f, 12);
            s.with(kWarm).put(move(spot(0, 2.65f, 0))).ball(spot(0.13f, 0.09f, 0.13f), 14);
            break;

        case flag: flag_shape(s); break;
        case laser: {  // forward is -z, the grip at the origin, and one aims along y = 0.1
            s.with(kDark).put(move(spot(0, 0, 0.012f)) * turn_x(0.28f)).box(spot(0.016f, 0.05f, 0.021f), 0.008f);
            s.with(kWhite).put(move(spot(0, 0.052f, -0.07f))).box(spot(0.026f, 0.026f, 0.145f), 0.009f);
            s.with(kDark).put(move(spot(0, 0.05f, 0.1f))).box(spot(0.017f, 0.018f, 0.04f), 0.007f);
            s.put(move(spot(0, 0.022f, -0.16f))).box(spot(0.019f, 0.012f, 0.06f), 0.006f);
            s.with(kStripe).put(move(spot(0, 0.052f, -0.03f))).box(spot(0.0272f, 0.009f, 0.07f), 0.003f);
            for (int i = 0; i < 5; ++i) s.with(kFoil).put(move(spot(0, 0.053f, -0.225f - 0.021f * static_cast<float>(i))) * turn_x(kPi / 2)).ring(0.0205f, 0.0048f, 22, 8);
            s.with(kSteel).put(move(spot(0, 0.053f, -0.2f)) * turn_x(-kPi / 2)).tube(0.0165f, 0.0135f, 0.16f, 20);
            s.put(move(spot(0, 0.053f, -0.358f)) * turn_x(-kPi / 2)).tube(0.0185f, 0.0165f, 0.022f, 20);
            s.with(kGlow).put(move(spot(0, 0.053f, -0.3805f)) * turn_x(-kPi / 2)).tube(0.0115f, 0.0115f, 0.001f, 16);
            for (const float x : {-0.0268f, 0.0268f}) s.put(move(spot(x, 0.062f, -0.15f))).box(spot(0.0012f, 0.0028f, 0.045f), 0.0008f);
            // The sight: a ring to look through.
            s.with(kDark).put(move(spot(0, 0.08f, -0.06f))).box(spot(0.009f, 0.005f, 0.05f), 0.003f);
            s.put(move(spot(0, 0.1f, -0.06f)) * turn_x(kPi / 2)).ring(0.0185f, 0.0026f, 32, 8);
            s.with(kSteel).put(move(spot(0, 0.0805f, -0.06f))).box(spot(0.005f, 0.0035f, 0.008f), 0.001f);
            break;
        }
        case sleeve:  // a fist at the origin, closed around something upright, and the arm behind it along +z
            s.with(kGrey).put(move(spot(0, 0, 0.034f))).ball(spot(0.037f, 0.043f, 0.044f), 22, 0.75f);
            for (int i = 0; i < 4; ++i) {
                const float y = 0.029f - 0.019f * static_cast<float>(i);
                s.put({}).with(kGrey).beam(spot(0.029f, y, 0.024f), spot(0.03f, y, -0.008f), 0.0102f, 12);
                s.beam(spot(0.03f, y, -0.008f), spot(0.004f, y, -0.028f), 0.0098f, 12);
                for (const Vec3 joint : {spot(0.03f, y, -0.008f), spot(0.029f, y, 0.022f)}) s.put(move(joint)).ball(spot(0.0112f, 0.0104f, 0.0112f), 12);
                s.with(kDark).put(move(spot(0.004f, y, -0.028f))).ball(spot(0.0105f, 0.0098f, 0.0098f), 12);
            }
            s.put({}).with(kGrey).beam(spot(-0.027f, 0.018f, 0.03f), spot(-0.026f, 0.036f, -0.004f), 0.012f, 12);
            s.with(kDark).put(move(spot(-0.024f, 0.037f, -0.008f))).ball(spot(0.012f, 0.0115f, 0.014f), 12);
            s.with(kSteel).put(move(spot(0, 0, 0.078f)) * turn_x(kPi / 2)).tube(0.041f, 0.041f, 0.016f, 28);
            s.put(move(spot(0, 0, 0.098f)) * turn_x(kPi / 2)).ring(0.043f, 0.0055f, 28, 8);
            s.with(kSuit);
            for (int i = 0; i < 6; ++i) s.put(move(spot(0, 0, 0.125f + 0.047f * static_cast<float>(i)))).ball(spot(0.05f + 0.003f * static_cast<float>(i), 0.05f + 0.003f * static_cast<float>(i), 0.037f), 26, 0.8f);
            s.put(move(spot(0, 0, 0.11f)) * turn_x(kPi / 2)).tube(0.047f, 0.064f, 0.5f, 26);
            s.with(kStripe).put(move(spot(0, 0, 0.29f)) * turn_x(kPi / 2)).tube(0.0655f, 0.067f, 0.04f, 26, false);
            break;
        case wrist_computer:  // its screen faces +z
            s.with(kDark).put(move(spot(0, 0, -0.012f))).box(spot(0.094f, 0.061f, 0.012f), 0.008f);
            s.with(kWhite).put(move(spot(0, 0.063f, -0.01f))).box(spot(0.09f, 0.006f, 0.013f), 0.004f);
            s.put(move(spot(0, -0.063f, -0.01f))).box(spot(0.09f, 0.006f, 0.013f), 0.004f);
            s.with(kStripe).put(move(spot(0.099f, 0, -0.01f))).box(spot(0.006f, 0.04f, 0.011f), 0.003f);
            for (const float y : {-0.022f, 0.0f, 0.022f}) s.with(kSteel).put(move(spot(0.1f, y, 0.001f)) * turn_x(kPi / 2)).tube(0.0045f, 0.004f, 0.005f, 14);
            break;
        case gun:  // held at the origin, pointing down along -y like the arm
            s.with(kDark).put(move(spot(0, -0.16f, 0))).box(spot(0.045f, 0.2f, 0.07f), 0.02f);
            s.with(kSteel).put(move(spot(0, -0.62f, -0.01f))).tube(0.026f, 0.034f, 0.32f, 12);
            s.with(kStripe).put(move(spot(0, -0.22f, -0.075f))).box(spot(0.028f, 0.11f, 0.012f), 0.006f);
            s.with(kGlow).put(move(spot(0, -0.63f, -0.01f))).ring(0.03f, 0.012f, 14, 6);
            break;
        case bolt: s.with({1, 1, 1, 0, 1, 1, true}).put({}).tube(1, 1, 1, 6); break;
        case stalker: stalker_shape(s); break;
        case stalker_leg:  // out along x
            s.with(kShell).put(turn_z(-kPi / 2)).tube(0.075f, 0.05f, 0.62f, 9);
            s.with(kSkin).put(move(spot(0.62f, 0, 0))).ball(spot(0.07f, 0.07f, 0.07f), 10);
            break;
        case stalker_shin: s.with(kShell).put(turn_z(-kPi / 2)).tube(0.055f, 0.008f, 1.14f, 8); break;
        case mite: mite_shape(s); break;
        case nest: nest_shape(s); break;
        case generator:
            s.with(kGrey).put(move(spot(0, 0.1f, 0))).box(spot(0.75f, 0.1f, 0.55f), 0.04f);
            s.with(kFoil).put(move(spot(0, 0.65f, 0))).box(spot(0.62f, 0.5f, 0.42f), 0.08f);
            s.with(kSteel).put(move(spot(-0.9f, 0.95f, 0)) * turn_z(-kPi / 2)).tube(0.3f, 0.3f, 1.8f, 18);
            s.with(kGlow).put(move(spot(0, 0.72f, 0.43f))).box(spot(0.4f, 0.12f, 0.012f), 0.006f);
            for (const float x : {-0.7f, 0.7f}) s.put(move(spot(x, 0.95f, 0)) * turn_z(kPi / 2)).ring(0.31f, 0.03f, 20, 6);
            break;
        case drill:
            legs(s, 4, 0.8f, 2.6f, 2.1f, 0.07f);
            s.with(kWhite).put(move(spot(0, 2.2f, 0))).tube(0.85f, 0.7f, 1.1f, 20);
            s.with(kStripe).put(move(spot(0, 2.6f, 0))).tube(0.86f, 0.82f, 0.22f, 20, false);
            s.with(kSteel).put({}).beam(spot(0, -0.3f, 0), spot(0, 5.4f, 0), 0.13f, 12);
            for (int i = 0; i < 26; ++i) s.put(turn_y(static_cast<float>(i) * 0.7f) * move(spot(0.16f, 0.1f + static_cast<float>(i) * 0.08f, 0)) * turn_x(0.5f)).box(spot(0.13f, 0.02f, 0.07f), 0.008f);
            s.with(kGlow).put(move(spot(0, 5.5f, 0))).ball(spot(0.14f, 0.14f, 0.14f), 12);
            s.with(kDark).put(move(spot(0, 1.15f, 1)) * turn_x(-0.4f)).box(spot(0.35f, 0.24f, 0.06f), 0.03f);
            s.with(kGlow).put(move(spot(0, 1.16f, 1.065f)) * turn_x(-0.4f)).box(spot(0.28f, 0.17f, 0.01f), 0.006f);
            break;
        case terminal:
            s.with(kGrey).put({}).tube(0.55f, 0.4f, 0.15f, 18);
            s.with(kSteel).put(move(spot(0, 0.65f, 0))).box(spot(0.16f, 0.6f, 0.13f), 0.04f);
            for (const float side : {0.0f, kPi}) {
                s.with(kDark).put(turn_y(side) * move(spot(0, 1.45f, 0.1f)) * turn_x(-0.3f)).box(spot(0.6f, 0.38f, 0.06f), 0.03f);
                s.with(kBlue).put(turn_y(side) * move(spot(0, 1.45f, 0.17f)) * turn_x(-0.3f)).box(spot(0.53f, 0.31f, 0.01f), 0.006f);
            }
            s.with(kSteel).put({}).beam(spot(0, 1.7f, 0), spot(0, 3, 0), 0.02f);
            s.with(kGlow).put(move(spot(0, 3.05f, 0))).ball(spot(0.07f, 0.07f, 0.07f), 10);
            break;
        case pylon:
            s.with(kGrey).put({}).tube(0.6f, 0.45f, 0.2f, 6);
            s.with(kDark).put(move(spot(0, 0.2f, 0))).tube(0.32f, 0.2f, 2.6f, 6);
            for (int i = 0; i < 5; ++i) s.with(kGlow).put(move(spot(0, 0.7f + 0.42f * static_cast<float>(i), 0))).ring(0.3f - 0.016f * static_cast<float>(i), 0.045f, 24, 6);
            s.put(move(spot(0, 3, 0))).ball(spot(0.24f, 0.3f, 0.24f), 16);
            break;
        case cell:
            s.with(kSteel).put({}).tube(0.2f, 0.2f, 0.07f, 16);
            s.with(kGlow).put(move(spot(0, 0.07f, 0))).tube(0.16f, 0.16f, 0.4f, 16);
            s.with(kSteel).put(move(spot(0, 0.47f, 0))).tube(0.2f, 0.17f, 0.08f, 16);
            s.put(move(spot(0, 0.57f, 0)) * turn_x(kPi / 2)).ring(0.09f, 0.018f, 16, 6);
            break;
        case reactor:
            s.with(kGrey).put({}).tube(2.3f, 2.1f, 0.3f, 32);
            s.with(kWhite).put(move(spot(0, 0.3f, 0))).tube(1.2f, 0.95f, 1.2f, 28);
            s.with(kGlow).put(move(spot(0, 1.5f, 0))).tube(0.55f, 0.55f, 1.7f, 24);
            s.with(kWhite).put(move(spot(0, 3.2f, 0))).tube(0.95f, 0.7f, 0.5f, 28);
            for (int i = 0; i < 4; ++i) {
                const float a = static_cast<float>(i) * kPi / 2 + kPi / 4;
                s.with(kSteel).put({}).beam(spot(1.6f * std::cos(a), 0.3f, 1.6f * std::sin(a)), spot(0.8f * std::cos(a), 3.3f, 0.8f * std::sin(a)), 0.07f);
            }
            for (const float y : {1.9f, 2.35f, 2.8f}) s.put(move(spot(0, y, 0))).ring(0.62f, 0.05f, 28, 6);
            break;
        case breaker:
            s.with(kWhite).put({}).box(spot(0.7f, 0.8f, 0.3f), 0.08f);
            s.with(kDark).put(move(spot(0, 0.1f, 0.3f))).box(spot(0.5f, 0.45f, 0.03f), 0.02f);
            s.with(kGlow).put(move(spot(0, 0.32f, 0.34f))).box(spot(0.36f, 0.1f, 0.012f), 0.006f);
            s.with(kRed).put(move(spot(0, -0.1f, 0.38f)) * turn_x(0.6f)).box(spot(0.07f, 0.24f, 0.05f), 0.02f);
            s.with(kGlow).put(move(spot(0, 0.95f, 0))).ball(spot(0.14f, 0.14f, 0.14f), 12);
            break;
        case crate:
            s.with(kFoil).put({}).box(spot(0.55f, 0.45f, 0.45f), 0.06f);
            for (const float x : {-0.34f, 0.34f}) s.with(kSteel).put(move(spot(x, 0, 0))).box(spot(0.05f, 0.48f, 0.48f), 0.02f);
            s.with(kGlow).put({}).box(spot(0.57f, 0.07f, 0.2f), 0.02f);
            break;
        case rocket: rocket_shape(s); break;
        case station: station_shape(s); break;
        case station_ring:  // turns about z
            s.with(kWhite).put(turn_x(kPi / 2)).ring(20, 1.7f, 72, 16);
            s.with(kStripe).put(turn_x(kPi / 2)).ring(21.35f, 0.45f, 72, 8);
            for (int i = 0; i < 24; ++i) porthole(s, turn_z(static_cast<float>(i) * kPi / 12) * move(spot(0, 20, 1.68f)), 0.5f);
            for (int i = 0; i < 4; ++i) s.with(kWhite).put(turn_z(static_cast<float>(i) * kPi / 2) * move(spot(0, 3.7f, 0))).tube(0.6f, 0.6f, 15.2f, 16);
            s.put(turn_x(kPi / 2)).ring(3.8f, 0.42f, 44, 10);
            break;
        case station_inside: station_inside_shape(s); break;
        case station_lights: station_lights_shape(s); break;
        case globe: s.with({1, 1, 1, 0, 0.12f, 0.3f, true}).put({}).ball(spot(1, 1, 1), 32); break;
        case moon_ball: {
            const Paint rim{0.75f, 0.9f, 1, 0, 0.8f, 0.42f, true}, floor{0.3f, 0.42f, 0.6f, 0, 0.9f, 0.12f, true};
            s.with({0.5f, 0.66f, 0.85f, 0, 0.9f, 0.16f, true}).put({}).ball(spot(1, 1, 1), 48);
            for (int i = 0; i < 34; ++i) {  // craters, spread evenly; a few are the dark seas
                const float up = 1 - 2 * (static_cast<float>(i) + 0.5f) / 34, a = static_cast<float>(i) * 2.4f;
                const bool sea = i % 7 == 3;
                const float size = sea ? 0.3f : 0.06f + 0.13f * world::unit(world::hash(i, 5, 17));
                const Mat4 at = turn_y(a) * turn_z(std::acos(up)) * move(spot(0, std::sqrt(1 - size * size), 0));
                s.with(floor).put(at).ball(spot(size, 0.012f + size * size * 0.55f, size), 18);
                if (!sea) s.with(rim).put(at).ring(size, 0.013f, 22, 6);
            }
            break;
        }
        case court_ball:
            s.with(kSuit).put({}).ball(spot(1, 1, 1), 30);
            s.with(kStripe);
            for (const auto& turned : {Mat4{}, turn_x(kPi / 2), turn_z(kPi / 2)}) s.put(turned).ring(0.985f, 0.045f, 40, 8);
            break;
        case station_hoop: s.with(kGlow).put({}).ring(1.6f, 0.2f, 36, 6); break;
        case plant:
            for (int i = 0; i < 11; ++i) {
                const float a = static_cast<float>(i) * 2.4f, lean = 0.5f + 0.06f * static_cast<float>(i);
                s.with({0.25f + 0.012f * static_cast<float>(i), 0.62f, 0.24f, 0, 0.75f}).put(turn_y(a) * turn_z(-lean) * move(spot(0, 0.36f, 0))).ball(spot(0.035f, 0.36f, 0.13f), 10);
            }
            break;
        case berries:
            for (int i = 0; i < 5; ++i) {
                const float a = static_cast<float>(i) * 2 * kPi / 5;
                const Mat4 at = move(spot(0.3f * std::cos(a), 0.05f * static_cast<float>(i % 2), 0.3f * std::sin(a)));
                s.with({0.95f, 0.12f, 0.14f, 0, 0.35f, 0.04f}).put(at * turn_x(kPi)).tube(0.12f, 0.03f, 0.2f, 14);
                s.put(at).ball(spot(0.12f, 0.06f, 0.12f), 12);
                s.with({0.35f, 0.7f, 0.25f, 0, 0.7f}).put(at * move(spot(0, 0.06f, 0))).tube(0.09f, 0.01f, 0.05f, 5);
            }
            break;
        case bell: s.with({1, 1, 1, 0.3f, 0.2f, 0.25f, true}).put(move(spot(0, -0.75f, 0))).tube(0.11f, 0.11f, 1.5f, 18); break;

        case cavern: s.rock_faces(); break;
        case lift:
            s.with(kGrey).put({}).tube(2.3f, 2.2f, 0.12f, 32);
            s.with(kDark).put(move(spot(0, 0.12f, 0))).tube(1.9f, 1.9f, 0.02f, 32);
            for (int i = 0; i < 4; ++i) {
                const float a = kPi / 4 + static_cast<float>(i) * kPi / 2, x = 2 * std::cos(a), z = 2 * std::sin(a);
                s.with(kSteel).put({}).beam(spot(x, 0, z), spot(x, 3.4f, z), 0.07f);
                s.with(kGlow).put(move(spot(x, 1.4f, z))).tube(0.1f, 0.1f, 0.5f, 10);
            }
            s.with(kSteel).put(move(spot(0, 3.4f, 0))).ring(2, 0.09f, 32, 6);
            s.with(kGrey).put(move(spot(0, 3.4f, 0))).tube(2.1f, 0.7f, 0.5f, 24);
            s.with(kWarm).put(move(spot(0, 3.34f, 0))).tube(0.7f, 0.7f, 0.05f, 24);
            break;
        case post:
            s.with(kGrey).put({}).tube(0.38f, 0.22f, 0.3f, 14);
            s.with(kSteel).put({}).beam(spot(0, 0, 0), spot(0, 2.4f, 0), 0.05f);
            s.with(kDark).put(move(spot(0, 1.25f, 0.1f))).box(spot(0.16f, 0.2f, 0.08f), 0.02f);
            s.with(kGlow).put(move(spot(0, 1.28f, 0.19f))).box(spot(0.1f, 0.06f, 0.01f), 0.005f);
            s.with(kGlow).put(move(spot(0, 2.5f, 0))).ball(spot(0.17f, 0.17f, 0.17f), 14);
            s.with(kSteel).put({}).beam(spot(0, 2.4f, 0), spot(0.35f, 3.1f, 0), 0.015f, 6);
            break;
        case slab:  // across the way, which goes along z
            s.with(kGrey).put(move(spot(0, 3.5f, 0))).box(spot(7.5f, 4.4f, 0.3f), 0.08f);
            for (const float side : {-1.0f, 1.0f}) {
                s.with(kDark).put(move(spot(0, 1.6f, side * 0.31f))).box(spot(2.6f, 1.3f, 0.03f), 0.02f);
                s.with(kGlow).put(move(spot(0, 3.2f, side * 0.33f))).box(spot(1.6f, 0.07f, 0.03f), 0.02f);
            }
            break;
        case lander: lander_shape(s); break;
        case probe:
            s.with(kFoil).put(move(spot(0, 0.5f, 0)) * turn_z(0.6f) * turn_x(0.3f)).box(spot(0.8f, 0.7f, 0.8f), 0.08f);
            solar_wing(s, move(spot(2.6f, 0.35f, 0.5f)) * turn_z(0.2f) * turn_y(0.4f), 5, 3, 0.55f);
            solar_wing(s, move(spot(-3.4f, 0.14f, -1.6f)) * turn_z(-0.06f) * turn_y(1.1f), 5, 3, 0.55f);
            s.with(kWhite).put(move(spot(1.2f, 0.4f, 3.4f)) * turn_x(2.3f)).dish(1.1f, 0.35f);
            for (int i = 0; i < 26; ++i) {
                const auto r = [&](int k) { return world::unit(world::hash(i, k, 9)); };
                const float a = r(1) * 6.28f, d = 2 + 9 * r(2) * r(2);
                s.with(i % 3 ? kSteel : kFoil).put(move(spot(d * std::cos(a), 0.08f, d * std::sin(a))) * turn_y(r(3) * 6) * turn_x(r(4))).box(spot(0.1f + 0.2f * r(5), 0.015f, 0.08f + 0.15f * r(6)), 0.005f);
            }
            break;
        case monolith: s.with({0.05f, 0.05f, 0.06f, 0.3f, 0.12f}).put(move(spot(0, 4.3f, 0))).box(spot(2.0f, 4.5f, 0.5f), 0.01f); break;
        case crystals:
            for (int i = 0; i < 40; ++i) {
                const auto r = [&](int k) { return world::unit(world::hash(i, k, 15)); };
                const float a = r(1) * 6.28f, d = 9 * std::sqrt(r(2)), tall = (1 - d / 12) * (1.2f + 4.5f * r(3)), wide = 0.12f + tall * 0.085f;
                s.with({0.35f + 0.3f * r(6), 0.85f, 1, 0.1f, 0.08f, 0.16f + 0.2f * r(7)}).put(move(spot(d * std::cos(a), -0.3f, d * std::sin(a))) * turn_y(-a) * turn_z(-0.5f * r(4) * d / 9) * turn_x((r(5) - 0.5f) * 0.4f));
                s.tube(wide * 0.8f, wide, tall, 6);
                s.put(s.at * move(spot(0, tall, 0))).tube(wide, 0, wide * 2.2f, 6);
            }
            break;
        case wreck: rover_shape(s, true); break;
        case old_dish:
            legs(s, 6, 1.8f, 5, 4.4f, 0.13f);
            s.with(kGrey).put(move(spot(0, 4.6f, 0))).tube(1.9f, 1.5f, 1.3f, 24);
            s.with({0.7f, 0.69f, 0.66f, 0.1f, 0.7f}).put(move(spot(0, 6.4f, 0)) * turn_x(-1.05f)).dish(8, 2.3f, 48);
            for (int i = 0; i < 3; ++i) {
                const float a = static_cast<float>(i) * 2 * kPi / 3;
                s.with(kSteel).put(move(spot(0, 6.4f, 0)) * turn_x(-1.05f)).beam(spot(6 * std::cos(a), 1.3f, 6 * std::sin(a)), spot(0, 5.5f, 0), 0.07f);
            }
            s.with(kGrey).put(move(spot(0, 6.4f, 0)) * turn_x(-1.05f) * move(spot(0, 5.3f, 0))).tube(0.4f, 0.3f, 0.6f, 14);
            break;
        case arch:
            for (int i = 0; i <= 14; ++i) {
                const float a = static_cast<float>(i) * kPi / 14, r = world::unit(world::hash(i, 0, 21));
                const float w = 2.3f - 0.9f * std::sin(a) + 0.7f * r;
                s.with(kRock).put(move(spot(8.5f * std::cos(a), 9 * std::sin(a) - 0.8f, (r - 0.5f) * 1.2f)) * turn_z(a) * scale(spot(w, w * 1.15f, w * 1.1f))).stone(200 + static_cast<unsigned>(i), 3, 0.4f);
            }
            break;
        case columns:
            for (int i = -6; i <= 6; ++i)
                for (int j = -6; j <= 6; ++j) {
                    const float x = (static_cast<float>(i) + 0.5f * static_cast<float>(j & 1)) * 1.74f, z = static_cast<float>(j) * 1.5f, r = world::unit(world::hash(i, j, 31));
                    const float d = std::hypot(x, z);
                    if (d > 10.5f) continue;
                    s.with(kRock).put(move(spot(x, -1, z)) * turn_y(kPi / 6)).tube(0.98f, 0.96f, 1.2f + (1 - d / 12) * (4 + 5 * r), 6);
                }
            break;
        case mirror:
            for (int i = 0; i < 22; ++i) {
                const auto r = [&](int k) { return world::unit(world::hash(i, k, 41)); };
                const float a = static_cast<float>(i) * 2.4f, d = 3.2f * std::sqrt(static_cast<float>(i) + 1);
                s.with(kDark).put({}).beam(spot(d * std::cos(a), -0.3f, d * std::sin(a)), spot(d * std::cos(a), 1.2f, d * std::sin(a)), 0.05f);
                s.with({0.95f, 0.96f, 1, 1, 0.03f}).put(move(spot(d * std::cos(a), 1.7f, d * std::sin(a))) * turn_y(r(1) * 6.28f) * turn_x(0.25f + 0.5f * r(2))).box(spot(0.85f, 0.85f, 0.04f), 0.02f);
            }
            break;
        case buried:
            s.with(kWhite).put(move(spot(0, -1.1f, 0)) * turn_z(0.13f)).ball(spot(5, 3, 5), 36);
            s.with(kSteel).put(move(spot(0, 0.2f, 0)) * turn_z(0.13f)).ring(4.75f, 0.09f, 40, 6);
            s.with(kWhite).put(move(spot(0, 0.5f, 3.6f)) * turn_x(kPi / 2 + 0.12f)).tube(1.2f, 1.2f, 2.8f, 24);
            s.with(kDark).put(move(spot(0, 0.18f, 6.38f)) * turn_x(0.12f)).box(spot(0.6f, 0.85f, 0.05f), 0.04f);
            s.with(kWarm).put(move(spot(0, 0.6f, 6.45f)) * turn_x(0.12f)).box(spot(0.2f, 0.12f, 0.01f), 0.01f);
            for (int i = 0; i < 9; ++i) {
                const float a = static_cast<float>(i) * 0.7f + 2.2f, r = world::unit(world::hash(i, 0, 51));
                s.with(kRock).put(move(spot(5.2f * std::cos(a), -0.2f, 5.2f * std::sin(a))) * scale(spot(1.2f + r, 0.8f + 0.7f * r, 1.2f + r))).stone(300 + static_cast<unsigned>(i), 2, 0.4f);
            }
            break;
        case lookout:
            legs(s, 6, 2.2f, 1.6f, 2.6f, 0.08f);
            s.with(kGrey).put(move(spot(0, 1.6f, 0))).tube(3.4f, 3.4f, 0.15f, 36);
            for (int i = 0; i < 24; ++i) {
                const float a = static_cast<float>(i) * kPi / 12, b = a + kPi / 12;
                if (i == 5 || i == 6) continue;
                s.with(kSteel).put({}).beam(spot(3.2f * std::cos(a), 1.7f, 3.2f * std::sin(a)), spot(3.2f * std::cos(a), 2.7f, 3.2f * std::sin(a)), 0.03f, 6);
                s.beam(spot(3.2f * std::cos(a), 2.7f, 3.2f * std::sin(a)), spot(3.2f * std::cos(b), 2.7f, 3.2f * std::sin(b)), 0.03f, 6);
            }
            s.beam(spot(0, 1.7f, 0), spot(0, 2.9f, 0), 0.06f);
            s.with(kFoil).put(move(spot(0, 3, 0.35f)) * turn_x(-1.3f)).tube(0.13f, 0.17f, 0.9f, 16);
            s.with(kWarm).put({});
            for (int i = 0; i < 6; ++i) s.put(move(spot(3.2f * std::cos(static_cast<float>(i) * kPi / 3), 2.8f, 3.2f * std::sin(static_cast<float>(i) * kPi / 3)))).ball(spot(0.07f, 0.07f, 0.07f), 8);
            break;
        case giant: s.with(kRock).put(move(spot(0, 6, 0)) * scale(spot(12, 13, 10))).stone(77, 5, 0.42f); break;
        case shelter:  // open all round, and lit from the roof
            s.with(kGrey).put(move(spot(0, -1.6f, 0))).tube(5.3f, 4.8f, 1.7f, 40);
            s.with({0.3f, 0.31f, 0.34f, 0, 0.8f}).put(move(spot(0, 0.1f, 0))).tube(4.5f, 4.5f, 0.02f, 40);
            for (int i = 0; i < 6; ++i) {
                const float a = -kPi / 2 + kPi / 6 + static_cast<float>(i) * kPi / 3;
                const auto on = [&](int k) { const float b = static_cast<float>(k) * kPi / 16; return spot(4.7f * std::cos(b) * std::cos(a), 0.1f + 4.0f * std::sin(b), 4.7f * std::cos(b) * std::sin(a)); };
                for (int k = 0; k < 8; ++k) s.with(kSteel).put({}).beam(on(k), on(k + 1), 0.1f, 8);
                s.with(kGrey).put(move(spot(4.7f * std::cos(a), 0, 4.7f * std::sin(a)))).tube(0.35f, 0.22f, 0.5f, 12);
            }
            s.with(kWhite).put(move(spot(0, 4.35f, 0)) * turn_x(kPi)).dish(3.7f, 1.35f, 40);
            s.with(kStripe).put(move(spot(0, 3.02f, 0))).ring(3.7f, 0.08f, 48, 6);
            s.with(kWarm).put(move(spot(0, 3.9f, 0))).tube(0.8f, 0.8f, 0.06f, 24);
            s.with(kGrey).put(move(spot(0, 0.5f, 3.2f))).box(spot(1.6f, 0.4f, 0.45f), 0.06f);
            s.with(kBlue).put(move(spot(0, 0.95f, 3.1f)) * turn_x(-0.25f)).box(spot(1.2f, 0.03f, 0.25f), 0.01f);
            break;
        case turret:
            legs(s, 4, 0.35f, 0.9f, 1.3f, 0.07f);
            s.with(kWhite).put(move(spot(0, 0.8f, 0))).tube(0.42f, 0.32f, 0.6f, 20);
            s.with(kGlow).put(move(spot(0, 1.28f, 0))).tube(0.36f, 0.36f, 0.07f, 20, false);
            break;
        case turret_head:  // turns about y, and fires along -z
            s.with(kWhite).put(move(spot(0, 0.28f, 0.1f))).box(spot(0.34f, 0.26f, 0.5f), 0.1f);
            s.with(kStripe).put(move(spot(0, 0.28f, 0.25f))).box(spot(0.35f, 0.08f, 0.2f), 0.02f);
            for (const float side : {-0.16f, 0.16f}) {
                s.with(kDark).put(move(spot(side, 0.28f, -0.3f)) * turn_x(-kPi / 2)).tube(0.07f, 0.055f, 0.85f, 12);
                s.with(kGlow).put(move(spot(side, 0.28f, -1.12f))).ball(spot(0.045f, 0.045f, 0.045f), 8);
            }
            break;
        case rack:  // along x, with the three tools on it
            for (const float side : {-1.1f, 1.1f}) s.with(kSteel).put({}).beam(spot(side, 0, 0), spot(side, 1.9f, 0), 0.05f);
            for (const float y : {0.7f, 1.5f}) s.put({}).beam(spot(-1.1f, y, 0), spot(1.1f, y, 0), 0.03f);
            s.with(kWhite).put(move(spot(0, 1.95f, 0))).box(spot(1.25f, 0.06f, 0.3f), 0.03f);
            s.with(kWarm).put(move(spot(0, 1.87f, 0))).box(spot(1.0f, 0.02f, 0.08f), 0.01f);
            s.with(kDark).put(move(spot(-0.7f, 1.3f, 0.06f))).box(spot(0.16f, 0.22f, 0.05f), 0.02f);
            s.with(kBlue).put(move(spot(-0.7f, 1.34f, 0.12f))).box(spot(0.12f, 0.13f, 0.005f), 0.002f);
            s.with(kSteel).put(move(spot(0, 1.25f, 0.08f)) * turn_x(kPi / 2)).ring(0.2f, 0.035f, 20, 8);
            s.with(kStripe).put(move(spot(0, 0.95f, 0.08f))).box(spot(0.07f, 0.16f, 0.05f), 0.02f);
            s.with(kOrange).put(move(spot(0.7f, 1.2f, 0.08f))).box(spot(0.24f, 0.17f, 0.1f), 0.03f);
            s.with(kWhite).put(move(spot(0.7f, 1.2f, 0.19f))).box(spot(0.03f, 0.1f, 0.005f), 0.002f);
            s.put(move(spot(0.7f, 1.2f, 0.19f))).box(spot(0.1f, 0.03f, 0.005f), 0.002f);
            break;
        case rift:  // a crack that glows from below, with what it threw up around it
            for (int i = -6; i <= 6; ++i) {
                const float z = static_cast<float>(i) * 0.9f, r = world::unit(world::hash(i, 1, 77)) - 0.5f, wide = 0.55f * (1 - std::abs(static_cast<float>(i)) / 7.5f);
                s.with({1, 0.5f, 0.2f, 0, 0.5f, 0.55f, true}).put(move(spot(r * 1.1f, 0.06f, z)) * turn_y(r * 0.9f)).box(spot(wide, 0.05f, 0.65f), 0.02f);
                for (const float side : {-1.0f, 1.0f}) {
                    const float q = world::unit(world::hash(i, side > 0 ? 2 : 3, 77));
                    s.with(kRock).put(move(spot(r * 1.1f + side * (wide + 0.5f), 0.05f, z)) * turn_z(side * -0.5f) * scale(spot(0.5f + 0.3f * q, 0.35f + 0.5f * q, 0.6f))).stone(300 + static_cast<unsigned>(i * 2 + 20 + (side > 0)), 2, 0.5f);
                }
            }
            break;
        case hook:  // flies along -z
            s.with(kSteel).put(turn_x(kPi / 2)).tube(0.05f, 0.03f, 0.3f, 10);
            for (int i = 0; i < 3; ++i) s.with(kDark).put(turn_z(static_cast<float>(i) * 2 * kPi / 3)).beam(spot(0, 0, -0.1f), spot(0, 0.2f, 0.12f), 0.025f, 6);
            break;
        case count: break;
    }
    return s;
}

}  // namespace model
