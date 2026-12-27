#include "space.h"

#include <world.h>

namespace space {

constexpr float kRing = 20, kRingWide = 1.7f, kRingAt = -19;  // radius, thickness, z

bool push_out(Vec3& at, float radius, Vec3* normal) {
    Vec3 p = at - vec(station::kMiddle);
    if (length(p) > 80 + radius) return false;
    bool touched = false;
    const auto out = [&](Vec3 n, float much) {
        p += n * much;
        touched = true;
        if (normal) *normal = n;
    };
    for (const auto& box : station::kBoxes) {
        const Vec3 d = p - vec(box.middle), h = vec(box.half);
        const Vec3 near{std::clamp(d.x, -h.x, h.x), std::clamp(d.y, -h.y, h.y), std::clamp(d.z, -h.z, h.z)}, gap = d - near;
        const float far = length(gap);
        if (far >= radius) continue;
        if (far > 1e-4f) {
            out(gap * (1 / far), radius - far);
            continue;
        }
        // Inside: out through the nearest side.
        const float x = h.x - std::abs(d.x), y = h.y - std::abs(d.y), z = h.z - std::abs(d.z);
        if (x <= y && x <= z) out({std::copysign(1.0f, d.x), 0, 0}, x + radius);
        else if (y <= z) out({0, std::copysign(1.0f, d.y), 0}, y + radius);
        else out({0, 0, std::copysign(1.0f, d.z)}, z + radius);
    }
    const float wide = std::hypot(p.x, p.y);
    if (wide > 1) {
        const Vec3 core{p.x / wide * kRing, p.y / wide * kRing, kRingAt}, gap = p - core;
        const float far = length(gap);
        if (far < kRingWide + radius && far > 1e-4f) out(gap * (1 / far), kRingWide + radius - far);
    }
    if (touched) at = p + vec(station::kMiddle);
    return touched;
}

float reach(Vec3 from, Vec3 ahead, float most) {
    const Vec3 p = from - vec(station::kMiddle);
    if (length(p) > most + 80) return most;
    for (const auto& box : station::kBoxes) {
        const Vec3 d = p - vec(box.middle), h = vec(box.half);
        float in = 0, out = most;
        for (const auto [o, a, s] : {std::tuple{d.x, ahead.x, h.x}, {d.y, ahead.y, h.y}, {d.z, ahead.z, h.z}}) {
            if (std::abs(a) < 1e-6f) {
                if (std::abs(o) > s) out = -1;
                continue;
            }
            const float one = (-s - o) / a, two = (s - o) / a;
            in = std::max(in, std::min(one, two)), out = std::min(out, std::max(one, two));
        }
        if (in <= out) most = std::min(most, in);
    }
    return most;
}

void draw(Renderer& r, float time) {
    const Mat4 middle = move(vec(station::kMiddle));
    const float blink = std::fmod(time, 1.4f) < 0.15f ? 5.0f : 0.3f;
    r.add(model::station, middle, {1, 0.55f, 0.18f});
    r.add(model::station_ring, middle * move({0, 0, kRingAt}) * turn_z(std::fmod(time * 0.12f, 2 * kPi)), {1, 0.55f, 0.18f});
    r.add(model::sample, middle * move({0, 9.8f, 0}) * scale(0.5f), {1, 1, 1}, blink);
}

}  // namespace space

float Rocket::altitude() const { return at.y - world::height(at.x, at.z) - station::kTail; }

float Rocket::fly(const Controls& c, float dt) {
    const float up = altitude(), away = length(at - space::vec(station::kMiddle));
    const bool landed = up < 0.3f && length(velocity) < 3;
    // Fast between places, gentle near the station.
    const bool careful = away < 260;
    const float power = careful ? 5.0f : 16.0f, small = careful ? 2.5f : 6.0f;
    // Off the ground and back onto it with the tail down. Otherwise the nose goes where the pilot looks.
    const bool stands = up < 22 || (up < 90 && c.down);
    const Quat want = stands ? around({0, 1, 0}, c.yaw) * around({1, 0, 0}, kPi / 2) : around({0, 1, 0}, c.yaw) * around({1, 0, 0}, c.pitch);
    if (!landed) {
        const float dot = std::min(1.0f, std::abs(turned.x * want.x + turned.y * want.y + turned.z * want.z + turned.w * want.w));
        const float angle = 2 * std::acos(dot);
        if (angle > 1e-3f) turned = blend(turned, want, std::min(ease(2.2f, dt), 1.1f * dt / angle));
    }
    const Vec3 ahead = nose(), side = normalize(cross(ahead, std::abs(ahead.y) > 0.95f ? Vec3{-std::sin(c.yaw), 0, -std::cos(c.yaw)} : Vec3{0, 1, 0}));
    const float forward = stands ? (c.forward > 0 ? c.forward : 0) : c.forward;
    Vec3 push = ahead * (forward * (forward > 0 ? power : small)) + side * (landed ? 0 : c.right * small);
    if (c.up) push.y += landed ? power : small;
    if (c.down) push.y -= small;
    burn = mix(burn, forward > 0 ? forward : c.up && (landed || stands) ? 0.6f : 0, ease(9, dt));
    puffing = mix(puffing, !landed && (std::abs(c.right) > 0.1f || c.forward < -0.1f || c.up || c.down) ? 1 : 0, ease(12, dt));
    velocity += push * dt;
    // The flight computer cancels the Moon's pull, and slows down whatever nobody asked for.
    const bool idle = std::abs(c.forward) < 0.05f && std::abs(c.right) < 0.05f && !c.up && !c.down;
    velocity = velocity * std::exp(-(careful ? (idle ? 0.35f : 0.12f) : (idle ? 0.5f : 0.14f)) * dt);
    float most = 115;
    if (away < 700) most = std::min(most, std::max(5.0f, (away - 30) * 0.18f));
    if (velocity.y < 0 && up < 150) velocity.y = std::max(velocity.y, mix(velocity.y, -2.5f - up * 0.25f, ease(3, dt)));
    if (const float fast = length(velocity); fast > most) velocity = velocity * mix(1, most / fast, ease(1.6f, dt));
    at += velocity * dt;

    float hit = 0;
    for (const float along : {station::kNose - 0.7f, 1.5f, -1.7f, -3.9f}) {
        const Vec3 before = at + ahead * along;
        Vec3 p = before, normal;
        if (!space::push_out(p, along > 3 ? 0.7f : 1.3f, &normal)) continue;
        at += p - before;
        const float into = -dot(velocity, normal);
        if (into > 0) velocity += normal * (into * 1.3f), hit = std::max(hit, into);
    }
    // Lying over, less of it is under the middle.
    const float under = mix(1.6f, station::kTail, std::abs(ahead.y)) + 0.15f, floor = world::height(at.x, at.z) + under;
    if (at.y <= floor) {
        if (velocity.y < -6) hit = std::max(hit, -velocity.y);
        at.y = floor;
        velocity.y = std::max(velocity.y, 0.0f);
        const float hold = std::exp(-4 * dt);
        velocity.x *= hold, velocity.z *= hold;
        // Standing up again, whatever happened.
        if (!c.up && forward <= 0) turned = blend(turned, around({0, 1, 0}, 0) * around({1, 0, 0}, kPi / 2), ease(3, dt));
    }
    at.y = std::min(at.y, 2300.0f);
    if (const float far = std::hypot(at.x, at.z); far > world::kRadius) at.x *= world::kRadius / far, at.z *= world::kRadius / far;
    return hit;
}

Rocket::Docking Rocket::docking(int taken) const {
    Docking best;
    if (docked) return best;
    const Vec3 tip = at + nose() * station::kNose;
    for (int i = 0; i < station::kPortCount; ++i) {
        if (taken >> i & 1) continue;
        const Vec3 gap = tip - space::vec(station::at(station::kPorts[i]));
        const float far = length(gap);
        if (far > 260 || (best.distance >= 0 && far > best.distance)) continue;
        best = {far, -dot(velocity, normalize(gap)), std::acos(std::clamp(-nose().z, -1.0f, 1.0f)), std::hypot(gap.x, gap.y)};
    }
    return best;
}

void Rocket::draw(Renderer& r, float time) const {
    static std::uint32_t n = 0;
    const auto chance = [] { return world::unit(world::hash(static_cast<int>(++n), 3, 7)); };
    r.add(model::rocket, move(at) * turn(turned), {1, 0.45f, 0.12f});
    const Vec3 ahead = nose(), tail = at - ahead * 4.7f;
    const auto spread = [&](float much) { return Vec3{(chance() - 0.5f) * much, (chance() - 0.5f) * much, (chance() - 0.5f) * much}; };
    if (burn > 0.05f) {
        const Vec3 out = velocity - ahead * 26;
        for (int i = 0; i < 12; ++i)
            r.add(Puff{tail + (out - velocity) * (static_cast<float>(i) / 720) + spread(0.5f), out + spread(5), 0.32f, 2.2f, 0.16f + 0.18f * chance() * burn, {3.4f * burn, 1.9f * burn, 0.9f * burn}, 0.2f, 0, false});
        r.add(Lamp{tail, -ahead, 0.3f, 10 * burn * (0.85f + 0.15f * std::sin(time * 60))});
        const float ground = world::height(tail.x, tail.z), gap = tail.y - ground;
        if (gap < 30)
            for (int i = 0; i < 4; ++i) {
                const float angle = chance() * 2 * kPi, fast = (4 + 9 * chance()) * burn;
                r.add(Puff{{tail.x + std::cos(angle), ground + 0.1f, tail.z + std::sin(angle)}, {fast * std::cos(angle), 0.8f + 2 * chance(), fast * std::sin(angle)}, 0.3f, 0.7f, 2.6f, {0.62f, 0.6f, 0.56f}, 0.25f});
            }
    }
    if (puffing > 0.1f)
        for (int i = 0; i < 4; ++i) {
            const Vec3 side = rotate(turned, {i % 2 ? 1.35f : -1.35f, i / 2 ? 0.4f : -0.4f, -2});
            r.add(Puff{at + side, velocity + rotate(turned, {i % 2 ? 7.0f : -7.0f, 0, 0}) + spread(2), 0.06f, 1.4f, 0.25f, {0.8f, 0.9f, 1}, 0.12f * puffing, 0, false});
        }
}
