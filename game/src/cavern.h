#pragma once

#include "renderer.h"

#include <cave.h>

#include <array>
#include <cstdint>

// The tunnels as the player sees them: the lifts, posts, crystals and the door, and a chart of
// where this player and those in touch have been with a light.
class Cavern {
public:
    static constexpr int kCell = 3, kAcross = static_cast<int>(cave::kWide) / kCell, kDown = static_cast<int>(cave::kLong) / kCell;

    bool blocked(Vec3 p) const;  // in the rock or the shut door
    float reach(Vec3 from, Vec3 way, float most) const;
    static Vec3 on_floor(const cave::Thing& t, float up = 0);

    void step(float dt) { door_ += (open - door_) * std::min(1.0f, dt * 12); }
    void draw(Renderer& renderer, float time) const;
    static void draw_heads(Renderer& renderer);  // the lifts, as they stand on the surface

    void see(Vec3 from, bool lit);
    void forget() { chart.fill(0); }

    std::array<std::uint8_t, cave::kThingCount> states{};
    bool open = false;
    std::array<std::uint8_t, kAcross * kDown> chart{};  // 1 where it is known that one can walk

private:
    float door_ = 0;
};
