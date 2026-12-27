#include "aliens.h"

#include <world.h>

using protocol::AlienKind;

void Alien::hear(const protocol::AlienState& s, double now) {
    kind = s.kind;
    to = {static_cast<float>(s.x) / 10, static_cast<float>(s.y) / 10, static_cast<float>(s.z) / 10};
    if (kind != AlienKind::mite) to.y = world::height(to.x, to.z);
    const float turned = static_cast<float>(s.yaw) / 256 * 2 * kPi, left = static_cast<float>(s.health) / 255;
    if (fresh || length(to - at) > 25) at = to, yaw = turned;
    if (!fresh && left < health - 0.001f) flash = 1;
    yaw = turn_to(yaw, turned, 0.35f);
    health = left, biting = s.biting, fresh = false, seen = now;
}

void Alien::step(float dt) {
    const Vec3 before = at;
    at = mix(at, to, ease(9, dt));
    if (kind != AlienKind::mite) at.y = world::height(at.x, at.z);
    speed = mix(speed, length(at - before) / std::max(dt, 0.001f), ease(8, dt));
    phase = std::fmod(phase + dt * (1.5f + speed * (kind == AlienKind::brute ? 1.7f : 3)), 2 * kPi);
    bite = mix(bite, biting ? 1 : 0, ease(14, dt));
    flash = std::max(0.0f, flash - dt * 5);
}

float Alien::size() const { return kind == AlienKind::nest ? 3.6f : kind == AlienKind::brute ? 2.1f : 1.15f; }
Vec3 Alien::middle() const {
    return at + Vec3{0, kind == AlienKind::nest ? 1.8f : kind == AlienKind::brute ? 1.5f : kind == AlienKind::stalker ? 0.75f : 0, 0};
}
const char* Alien::name() const {
    return kind == AlienKind::nest ? "Nest" : kind == AlienKind::brute ? "Brute" : kind == AlienKind::stalker ? "Stalker" : "Mite";
}

void Alien::draw(Renderer& r, float time) const {
    const float glow = 1 + flash * 5;
    if (kind == AlienKind::nest) {
        const float beat = 1 + 0.025f * std::sin(time * 2.2f);
        r.add(model::nest, move(at) * scale(Vec3{beat, 2 - beat, beat}), {0.75f, 0.35f, 1}, 0.8f + 0.5f * std::sin(time * 2.2f) + flash * 4);
        return;
    }
    if (kind == AlienKind::mite) {
        const Mat4 body = move(at + Vec3{0, 0.15f * std::sin(phase), 0}) * turn_y(yaw) * turn_z(0.25f * std::sin(phase * 2)) * turn_x(-0.5f * bite);
        r.add(model::mite, body * scale(Vec3{1 + 0.12f * std::sin(phase * 3), 1, 1}), {0.3f, 1, 0.85f}, 1.6f * glow);
        return;
    }
    const float big = kind == AlienKind::brute ? 2.1f : 1;
    const Vec3 eyes = kind == AlienKind::brute ? Vec3{1, 0.25f, 0.1f} : Vec3{0.65f, 1, 0.2f};
    const float up = 0.62f + 0.04f * std::sin(phase * 2) + 0.25f * bite;
    const Vec3 slope = normalize({world::height(at.x - 0.8f, at.z) - world::height(at.x + 0.8f, at.z), 1.6f, world::height(at.x, at.z - 0.8f) - world::height(at.x, at.z + 0.8f)});
    const Mat4 body = move(at) * turn(upright(slope)) * turn_y(yaw) * scale(big) * move({0, up, -0.4f * bite});
    r.add(model::stalker, body * turn_x(0.35f * bite), eyes, 1.6f * glow);
    for (int i = 0; i < 6; ++i) {
        const float side = i % 2 ? 1.0f : -1.0f, row = static_cast<float>(i / 2) - 1;
        // Three legs at a time, like an insect.
        const float at_step = phase + ((i % 2 + i / 2) % 2 ? kPi : 0), walk = std::min(speed / 2, 1.0f);
        const float swing = 0.45f * walk * std::cos(at_step), lift = 0.4f * walk * std::max(0.0f, std::sin(at_step));
        const float front = row < 0 ? bite : 0, rise = 0.65f + lift + 0.5f * front;
        const Mat4 hip = body * move({side * 0.16f, 0.02f, row * 0.26f - 0.05f}) * turn_y((side > 0 ? 0 : kPi) - side * (row * 0.65f + swing + front * -0.5f)) * turn_z(rise);
        r.add(model::stalker_leg, hip);
        r.add(model::stalker_shin, hip * move({0.62f, 0, 0}) * turn_z(-rise - 1.2f + 0.7f * front));
    }
}
