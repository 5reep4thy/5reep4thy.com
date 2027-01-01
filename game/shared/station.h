#pragma once

// The space station over the base, and the rockets that go there. Compiled into both the game
// and the server, like world.h. Everything is relative to the middle of the station; -z is aft.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <vector>

namespace station {

struct Spot {
    float x, y, z;
};
struct Box {
    Spot middle, half;
};
inline constexpr float part(Spot s, int axis) { return axis == 0 ? s.x : axis == 1 ? s.y : s.z; }
inline float distance(Spot a, Spot b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

inline constexpr Spot kMiddle{-40, 1500, -500};
inline constexpr float kRange = 130;  // how far from the middle people can float
inline constexpr float kSize = 100;   // nothing solid is further out than this

// ---- rooms ----

// The air inside. The walls go around that, with an opening wherever a passage meets a room.
// A passage runs along one axis (0 is x) and is open at both ends; -1 is a room.
struct Room {
    const char* name;  // nullptr: not worth a word
    Spot middle, half;
    int along = -1;
};
inline constexpr Room kRooms[] = {
    {"Hangar", {0, 0, 0}, {8, 4.5f, 10}},  // the first: open to space at +z
    {"Garden", {0, 0, -42}, {10, 8, 12}},
    {"Laboratory", {-27, 0, -42}, {9, 5, 8}},
    {"Crew quarters", {27, 0, -42}, {9, 5, 8}},
    {"Observatory", {0, 21, -42}, {8, 5, 8}},
    {"Ball court", {0, -24, -42}, {11, 8, 8}},
    {"Command deck", {0, 0, -73}, {9, 5, 8}},
    {"Docking node 1", {-18, 0, 4}, {2, 2, 2.5f}},
    {"Docking node 2", {18, 0, 4}, {2, 2, 2.5f}},
    {"Docking node 3", {0, -12, 4}, {2, 2, 2.5f}},
    {nullptr, {0, 0, -20}, {1.8f, 1.8f, 9.5f}, 2},       // hangar to garden, through the ring
    {nullptr, {-14, 0, -42}, {3.5f, 1.8f, 1.8f}, 0},     // garden to laboratory
    {nullptr, {14, 0, -42}, {3.5f, 1.8f, 1.8f}, 0},      // to quarters
    {nullptr, {0, 12, -42}, {1.8f, 3.5f, 1.8f}, 1},      // to observatory
    {nullptr, {0, -12, -42}, {1.8f, 3.5f, 1.8f}, 1},     // to court
    {nullptr, {0, 0, -59.5f}, {1.8f, 1.8f, 5}, 2},       // to command deck
    {nullptr, {-12, 0, 4}, {3.5f, 1.5f, 1.5f}, 0},       // hangar to the docking nodes
    {nullptr, {12, 0, 4}, {3.5f, 1.5f, 1.5f}, 0},
    {nullptr, {0, -7.25f, 4}, {1.5f, 2.25f, 1.5f}, 1}};
inline constexpr int kHangar = 0, kGarden = 1, kQuarters = 3, kCourt = 5, kCommand = 6;
inline constexpr float kWall = 0.5f;  // thickness

// Where the walls are glass. Each is as thick as the wall it is in.
inline constexpr Box kWindows[] = {
    {{-10.25f, 4.4f, -36.5f}, {0.25f, 1.9f, 3.6f}}, {{-10.25f, 4.4f, -47.5f}, {0.25f, 1.9f, 3.6f}},   // garden
    {{10.25f, 4.4f, -36.5f}, {0.25f, 1.9f, 3.6f}}, {{10.25f, 4.4f, -47.5f}, {0.25f, 1.9f, 3.6f}},
    {{-5.8f, 8.25f, -42}, {2.6f, 0.25f, 9.5f}}, {{5.8f, 8.25f, -42}, {2.6f, 0.25f, 9.5f}},
    {{-36.25f, 0.6f, -42}, {0.25f, 2.8f, 6}}, {{36.25f, 0.6f, -42}, {0.25f, 2.8f, 6}},                // laboratory, quarters
    {{0, 26.25f, -42}, {6.6f, 0.25f, 6.6f}}, {{0, 21.4f, -50.25f}, {6.4f, 2.8f, 0.25f}},             // observatory
    {{-8.25f, 21.4f, -42}, {0.25f, 2.8f, 6.4f}}, {{8.25f, 21.4f, -42}, {0.25f, 2.8f, 6.4f}},
    {{0, -23, -33.75f}, {8.5f, 3.6f, 0.25f}}, {{0, -23, -50.25f}, {8.5f, 3.6f, 0.25f}},              // court
    {{0, 1, -81.25f}, {7.6f, 3, 0.25f}},                                                             // command deck
    {{-2.05f, 0.2f, -15}, {0.25f, 0.8f, 3}}, {{2.05f, 0.2f, -15}, {0.25f, 0.8f, 3}},                 // beside the ring
    {{-2.05f, 0.2f, -24.5f}, {0.25f, 0.8f, 3}}, {{2.05f, 0.2f, -24.5f}, {0.25f, 0.8f, 3}}};

// What stands in the rooms.
enum class Look : std::uint8_t { bench, bed, tree, console, bunk, table, jukebox, printer, pedestal, telescope, chair };
struct Fitting {
    Look look;
    Box box;
};
inline constexpr Fitting kFittings[] = {
    {Look::bed, {{-6.2f, -7.4f, -36}, {3, 0.6f, 3.8f}}}, {Look::bed, {{6.2f, -7.4f, -36}, {3, 0.6f, 3.8f}}},
    {Look::bed, {{-6.2f, -7.4f, -48}, {3, 0.6f, 3.8f}}}, {Look::bed, {{6.2f, -7.4f, -48}, {3, 0.6f, 3.8f}}},
    {Look::tree, {{-6.8f, -4.6f, -36}, {0.3f, 2.2f, 0.3f}}}, {Look::tree, {{6.8f, -4.6f, -36}, {0.3f, 2.2f, 0.3f}}},
    {Look::tree, {{-6.8f, -4.6f, -48.5f}, {0.3f, 2.2f, 0.3f}}}, {Look::tree, {{6.8f, -4.6f, -48.5f}, {0.3f, 2.2f, 0.3f}}},
    {Look::bench, {{-27, -3.9f, -49}, {7, 1.1f, 1}}}, {Look::bench, {{-27, -3.9f, -35}, {7, 1.1f, 1}}},
    {Look::bunk, {{21.5f, -2.4f, -48.8f}, {1.7f, 2.6f, 1.2f}}}, {Look::bunk, {{26, -2.4f, -48.8f}, {1.7f, 2.6f, 1.2f}}}, {Look::bunk, {{30.5f, -2.4f, -48.8f}, {1.7f, 2.6f, 1.2f}}},
    {Look::table, {{26, -4.1f, -40.5f}, {2.4f, 0.9f, 1.2f}}}, {Look::jukebox, {{33, -3.5f, -34.7f}, {0.9f, 1.5f, 0.6f}}}, {Look::printer, {{22, -3.4f, -34.8f}, {1, 1.6f, 0.7f}}},
    {Look::telescope, {{0, 18.2f, -47}, {0.6f, 2.2f, 0.6f}}},
    {Look::pedestal, {{0, -4.4f, -72}, {1.5f, 0.6f, 1.5f}}}, {Look::console, {{0, -3.9f, -78.8f}, {6.5f, 1.1f, 0.9f}}},
    {Look::console, {{-7.9f, -3.9f, -72}, {0.9f, 1.1f, 4}}}, {Look::console, {{7.9f, -3.9f, -72}, {0.9f, 1.1f, 4}}},
    {Look::chair, {{-2.4f, -4.1f, -76.6f}, {0.45f, 0.9f, 0.45f}}}, {Look::chair, {{2.4f, -4.1f, -76.6f}, {0.45f, 0.9f, 0.45f}}}};

// What is solid outside: the truss, its wings, and the mast that holds them.
inline constexpr Box kOutside[] = {
    {{0, 6.6f, 0}, {0.8f, 1.7f, 0.8f}}, {{0, 9, 0}, {62, 0.8f, 0.8f}},
    {{-54, 20, 0}, {4, 9, 0.2f}}, {{-54, -2, 0}, {4, 9, 0.2f}}, {{-34, 20, 0}, {4, 9, 0.2f}}, {{-34, -2, 0}, {4, 9, 0.2f}},
    {{34, 20, 0}, {4, 9, 0.2f}}, {{34, -2, 0}, {4, 9, 0.2f}}, {{54, 20, 0}, {4, 9, 0.2f}}, {{54, -2, 0}, {4, 9, 0.2f}}};
inline constexpr int kFirstWing = 2;

// One piece of a wall; `up` is 1 for a ceiling, -1 for a floor.
struct Wall {
    Box box;
    int up;
};
inline std::vector<Wall> build_walls() {
    struct Rect {
        float u0, u1, v0, v1;
    };
    std::vector<Wall> walls;
    std::vector<Box> holes(std::begin(kWindows), std::end(kWindows));
    for (const auto& r : kRooms) {
        if (r.along < 0) continue;
        Box b{r.middle, r.half};  // long enough to cut through the walls at its ends
        (r.along == 0 ? b.half.x : r.along == 1 ? b.half.y : b.half.z) += kWall;
        holes.push_back(b);
    }
    for (const auto& room : kRooms) {
        const bool hangar = &room == kRooms;
        for (int axis = 0; axis < 3; ++axis) {
            if (axis == room.along) continue;
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            const auto reach = [&](int a) { return part(room.half, a) + (a == room.along ? 0 : kWall); };
            for (const float side : {-1.0f, 1.0f}) {
                if (hangar && axis == 2 && side > 0) continue;
                const float at = part(room.middle, axis) + side * (part(room.half, axis) + kWall / 2);
                std::vector<Rect> rects{{part(room.middle, u) - reach(u), part(room.middle, u) + reach(u), part(room.middle, v) - reach(v), part(room.middle, v) + reach(v)}};
                for (const auto& h : holes) {
                    // Of this wall only if it goes right through it.
                    if (std::abs(part(h.middle, axis) - at) > part(h.half, axis) - kWall / 2 + 0.01f) continue;
                    if (room.along >= 0 && h.middle.x == room.middle.x && h.middle.y == room.middle.y && h.middle.z == room.middle.z) continue;
                    const Rect cut{part(h.middle, u) - part(h.half, u), part(h.middle, u) + part(h.half, u), part(h.middle, v) - part(h.half, v), part(h.middle, v) + part(h.half, v)};
                    std::vector<Rect> left;
                    for (const auto& r : rects) {
                        if (cut.u0 >= r.u1 || cut.u1 <= r.u0 || cut.v0 >= r.v1 || cut.v1 <= r.v0) {
                            left.push_back(r);
                            continue;
                        }
                        const float u0 = std::max(r.u0, cut.u0), u1 = std::min(r.u1, cut.u1);
                        if (r.u0 < u0) left.push_back({r.u0, u0, r.v0, r.v1});
                        if (r.u1 > u1) left.push_back({u1, r.u1, r.v0, r.v1});
                        if (r.v0 < cut.v0) left.push_back({u0, u1, r.v0, cut.v0});
                        if (r.v1 > cut.v1) left.push_back({u0, u1, cut.v1, r.v1});
                    }
                    rects = std::move(left);
                }
                for (const auto& r : rects) {
                    float middle[3], half[3];
                    middle[axis] = at, half[axis] = kWall / 2;
                    middle[u] = (r.u0 + r.u1) / 2, half[u] = (r.u1 - r.u0) / 2;
                    middle[v] = (r.v0 + r.v1) / 2, half[v] = (r.v1 - r.v0) / 2;
                    walls.push_back({{{middle[0], middle[1], middle[2]}, {half[0], half[1], half[2]}}, axis == 1 ? static_cast<int>(side) : 0});
                }
            }
        }
    }
    return walls;
}
inline const std::vector<Wall>& walls() {
    static const auto all = build_walls();
    return all;
}
// Everything that stops people, rockets and lasers.
inline const std::vector<Box>& solids() {
    static const auto all = [] {
        std::vector<Box> boxes(std::begin(kOutside), std::end(kOutside));
        boxes.insert(boxes.end(), std::begin(kWindows), std::end(kWindows));
        for (const auto& w : walls()) boxes.push_back(w.box);
        for (const auto& f : kFittings) boxes.push_back(f.box);
        return boxes;
    }();
    return all;
}
// The room at a place in the world, or -1.
inline int room_at(Spot s) {
    for (int i = 0; i < static_cast<int>(std::size(kRooms)); ++i) {
        const auto& r = kRooms[i];
        const float more = r.along < 0 ? 0 : kWall;
        if (std::abs(s.x - kMiddle.x - r.middle.x) <= r.half.x + more && std::abs(s.y - kMiddle.y - r.middle.y) <= r.half.y + more && std::abs(s.z - kMiddle.z - r.middle.z) <= r.half.z + more) return i;
    }
    return -1;
}
// Behind walls all round, where nothing from outside gets in.
inline bool indoors(Spot s) { return room_at(s) > kHangar; }

// ---- things to use ----

enum class Use : std::uint8_t { lights, alarm, hologram, music, food, telescope, water, plant, bell, log, match };
struct Thing {
    Use use;
    Spot at;
    std::uint8_t states = 1;  // using it goes on to the next. With 1 it only does something
    std::uint8_t which = 0;
};
inline constexpr Thing kThings[] = {
    {Use::lights, {-4.5f, -2.5f, -78.6f}, 3},  // bright, dim, party
    {Use::alarm, {4.5f, -2.5f, -78.6f}, 2},
    {Use::hologram, {0, -2.2f, -72}, 3},       // off, the Moon, the planets
    {Use::music, {33, -3, -34}, 4},            // off, three tunes
    {Use::food, {22, -3, -34.1f}},
    {Use::telescope, {0, 19.6f, -46.4f}},
    {Use::water, {0, 4.6f, -36}},
    {Use::plant, {-3.6f, -6.4f, -34}, 4, 0}, {Use::plant, {-3.6f, -6.4f, -36.5f}, 4, 1}, {Use::plant, {3.6f, -6.4f, -34}, 4, 2}, {Use::plant, {3.6f, -6.4f, -36.5f}, 4, 3},
    {Use::bell, {-31, -2.1f, -48.6f}, 1, 0}, {Use::bell, {-29, -2.1f, -48.6f}, 1, 1}, {Use::bell, {-27, -2.1f, -48.6f}, 1, 2}, {Use::bell, {-25, -2.1f, -48.6f}, 1, 3}, {Use::bell, {-23, -2.1f, -48.6f}, 1, 4},
    {Use::log, {-22, -2.2f, -35.2f}, 1, 0}, {Use::log, {26, -2.8f, -40.5f}, 1, 1}, {Use::log, {7.4f, 21, -49.6f}, 1, 2}, {Use::log, {7.6f, -2.4f, -70}, 1, 3},
    {Use::match, {3.6f, -17.2f, -42}}};       // beside the way into the court
inline constexpr int kThingCount = static_cast<int>(std::size(kThings));
inline constexpr float kUseDistance = 3.4f;  // from the middle of the body
inline constexpr float kAlarmTime = 12;      // seconds, then it stops by itself

// The ball. The server moves it; a goal is a hoop on either end wall of the court.
inline constexpr int kBall = 200;  // its number, where a thing's is asked for
inline constexpr float kBallSize = 0.6f, kGoalSize = 1.7f, kThrow = 11;  // m, m, m/s

// ---- outside ----

// A rocket docks nose first, flying towards -z.
inline constexpr Spot kPorts[] = {{-18, 0, 7}, {18, 0, 7}, {0, -12, 7}};
inline constexpr int kPortCount = static_cast<int>(std::size(kPorts));
inline constexpr Spot kBreakers[] = {{-58, 10.6f, 0}, {58, 10.6f, 0}, {0, 3.3f, -27}};
inline constexpr Spot kArrival{0, 0, 3};       // where the airlocks lead
inline constexpr Spot kCapsule{5.4f, -3, -7};  // the way back without a rocket
inline constexpr float kHubSize = 9;           // of the middle, where cargo goes

inline constexpr Spot at(Spot s) { return {kMiddle.x + s.x, kMiddle.y + s.y, kMiddle.z + s.z}; }

// Rockets. The nose is at -z of their own axes; at rest on the ground it points up.
inline constexpr int kFirstRocket = 101, kRockets = 2;  // their numbers among the rovers
inline constexpr Spot kPads[kRockets] = {{-38, 0, 44}, {-44, 0, 16}};
inline constexpr float kNose = 5, kTail = 5.2f;  // from the middle
inline constexpr float kDockDistance = 1.3f, kDockSpeed = 2, kDockAngle = 0.21f;  // metres, m/s, radians
inline constexpr bool is_rocket(int id) { return id >= kFirstRocket; }

}  // namespace station
