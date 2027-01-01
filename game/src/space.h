#pragma once

#include "renderer.h"

#include <station.h>

#include <array>

// The station, and what flies to it.
namespace space {

inline Vec3 vec(station::Spot s) { return {s.x, s.y, s.z}; }
// Pushes a ball out of the station. True if it touched, and `normal` says from where.
bool push_out(Vec3& at, float radius, Vec3* normal = nullptr);
// How far along `ahead` the station is, or `most`.
float reach(Vec3 from, Vec3 ahead, float most);
void draw(Renderer& renderer, float time);

// What can change inside, as the server last said, and how it moves here in between.
struct Inside {
    std::array<std::uint8_t, station::kThingCount> states{};
    std::array<float, station::kThingCount> touched{};  // seconds since someone used it
    Vec3 ball, ball_speed, ball_told;
    Quat ball_turned;
    bool playing = false;  // a match in the ball court

    Inside() { touched.fill(100), ball = ball_told = vec(station::at(station::kRooms[station::kCourt].middle)); }
    void step(float dt);
    void draw(Renderer& renderer, float time) const;
    std::uint8_t state(station::Use use) const;
};

}  // namespace space

struct Rocket {
    Vec3 at, velocity;
    Quat turned;
    float burn = 0;     // how hard the engine works, from 0 to 1
    float puffing = 0;  // the small thrusters
    int docked = 0;
    bool ground_hit = false;  // that the last hit was against the ground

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
