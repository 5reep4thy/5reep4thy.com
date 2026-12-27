#pragma once

#include "renderer.h"
#include "scenery.h"

#include <array>

// People and rovers: how they stand, walk and roll. All of it is worked out from where they
// are and how fast they go, so the same code moves the player and everyone else.

inline constexpr Vec3 kColours[] = {{1.0f, 0.42f, 0.1f}, {0.1f, 0.5f, 1.0f}, {0.95f, 0.16f, 0.14f}, {0.12f, 0.72f, 0.36f},
                                    {1.0f, 0.78f, 0.1f}, {0.62f, 0.3f, 0.95f}, {0.1f, 0.78f, 0.8f}, {1.0f, 0.4f, 0.68f}};

struct Person {
    Vec3 at;
    float yaw = 0, pitch = 0, speed = 0;
    Quat seat;  // which way the rover they sit in is turned
    bool grounded = true, jet = false, lamp = false, waving = false, working = false, seated = false;
    bool orbit = false, down = false, aiming = false;
    int carries = 0;  // 1 a power cell, 2 cargo
    int colour = 0;
    bool headless = false;  // in first person

    // Kept from frame to frame.
    float phase = 0, moving = 0, flying = 0, bent = 0, raised = 0, fallen = 0, aimed = 0;
    int steps = 0;  // how many so far

    void step(float dt, float time);
    void draw(Renderer& renderer, float time, bool own) const;
};

struct Rover {
    static constexpr float kWheelX = 0.98f, kWheelZ = 1.12f, kWheelRadius = 0.385f;
    static constexpr std::array<Vec3, 4> kSeats = {{{-0.36f, 0.42f, -0.4f}, {0.36f, 0.42f, -0.4f}, {-0.36f, 0.42f, 0.74f}, {0.36f, 0.42f, 0.74f}}};

    Vec3 at, velocity, spin;
    Quat turned;
    float speed = 0, steer = 0;
    bool occupied = false, cargo = false;

    // Kept from frame to frame.
    std::array<float, 4> drop{}, rolled_since{};
    float rolled = 0;
    float upside_down = 0;

    Vec3 place(Vec3 local) const { return at + rotate(turned, local); }
    // Drives it. For the person at the wheel only; everyone else is told where it is.
    void drive(Scenery& scenery, float throttle, float steering, bool brake, float dt);
    void step(Renderer& renderer, float dt);  // wheels, tracks and dust
    void draw(Renderer& renderer) const;
};
