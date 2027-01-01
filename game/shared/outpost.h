#pragma once

// What the crew does beyond its tasks: the far side, tools, building, races and what comes out
// of the sky. Compiled into both the game and the server, like world.h.

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace outpost {

struct Place {
    float x, z;
};
inline float distance(Place a, Place b) { return std::hypot(a.x - b.x, a.z - b.z); }

// ---- tools: everyone carries one ----

enum class Tool : std::uint8_t { none, scanner, hook, kit };
inline constexpr int kTools = 4;
inline constexpr Place kRack{-8, 10.5f};        // where they hang, beside the way into the base
inline constexpr float kRackReach = 3.2f;
inline constexpr float kScanRange = 170, kScanEvery = 8;
inline constexpr float kScanProbe = 22;         // of what is buried: a guide finds it from much further
inline constexpr float kHookRange = 48, kHookSpeed = 17, kHookEvery = 1;
inline constexpr float kKitRange = 7, kKitEvery = 25, kKitHealth = 45;
inline constexpr float kKitFaster = 2;          // at repairs, and at helping people up
enum class Scanned : std::uint8_t { find = 1, alien, landmark, item, probe, crystal };

// ---- what people build, from the stock that all their points also go into ----

enum class Part : std::uint8_t { room = 1, light, turret, antenna };
struct PartKind {
    int cost;
    float radius;  // that nothing else may stand in
};
inline constexpr PartKind kParts[] = {{60, 6}, {10, 1}, {40, 2}, {30, 2}};
inline constexpr int kPartKinds = static_cast<int>(std::size(kParts)), kMostParts = 60;
inline constexpr PartKind part(Part p) { return kParts[static_cast<int>(p) - 1]; }
inline constexpr float kBuildNear = 66, kBuildReach = 14;  // from the middle of the base; from whoever builds
inline constexpr float kRoomAir = 4.6f;                    // inside a room: air, and shelter
inline constexpr float kTurretRange = 48, kTurretEvery = 0.6f, kTurretHit = 15;
inline constexpr float kAntennaSignal = 260;

// Why nothing can stand there, or nullptr.
inline const char* unfit(Part what, float x, float z) {
    if (!world::open(x, z)) return "That is too far out.";
    if (std::hypot(x, z) < kBuildNear) return "Leave room around the base.";
    for (const auto& mark : world::kLandmarks)
        if (std::hypot(x - mark.x, z - mark.z) < 24) return "Leave room around the landmark.";
    for (const auto& [lx, lz] : {Place{150, 150}, Place{450, 245}})  // the lifts of the tunnels
        if (std::hypot(x - lx, z - lz) < 16) return "Leave room around the lift.";
    const float r = part(what).radius, h = world::height(x, z);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * 0.7854f;
        if (std::abs(world::height(x + r * std::cos(a), z + r * std::sin(a)) - h) > (what == Part::room ? 0.6f : 0.35f + r * 0.16f)) return "The ground is too steep there.";
    }
    return nullptr;
}

// How high it stands: a room has a floor above the highest ground under it.
inline float stands(Part what, float x, float z) {
    float h = world::height(x, z);
    for (int i = 0; what == Part::room && i < 8; ++i) h = std::max(h, world::height(x + 4.8f * std::cos(static_cast<float>(i) * 0.7854f), z + 4.8f * std::sin(static_cast<float>(i) * 0.7854f)));
    return h;
}

// ---- the far side ----

enum class FarKind : std::uint8_t { power = 1, dish, pod, log, listen };
struct FarThing {
    FarKind kind;
    float x, z;  // from the middle of the far side
    bool broken = false;
};
// The dishes work once the power is on. The broken one takes two people, or the repair kit. With
// all of them on, the radio reaches home.
inline constexpr FarThing kFar[] = {
    {FarKind::power, 9, -3},     {FarKind::dish, 150, 60}, {FarKind::dish, -130, 110}, {FarKind::dish, -20, -170, true},
    {FarKind::pod, -14, 6},      {FarKind::log, 3, 7.5f},  {FarKind::listen, 14, 12}};
inline constexpr int kFarCount = static_cast<int>(std::size(kFar));
inline constexpr float kFarUse = 4, kFarAir = 16, kFarAirOn = 34, kFarHelp = 9;
inline constexpr Place kFarPad{0, 42};
inline constexpr Place at(const FarThing& t) { return {world::kFarX + t.x, world::kFarZ + t.z}; }

// ---- rover races ----

inline constexpr Place kGates[] = {{60, 105}, {215, 150}, {330, 60}, {350, -110}, {215, -215}, {30, -250}, {-150, -205}, {-235, -40}, {-180, 120}, {-50, 150}, {60, 105}};
inline constexpr int kGateCount = static_cast<int>(std::size(kGates));  // the first is the start, the last the finish
inline constexpr float kGateRadius = 10, kGrid = 26, kRaceCountdown = 12, kRaceTime = 300;

// ---- matches in the ball court ----

inline constexpr int kMatchGoals = 5;
inline constexpr float kMatchTime = 240, kMatchCountdown = 5;

// ---- out of the sky ----

enum class Event : std::uint8_t { none, meteors, flare, quake };
enum class Stage : std::uint8_t { none, warning, on };
inline constexpr float kBlast = 9;              // metres around where a meteor comes down
inline constexpr float kStrikeWarning = 1.7f;   // seconds
inline constexpr float kFlareSuit = 30;         // how far suits reach in a flare. Two hear each other within twice this
enum class Find : std::uint8_t { meteorite = 1, geode, rift };  // a rift is only a place, not something to take
inline constexpr float kPick = 3;

}  // namespace outpost
