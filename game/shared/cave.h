#pragma once

// The tunnels under the Moon. Compiled into both the game and the server, like world.h. They lie
// far below the surface, under one another nowhere, so that each place has one floor and one roof.

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace cave {

struct Place {
    float x, z;
};
inline float distance(Place a, Place b) { return std::hypot(a.x - b.x, a.z - b.z); }

inline constexpr float kDeep = -600;         // the floor under the lift
inline constexpr float kTop = -400;          // whoever is below this is in here
inline constexpr float kTall = 2.2f;         // room that a person needs to stand
inline constexpr float kUse = 3.2f;          // how close a hand has to be
inline constexpr float kPlate = 1.6f;        // radius of the plates that open the door
inline constexpr float kAir = 7;             // around a lift or a lamp that is on
// How far the radio reaches: two can hear each other if their distance is under the sum of both.
inline constexpr float kSuitSignal = 20, kPostSignal = 45;

// Where tunnels meet, bend and end, from the lift; how deep, and how wide on each side.
struct Node {
    float x, z, down, wide;
};
inline constexpr Place kStart{150, 150};
inline constexpr Node kNodes[] = {
    {0, 0, 0, 7},         {40, -10, 4, 4},     {75, 20, 9, 6},       {110, 70, 14, 3.6f},  {95, 120, 20, 9},     {130, -15, 12, 3.6f},
    {180, -30, 18, 8},    {170, 30, 20, 3.6f}, {200, 80, 26, 6},     {150, 110, 24, 3.6f}, {240, 60, 30, 3.6f},  {275, 50, 33, 11},
    {225, -75, 24, 3.4f}, {290, -90, 30, 5},   {345, -30, 34, 3.6f}, {60, -60, 10, 5},     {50, 150, 26, 4.6f},  {60, 185, 30, 5},
    {215, 125, 34, 5},    {300, 95, 36, 6},    {330, 20, 34, 3.6f}};
inline constexpr std::uint8_t kTunnels[][2] = {{0, 1}, {1, 2}, {1, 15}, {2, 3}, {3, 4}, {4, 16}, {16, 17}, {2, 5}, {5, 6}, {6, 7}, {7, 8},
    {4, 9}, {9, 8}, {8, 10}, {10, 11}, {6, 12}, {12, 13}, {13, 14}, {14, 20}, {20, 11}, {8, 18}, {11, 19}};
inline constexpr float kWest = 126, kNorth = 30, kWide = 384, kLong = 324;  // all of it, and nothing outside

struct Here {
    float inside = -10;  // metres to the nearest wall, below 0 in the rock
    float floor = kDeep, roof = kDeep;
};
inline Here at(float x, float z) {
    const float px = x - kStart.x, pz = z - kStart.z;
    float inside = -1e9f, sum = 0, down = 0;
    for (const auto& [from, to] : kTunnels) {
        const Node &a = kNodes[from], &b = kNodes[to];
        const float dx = b.x - a.x, dz = b.z - a.z;
        const float t = std::clamp(((px - a.x) * dx + (pz - a.z) * dz) / (dx * dx + dz * dz), 0.0f, 1.0f);
        const float in = a.wide + (b.wide - a.wide) * t - std::hypot(px - a.x - dx * t, pz - a.z - dz * t);
        inside = std::max(inside, in);
        const float near = std::max(0.0f, in + 4), weight = near * near + 1e-6f;
        sum += weight, down += weight * (a.down + (b.down - a.down) * t);
    }
    Here h;
    h.floor = kDeep - down / sum;
    h.inside = inside;
    if (inside < -3) return h.roof = h.floor, h;
    h.inside += world::noise(x / 5.5f, z / 5.5f, 60) * 0.7f + world::noise(x / 1.9f, z / 1.9f, 61) * 0.18f;
    h.floor += world::noise(x / 4, z / 4, 62) * 0.22f + world::noise(x / 1.3f, z / 1.3f, 63) * 0.05f;
    h.roof = h.floor + (h.inside > 0 ? 9 * (1 - std::exp(-h.inside / 4)) * (1 + 0.12f * world::noise(x / 3, z / 3, 64)) : 0);
    return h;
}
inline bool fits(float x, float z) {
    const Here h = at(x, z);
    return h.roof - h.floor >= kTall;
}

// Things to use. Their numbers go over the wire.
enum class Kind : std::uint8_t { lift = 1, post, crystal, heart };
struct Thing {
    Kind kind;
    float x, z;  // from the lift
};
inline constexpr Thing kThings[] = {
    {Kind::lift, 0, 0},       {Kind::lift, 300, 95},
    // A lamp and a relay for the radio in one. Along the short way, each is in reach of the next.
    {Kind::post, 77, 22},     {Kind::post, 129, -14},   {Kind::post, 171, 30},     {Kind::post, 200, 82},    {Kind::post, 241, 59},
    {Kind::post, 95, 121},
    {Kind::crystal, 61, -60}, {Kind::crystal, 50, 151}, {Kind::crystal, 61, 185},  {Kind::crystal, 90, 114}, {Kind::crystal, 216, 125},
    {Kind::crystal, 184, -34}, {Kind::crystal, 226, -75}, {Kind::crystal, 291, -90}, {Kind::crystal, 345, -29}, {Kind::crystal, 281, 58},
    {Kind::heart, 275, 48}};
inline constexpr int kThingCount = static_cast<int>(std::size(kThings));
inline constexpr Place place(const Thing& t) { return {kStart.x + t.x, kStart.z + t.z}; }

// On the short way to the heart is a door. It is open only while someone stands on the plate on
// either side of it, so two people can let each other through. Someone alone has to go round.
inline constexpr Place kDoor{kStart.x + 222, kStart.z + 69};
inline constexpr Place kThrough{0.8944f, -0.4472f};  // the way through it
inline constexpr float kDoorHalf = 0.7f;             // how thick, with room for a body
inline constexpr Place kPlates[] = {{kDoor.x - kThrough.x * 9.5f, kDoor.z - kThrough.z * 9.5f}, {kDoor.x + kThrough.x * 9.5f, kDoor.z + kThrough.z * 9.5f}};
// How far past the door, or 0 if it is not in the way there.
inline float past_door(float x, float z) {
    const float dx = x - kDoor.x, dz = z - kDoor.z, along = dx * kThrough.x + dz * kThrough.z;
    return std::abs(along) < kDoorHalf && std::abs(dx * kThrough.z - dz * kThrough.x) < 9 ? (along < 0 ? along - 1e-4f : along + 1e-4f) : 0;
}

// Moves someone out of the walls and the closed door.
inline void push_out(float& x, float& z, bool door_open) {
    if (const float past = door_open ? 0 : past_door(x, z); past != 0) {
        const float out = std::copysign(kDoorHalf, past) - past;
        x += kThrough.x * out, z += kThrough.z * out;
    }
    constexpr float need = 1.45f, e = 0.25f;  // where the roof is high enough
    for (int i = 0; i < 8; ++i) {
        const float in = at(x, z).inside;
        if (in >= need) return;
        const float gx = (at(x + e, z).inside - at(x - e, z).inside) / (2 * e), gz = (at(x, z + e).inside - at(x, z - e).inside) / (2 * e);
        const float steep = std::max(0.3f, std::hypot(gx, gz)), step = std::min(1.0f, (need - in) / steep + 0.01f);
        x += gx / steep * step, z += gz / steep * step;
    }
}

}  // namespace cave
