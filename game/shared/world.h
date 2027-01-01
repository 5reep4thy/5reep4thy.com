#pragma once

// The Moon itself, compiled into both the game and the server, so that nothing about the
// terrain is ever sent: both work out the same hills from the same numbers.
// Metres; y is up. The base is at the origin.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace world {

inline constexpr float kRadius = 3000;       // how far out people can walk
inline constexpr float kBaseRadius = 60;     // the levelled ground around the base
inline constexpr float kGravity = 1.62f;

// The sun goes round once in this many seconds, and is down for the last part of them.
inline constexpr float kDay = 40 * 60, kDaylight = 0.66f;
struct Sun {
    float x, y, z;
};
// Towards the sun, at a time of day from 0, sunrise, to 1. It never gets high.
inline Sun sun(float time) {
    const float angle = 3.14159265f * (time < kDaylight ? time / kDaylight : 1 + (time - kDaylight) / (1 - kDaylight));
    const float c = std::cos(angle), s = std::sin(angle);
    constexpr float ex = 0.913f, ez = 0.408f, up = 0.62f, lean = 0.7846f;  // where it rises, and how far over its way leans
    return {c * ex - s * lean * ez, s * up, c * ez + s * lean * ex};
}

// The far side, a basin behind the mountains that only rockets get to.
inline constexpr float kFarX = 3600, kFarZ = -3600, kFarRadius = 330;
inline constexpr float kFlight = 5600;       // how far out rockets go
inline bool far_side(float x, float z) { return std::hypot(x, z) > kRadius + 400; }
// Whether people can walk there.
inline bool open(float x, float z, float more = 0) { return std::hypot(x, z) <= kRadius + more || std::hypot(x - kFarX, z - kFarZ) <= kFarRadius + more; }
// Moves someone back to where they can.
inline void keep_in(float& x, float& z) {
    if (open(x, z)) return;
    const bool far = far_side(x, z);
    const float mx = far ? kFarX : 0, mz = far ? kFarZ : 0, back = (far ? kFarRadius : kRadius) / std::hypot(x - mx, z - mz);
    x = mx + (x - mx) * back, z = mz + (z - mz) * back;
}

inline std::uint32_t hash(std::int32_t x, std::int32_t z, std::uint32_t seed) {
    std::uint32_t h = seed * 0x9E3779B1u ^ static_cast<std::uint32_t>(x) * 0x85EBCA77u ^ static_cast<std::uint32_t>(z) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
inline float unit(std::uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }  // 0 to 1

inline float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// -1 to 1, changing over about one unit.
inline float noise(float x, float z, std::uint32_t seed) {
    const float fx = std::floor(x), fz = std::floor(z);
    const auto ix = static_cast<std::int32_t>(fx), iz = static_cast<std::int32_t>(fz);
    float u = x - fx, v = z - fz;
    u = u * u * u * (u * (u * 6 - 15) + 10);
    v = v * v * v * (v * (v * 6 - 15) + 10);
    const float a = unit(hash(ix, iz, seed)), b = unit(hash(ix + 1, iz, seed));
    const float c = unit(hash(ix, iz + 1, seed)), d = unit(hash(ix + 1, iz + 1, seed));
    return (a + (b - a) * u + (c - a + (a - b - c + d) * u) * v) * 2 - 1;
}

struct CraterSize {
    float cell, smallest, largest, chance;
};
inline constexpr CraterSize kCraters[] = {
    {1500, 260, 560, 0.55f}, {520, 70, 190, 0.6f}, {170, 20, 62, 0.65f}, {56, 6, 20, 0.7f}, {17, 1.6f, 5.5f, 0.6f}, {5.5f, 0.45f, 1.5f, 0.5f}};

struct Ground {
    float height = 0;
    float bright = 0;  // -1 dark plain to 1 fresh ejecta
};

inline void add_craters(float x, float z, float spacing, Ground& out) {
    std::uint32_t seed = 100;
    for (const auto& size : kCraters) {
        ++seed;
        if (size.largest < spacing) break;  // too small to show at this level of detail
        const auto cx = static_cast<std::int32_t>(std::floor(x / size.cell)), cz = static_cast<std::int32_t>(std::floor(z / size.cell));
        for (std::int32_t j = cz - 1; j <= cz + 1; ++j) {
            for (std::int32_t i = cx - 1; i <= cx + 1; ++i) {
                const std::uint32_t h = hash(i, j, seed);
                if (unit(h) > size.chance) continue;
                const float dx = x - (static_cast<float>(i) + unit(h * 0x9E3779B1u)) * size.cell;
                const float dz = z - (static_cast<float>(j) + unit(h * 0x85EBCA77u)) * size.cell;
                const float pick = unit(h * 0xC2B2AE3Du);
                const float r = size.smallest + (size.largest - size.smallest) * pick * pick;
                // Past this, a neighbouring cell's crater could not reach every place it should.
                const float reach = std::min(r * 2.1f, size.cell);
                const float d2 = dx * dx + dz * dz;
                if (d2 >= reach * reach) continue;
                const float d = std::sqrt(d2) / r;
                const float fresh = 0.35f + 0.65f * unit(h * 0x27D4EB2Fu);
                const float rim = r * 0.075f * fresh;
                const float fade = 1 - smooth(1, reach / r, d);
                if (d < 1) {
                    const float depth = r * (r > 100 ? 0.17f : 0.3f) * fresh;
                    float bowl = (d * d - 1) * depth;
                    if (r > 100) {  // large ones have a flat floor and a peak in the middle
                        const float floor = -depth * 0.72f;
                        const float t = smooth(floor - depth * 0.25f, floor + depth * 0.25f, bowl);
                        bowl = floor + (bowl - floor) * t + depth * 0.45f * std::exp(-d * d * 42);
                    }
                    out.height += bowl + rim * d * d;
                } else {
                    out.height += rim * fade * fade;
                }
                if (fresh > 0.8f && r > 1) out.bright += (d < 1 ? 0.35f : 0.35f * fade) * (fresh - 0.8f) * 5;
            }
        }
    }
}

// The ground at a place. `spacing` is how far apart the samples are, to leave out what is smaller.
inline Ground ground(float x, float z, float spacing = 0) {
    Ground g;
    const float far2 = x * x + z * z, far = std::sqrt(far2);
    // Turned, so that the grid under the noise does not line up from one size to the next.
    const float tx = x * 0.8f + z * 0.6f, tz = z * 0.8f - x * 0.6f;
    const float mare = noise(x / 1700, z / 1700, 1);
    g.bright = mare * 0.55f + noise(x / 260, z / 260, 2) * 0.2f;
    if (far >= kBaseRadius) {
        g.height = mare * 70 + noise(tx / 640, tz / 640, 3) * 34 + noise(x / 230, z / 230, 4) * 11 + noise(tx / 74, tz / 74, 5) * 3;
        if (spacing < 12) g.height += noise(x / 24, z / 24, 6) * 0.75f;
        if (spacing < 4) g.height += noise(tx / 7, tz / 7, 7) * 0.16f;
        add_craters(x, z, spacing, g);
        // The mountains that close off the world.
        const float basin = std::hypot(x - kFarX, z - kFarZ);
        const float wall = smooth(kRadius - 350, kRadius + 900, far) * (1 - smooth(5200, 7600, far)) * smooth(kFarRadius - 30, 950, basin);
        if (wall > 0) {
            // Rounded at the crest, as a sharp one would show the grid it is drawn with.
            const auto crest = [](float n) { return 1.08f - std::sqrt(n * n + 0.02f); };
            const float wx = tx + 190 * noise(x / 430, z / 430, 11), wz = tz + 190 * noise(x / 430, z / 430, 12);
            const float ridge = crest(noise(wx / 610, wz / 610, 8)), rough = crest(noise(wz / 215, wx / 215, 9));
            g.height += wall * (210 + 300 * ridge * ridge + 110 * rough * ridge + 34 * noise(wx / 80, wz / 80, 13));
        }
        g.height *= smooth(kBaseRadius, 330, far) * (0.35f + 0.65f * smooth(kFarRadius, 950, basin)) * smooth(55, 170, basin);
    }
    if (spacing < 2) g.height += noise(x / 2.3f, z / 2.3f, 10) * 0.03f;
    return g;
}
inline float height(float x, float z) { return ground(x, z).height; }

// Things to find. Every player has a list of their own.
struct Landmark {
    const char* name;
    float x, z;
};
inline constexpr Landmark kLandmarks[] = {
    {"the Old Lander", 410, -265},       {"the Crashed Probe", -620, 180},   {"the Monolith", 1330, 910},
    {"the Crystal Garden", -890, -1040}, {"the Giant Boulder", 190, 980},    {"the Rover Graveyard", -1580, 640},
    {"the Silent Dish", 880, -1420},     {"the Stone Arch", 2050, -380},     {"the Basalt Columns", -360, 1980},
    {"the Mirror Field", -2260, -720},   {"the Buried Habitat", 320, -2370}, {"the Rim Lookout", 1760, 1980}};
inline constexpr int kLandmarkCount = static_cast<int>(std::size(kLandmarks));

}  // namespace world
