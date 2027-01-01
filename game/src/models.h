#pragma once

#include "gl.h"

#include <cstdint>
#include <vector>

// Everything that is not terrain, built from simple shapes when the game starts.

struct MeshVertex {
    float x, y, z;
    std::int8_t nx, ny, nz, unused = 0;
    std::uint8_t r, g, b, glow;                   // the colour as on a screen
    std::uint8_t metal, rough, tint, rock;        // tint: takes the colour of whoever it belongs to
};

struct Paint {
    float r = 0.8f, g = 0.8f, b = 0.8f;
    float metal = 0, rough = 0.6f, glow = 0;
    bool tint = false, rock = false;
};

class Shape {
public:
    Mat4 at;       // where the next parts go
    Paint paint;

    Shape& put(const Mat4& place) { at = place; return *this; }
    Shape& with(const Paint& p) { paint = p; return *this; }

    void ball(Vec3 radius, int around = 20, float squareness = 1);  // under 1 bulges towards a box
    void box(Vec3 half, float bevel = 0.02f);
    // Along y from 0 to `height`, with these radii at the two ends.
    void tube(float bottom, float top, float height, int around = 16, bool caps = true);
    void capsule(float radius, float height, int around = 14);
    void ring(float radius, float thickness, int around = 32, int across = 10);
    void dish(float radius, float depth, int around = 28);
    void stone(std::uint32_t seed, int detail, float roughness);
    void beam(Vec3 from, Vec3 to, float radius, int around = 8);
    void cloth(float width, float top, float bottom);  // hangs from y = 0 along x, in folds
    static float fold(float x) { return 0.07f * x * std::sin(x * 2.6f + 0.6f) * 0.6f; }  // how far out it is there
    void rock_faces();  // of the tunnels: floor, walls and roof
    // Something thin on such a cloth, on both sides and following its folds: place(u, v) gives the
    // point on the flat cloth, for u from -1 to 1 and v from 0 to 1.
    template <class F>
    void sew(int across, int along, float above, F place);

    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;

private:
    int vertex(Vec3 position, Vec3 normal);
    // A grid of points wrapped around, given by a function of (u, v) from 0 to 1.
    template <class F>
    void sheet(int across, int along, F surface);
};

namespace model {
enum Id {
    torso, helmet, upper_arm, lower_arm, thigh, shin,       // an astronaut
    rover, wheel, cargo,
    rock1, rock2, rock3, pebble,
    ring, sample, mast, sensor, pod,                        // tasks
    hab, airlock, solar, greenhouse, tower, tank, pad, garage, observatory, lamp_post,  // the base
    flag,
    laser, sleeve, wrist_computer,                           // the player's own, seen from close by
    gun, bolt, stalker, stalker_leg, stalker_shin, mite, nest,  // fighting; a bolt is 1 long and 1 across
    generator, drill, terminal, pylon, cell, reactor, breaker, crate,  // more tasks
    rocket, station, station_ring, station_inside, station_lights,
    globe, moon_ball, court_ball, station_hoop, plant, berries, bell,  // what moves in there
    cavern, lift, post, slab,                                // the tunnels
    lander, probe, monolith, crystals, wreck, old_dish, arch, columns, mirror, buried, lookout, giant,  // landmarks
    shelter, turret, turret_head, rack, rift, hook,     // what people build, and the tools
    count
};
Shape build(Id id);
}  // namespace model
