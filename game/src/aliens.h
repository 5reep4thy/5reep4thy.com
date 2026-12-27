#pragma once

#include "renderer.h"

#include <protocol.h>

// An alien as it is shown: the server says where it is, and this makes it crawl or fly there.
struct Alien {
    protocol::AlienKind kind{};
    Vec3 at, to;
    float yaw = 0, health = 1, phase = 0, speed = 0, bite = 0, flash = 0;
    bool biting = false, fresh = true;
    double seen = 0;

    void hear(const protocol::AlienState& s, double now);
    void step(float dt);
    void draw(Renderer& renderer, float time) const;
    float size() const;                    // of the ball a laser has to hit
    Vec3 middle() const;
    const char* name() const;
};
