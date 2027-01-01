#pragma once

#include "store.h"

#include <array>
#include <cstdint>

// What the Moon game counts for each player, and the achievements that follow from it. An
// achievement is not stored: whoever's count reaches its goal has it.
namespace moon_stats {

// Kept in the database, so never renumber these.
enum class Stat {
    landmarks = 0,  // not counted itself: the players table says which were found
    tasks = 1,
    samples,
    kills,
    brutes,
    nests,
    revives,
    dockings,
    orbit_tasks,
    apart_tasks,  // the missions for two places at once
    shifts,
    metres,       // at the wheel of a rover
    descents,     // into the tunnels
    crystals,
    hearts,       // visits to the one down there
};

struct Achievement {
    Stat stat;
    std::int64_t goal;
    const char* name;
    const char* how;
};
inline constexpr std::array kAchievements{
    Achievement{Stat::tasks, 1, "First shift", "Finish a task"},
    Achievement{Stat::tasks, 25, "Reliable hands", "Finish 25 tasks"},
    Achievement{Stat::tasks, 100, "Backbone of the base", "Finish 100 tasks"},
    Achievement{Stat::apart_tasks, 1, "Long distance call", "Finish a mission with someone at another site"},
    Achievement{Stat::apart_tasks, 10, "Same wavelength", "Finish 10 missions with someone at another site"},
    Achievement{Stat::shifts, 1, "On schedule", "Be there when a shift reaches its goal"},
    Achievement{Stat::samples, 50, "Rock collector", "Bring in 50 samples, cells or crates"},
    Achievement{Stat::landmarks, 4, "Surveyor", "Find 4 landmarks"},
    Achievement{Stat::landmarks, 12, "Cartographer", "Find all 12 landmarks"},
    Achievement{Stat::metres, 20'000, "Road trip", "Drive a rover for 20 km"},
    Achievement{Stat::revives, 1, "Helping hand", "Help someone up"},
    Achievement{Stat::revives, 10, "Field medic", "Help people up 10 times"},
    Achievement{Stat::kills, 1, "First contact", "Shoot an alien"},
    Achievement{Stat::kills, 100, "Pest control", "Shoot 100 aliens"},
    Achievement{Stat::brutes, 5, "Big game", "Shoot 5 brutes"},
    Achievement{Stat::nests, 1, "Nest breaker", "Destroy a nest"},
    Achievement{Stat::dockings, 1, "Soft touch", "Dock a rocket with the station"},
    Achievement{Stat::orbit_tasks, 5, "Station crew", "Finish 5 tasks at the station"},
    Achievement{Stat::descents, 1, "Into the dark", "Take the lift down into the tunnels"},
    Achievement{Stat::crystals, 20, "Glimmer", "Be in touch when 20 crystals are found in the tunnels"},
    Achievement{Stat::hearts, 1, "Heart of the Moon", "Find what is at the end of the tunnels"},
};

inline std::int64_t count(const MoonPlayer& player, const std::map<int, std::int64_t>& stats, Stat stat) {
    if (stat == Stat::landmarks) return __builtin_popcount(player.found);
    const auto it = stats.find(static_cast<int>(stat));
    return it == stats.end() ? 0 : it->second;
}

}  // namespace moon_stats
