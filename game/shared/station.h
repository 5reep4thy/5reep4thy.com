#pragma once

// The space station over the base, and the rockets that go there. Compiled into both the game
// and the server, like world.h. Boxes and spots are relative to the middle of the station.

#include <cmath>
#include <iterator>

namespace station {

struct Spot {
    float x, y, z;
};
struct Box {
    Spot middle, half;
};

inline constexpr Spot kMiddle{-40, 1500, -500};
inline constexpr float kRange = 130;  // how far from the middle people can float

// What is solid. The hub is hollow and open towards +z.
inline constexpr Box kBoxes[] = {
    {{0, -4.9f, 0}, {8.8f, 0.4f, 10}}, {{0, 4.9f, 0}, {8.8f, 0.4f, 10}},
    {{-8.4f, 0, 0}, {0.4f, 4.5f, 10}}, {{8.4f, 0, 0}, {0.4f, 4.5f, 10}}, {{0, 0, -10.4f}, {8.8f, 5.3f, 0.4f}},
    {{-12.2f, 0, 4}, {3.4f, 1.1f, 1.1f}}, {{12.2f, 0, 4}, {3.4f, 1.1f, 1.1f}}, {{0, -7.5f, 4}, {1.1f, 2.2f, 1.1f}},
    {{-18, 0, 4}, {2.4f, 2.4f, 3}}, {{18, 0, 4}, {2.4f, 2.4f, 3}}, {{0, -12, 4}, {2.4f, 2.4f, 3}},
    {{0, 6.8f, 0}, {0.8f, 1.5f, 0.8f}}, {{0, 9, 0}, {62, 0.8f, 0.8f}},
    {{-54, 20, 0}, {4, 9, 0.2f}}, {{-54, -2, 0}, {4, 9, 0.2f}}, {{-34, 20, 0}, {4, 9, 0.2f}}, {{-34, -2, 0}, {4, 9, 0.2f}},
    {{34, 20, 0}, {4, 9, 0.2f}}, {{34, -2, 0}, {4, 9, 0.2f}}, {{54, 20, 0}, {4, 9, 0.2f}}, {{54, -2, 0}, {4, 9, 0.2f}},
    {{0, 0, -18.4f}, {1.2f, 1.2f, 7.6f}}, {{0, 0, -28}, {2, 2, 2}}};

// A rocket docks nose first, flying towards -z.
inline constexpr Spot kPorts[] = {{-18, 0, 7}, {18, 0, 7}, {0, -12, 7}};
inline constexpr int kPortCount = static_cast<int>(std::size(kPorts));
inline constexpr Spot kBreakers[] = {{-58, 10.6f, 0}, {58, 10.6f, 0}, {0, 2.9f, -28}};
inline constexpr Spot kArrival{0, 0, 3};       // where the airlocks lead
inline constexpr Spot kCapsule{5.4f, -3, -7};  // the way back without a rocket
inline constexpr float kHubSize = 9;           // of the middle, where cargo goes and the air is

inline constexpr Spot at(Spot s) { return {kMiddle.x + s.x, kMiddle.y + s.y, kMiddle.z + s.z}; }
inline float distance(Spot a, Spot b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

// Rockets. The nose is at -z of their own axes; at rest on the ground it points up.
inline constexpr int kFirstRocket = 101, kRockets = 2;  // their numbers among the rovers
inline constexpr Spot kPads[kRockets] = {{-38, 0, 44}, {-44, 0, 16}};
inline constexpr float kNose = 5, kTail = 5.2f;  // from the middle
inline constexpr float kDockDistance = 1.3f, kDockSpeed = 2, kDockAngle = 0.21f;  // metres, m/s, radians
inline constexpr bool is_rocket(int id) { return id >= kFirstRocket; }

}  // namespace station
