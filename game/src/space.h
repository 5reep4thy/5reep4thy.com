#pragma once

#include "renderer.h"

#include <station.h>

// The station, and what flies to it.
namespace space {

inline Vec3 vec(station::Spot s) { return {s.x, s.y, s.z}; }
// Pushes a ball out of the station. True if it touched, and `normal` says from where.
bool push_out(Vec3& at, float radius, Vec3* normal = nullptr);
// How far along `ahead` the station is, or `most`.
float reach(Vec3 from, Vec3 ahead, float most);
void draw(Renderer& renderer, float time);

}  // namespace space

struct Rocket {
    Vec3 at, velocity;
    Quat turned;
    float burn = 0;     // how hard the engine works, from 0 to 1
    float puffing = 0;  // the small thrusters
    int docked = 0;

    struct Controls {
        float forward, right;
        bool up, down;
        float yaw, pitch;  // where the pilot looks
    };
    struct Docking {
        float distance = -1, closing = 0, angle = 0, side = 0;  // of the nearest free port, if one is near
    };
    // Flies it, for its pilot only. Returns how hard it hit something, in m/s.
    float fly(const Controls& controls, float dt);
    Vec3 nose() const { return rotate(turned, {0, 0, -1}); }
    float altitude() const;
    Docking docking(int taken) const;  // taken: a bit for each port
    void draw(Renderer& renderer, float time) const;
};
