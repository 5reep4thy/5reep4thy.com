#pragma once

#include "renderer.h"
#include "scenery.h"

#include <outpost.h>

#include <array>
#include <cstdint>
#include <map>
#include <vector>

// What goes on outside besides the tasks, as the server last said: the time of day, what falls
// from the sky, what people built, the far side, races and matches.
struct Outside {
    struct Standing {
        outpost::Part kind{};
        Vec3 at;
        float yaw = 0;
        std::uint32_t account = 0;
        float aim = 0;  // of a turret
    };
    struct Lying {
        int number;
        outpost::Find kind;
        Vec3 at;
    };
    struct Strike {
        Vec3 at;
        double lands;
    };
    struct Mark {
        outpost::Scanned what;
        Vec3 at;
        double until;
    };
    struct Rope {
        int who;
        Vec3 to;
        double until;
    };
    struct Pulse {
        Vec3 at;
        double since;
        Vec3 colour;
        float reach;
    };
    struct Racer {
        int id, gates;
        std::uint32_t ms;
    };

    float told = 0.12f;  // the time of day, and when that was
    double told_at = -1;
    outpost::Event event{};
    outpost::Stage stage{}, race{}, match{};
    std::map<int, Standing> parts;
    std::uint32_t stock = 0;
    std::vector<Lying> finds;
    std::vector<Strike> strikes;
    std::vector<Mark> marks;
    std::vector<Rope> ropes;
    std::vector<Pulse> pulses;
    std::array<std::uint8_t, outpost::kFarCount> far{};
    std::vector<Racer> racers;
    float shake = 0;  // from 0 to 1

    float time(double now) const;
    bool in_room(Vec3 at) const;
    int next_gate(int id) const;  // -1 if they are not racing
    void settle(Scenery& scenery) const;  // tells it what is solid

    // Returns how far the nearest meteor that came down just now is, or -1.
    float step(Renderer& renderer, Vec3 me, double now, float dt);
    void draw(Renderer& renderer, double now, int my_gate, bool on_wheels) const;
    static void draw_part(Renderer& renderer, const Standing& part, float time, float glow = 1);
};
