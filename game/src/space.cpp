#include "space.h"

#include <world.h>

namespace space {

constexpr float kRing = 20, kRingWide = 1.7f, kRingAt = -19;  // radius, thickness, z

bool push_out(Vec3& at, float radius, Vec3* normal) {
    Vec3 p = at - vec(station::kMiddle);
    if (length(p) > station::kSize + radius) return false;
    bool touched = false;
    const auto out = [&](Vec3 n, float much) {
        p += n * much;
        touched = true;
        if (normal) *normal = n;
    };
    for (const auto& box : station::solids()) {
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
    if (length(p) > most + station::kSize) return most;
    for (const auto& box : station::solids()) {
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
    r.add(model::sample, middle * move({0, 10, 0}) * scale(0.5f), {1, 1, 1}, blink);
}

std::uint8_t Inside::state(station::Use use) const {
    for (int i = 0; i < station::kThingCount; ++i)
        if (station::kThings[i].use == use) return states[static_cast<std::size_t>(i)];
    return 0;
}

void Inside::step(float dt) {
    for (float& t : touched) t = std::min(t + dt, 100.0f);
    // On from where the server said, and gently back to that.
    ball_told += ball_speed * dt;
    const auto& court = station::kRooms[station::kCourt];
    const Vec3 middle = vec(station::at(court.middle)), room = vec(court.half) - Vec3{station::kBallSize, station::kBallSize, station::kBallSize};
    const auto in = [](float v, float from, float half) { return std::clamp(v, from - half, from + half); };
    ball_told = {in(ball_told.x, middle.x, room.x), in(ball_told.y, middle.y, room.y), in(ball_told.z, middle.z, room.z)};
    ball = length(ball_told - ball) > 6 ? ball_told : mix(ball, ball_told, ease(14, dt));
    if (const float fast = length(ball_speed); fast > 0.05f) ball_turned = unit_turn(around(normalize(cross({0.2f, 1, 0.1f}, ball_speed)), fast * dt / station::kBallSize) * ball_turned);
}

void Inside::draw(Renderer& r, float time) const {
    using station::Use;
    const Mat4 middle = move(vec(station::kMiddle));
    r.add(model::station_inside, middle, {1, 0.55f, 0.18f});
    const float wave = 0.5f + 0.5f * std::sin(time * 6);
    const auto hue = [](float a) { return Vec3{0.5f + 0.5f * std::sin(a), 0.5f + 0.5f * std::sin(a + 2.1f), 0.5f + 0.5f * std::sin(a + 4.2f)}; };
    const int mode = state(Use::lights);
    const bool alarm = state(Use::alarm);
    const auto light = [&](float turn) {
        if (alarm) return Vec3{0.25f + wave, 0.05f, 0.03f};
        return mode == 0 ? Vec3{1, 0.95f, 0.86f} : mode == 1 ? Vec3{0.12f, 0.17f, 0.34f} : hue(time * 1.6f + turn);
    };
    r.add(model::station_lights, middle, light(0), mode == 1 && !alarm ? 0.5f : 1.0f);
    for (int i = 0; i < static_cast<int>(std::size(station::kRooms)); ++i) {
        const auto& room = station::kRooms[i];
        const Vec3 at = vec(station::at(room.middle)) + Vec3{0, room.half.y * 0.6f, 0};
        const float size = room.half.x * room.half.y * room.half.z;
        r.add(Lamp{at, {}, -2, size > 700 ? 2.3f : room.along < 0 && size > 50 ? 1.6f : 0.7f, light(static_cast<float>(i) * 1.3f)});
    }
    const Vec3 blue{0.35f, 0.75f, 1}, warm{1, 0.75f, 0.35f}, green{0.4f, 1, 0.55f}, red{1, 0.18f, 0.1f};
    for (int i = 0; i < station::kThingCount; ++i) {
        const auto& thing = station::kThings[i];
        const Vec3 at = vec(station::at(thing.at));
        const int now = states[static_cast<std::size_t>(i)];
        const float since = touched[static_cast<std::size_t>(i)], fresh = std::exp(-since * 3);
        const auto knob = [&](Vec3 where, float size, Vec3 colour, float glow) { r.add(model::globe, move(where) * scale(size), colour, glow); };
        switch (thing.use) {
            case Use::lights: knob(at, 0.13f, now == 2 ? hue(time * 1.6f) : now ? blue : warm, 1.5f); break;
            case Use::alarm: r.add(model::globe, move(at) * scale({0.26f, now ? 0.1f : 0.17f, 0.26f}), red, now ? 3 + 3 * wave : 1.2f); break;
            case Use::music: knob(at + Vec3{0, 1.45f, -0.5f}, 0.2f, now ? hue(time * 3) : warm, now ? 2.5f : 0.6f); break;
            case Use::food:
                knob(at + Vec3{0.65f, 0.6f, 0}, 0.07f, since < 1.2f ? warm : green, 2);
                if (since < 9) {  // the dish, drifting out into the room
                    const float t = std::min(1.0f, since) + since * 0.12f, small = std::min(1.0f, (9 - since) * 1.5f);
                    r.add(model::berries, move(at + Vec3{0.12f * std::sin(since), 0.25f * since * 0.3f, -0.2f - t * 1.4f + 1.8f * t}) * turn_y(since) * turn_x(since * 0.7f) * scale(0.75f * small), {1, 1, 1}, 1);
                }
                break;
            case Use::water: {
                const float shake = 0.05f + 0.22f * std::exp(-since * 0.8f);
                const Vec3 bob{0.25f * std::sin(time * 0.31f), 0.2f * std::sin(time * 0.43f), 0.2f * std::sin(time * 0.27f)};
                r.add(model::globe, move(at + bob) * turn_y(time * 0.2f) * turn_z(time * 0.13f) * scale({1 + shake * std::sin(time * 5), 1 + shake * std::sin(time * 5 + 2.1f), 1 + shake * std::sin(time * 5 + 4.2f)}), {0.16f, 0.5f, 0.85f}, 0.3f);
                for (int k = 0; k < 5; ++k) {
                    const float a = time * (0.3f + 0.05f * static_cast<float>(k)) + static_cast<float>(k) * 1.26f, far = 1.55f + 0.2f * std::sin(time + static_cast<float>(k)) + fresh * 1.2f;
                    knob(at + bob + Vec3{far * std::cos(a), 0.6f * std::sin(a * 1.7f), far * std::sin(a)}, 0.07f + 0.02f * static_cast<float>(k), {0.16f, 0.5f, 0.85f}, 0.4f);
                }
                break;
            }
            case Use::plant: {
                const float grown = (now == 0 ? 0.22f : now == 1 ? 0.55f : 1.0f) * (1 + 0.15f * fresh * std::sin(since * 14));
                const Mat4 place = move(at - Vec3{0, 0.35f, 0}) * turn_y(static_cast<float>(i) * 1.9f + 0.04f * std::sin(time + static_cast<float>(i)));
                r.add(model::plant, place * scale(grown));
                if (now == 3) r.add(model::berries, place * move({0, 0.32f, 0}), {1, 1, 1}, 1);
                break;
            }
            case Use::bell: r.add(model::bell, move(at + Vec3{0, 0, 0.03f * fresh * std::sin(since * 40)}) * scale({1, 1.2f - 0.13f * static_cast<float>(thing.which), 1}), hue(static_cast<float>(thing.which) * 1.1f), 0.3f + 5 * fresh); break;
            case Use::log: r.add(model::globe, move(at) * scale({0.4f, 0.26f, 0.05f}), blue, 0.8f + 2 * fresh); break;
            case Use::hologram: {
                const Vec3 up = at + Vec3{0, 2.4f, 0};
                if (now) r.add(Beam{at - Vec3{0, 1.5f, 0}, 2.2f, 2.4f, blue, 0.25f});
                if (now == 1) {
                    const Mat4 turning = move(up) * turn_z(0.1f) * turn_y(time * 0.25f);
                    r.add(model::moon_ball, turning * scale(1.25f), {0.55f, 0.8f, 1}, 1);
                    r.add(model::globe, move(up + Vec3{1.75f * std::cos(time * 0.8f), 0.5f * std::sin(time * 0.8f), 1.75f * std::sin(time * 0.8f)}) * scale(0.06f), {1, 0.6f, 0.2f}, 4);
                } else if (now == 2) {
                    knob(up, 0.36f, {1, 0.75f, 0.25f}, 3);
                    constexpr Vec3 colours[] = {{0.7f, 0.6f, 0.5f}, {1, 0.8f, 0.5f}, {0.25f, 0.55f, 1}, {1, 0.35f, 0.2f}, {0.9f, 0.7f, 0.5f}, {0.95f, 0.85f, 0.55f}, {0.5f, 0.9f, 0.95f}, {0.3f, 0.4f, 1}};
                    constexpr float sizes[] = {0.05f, 0.08f, 0.085f, 0.06f, 0.2f, 0.16f, 0.12f, 0.12f};
                    for (int k = 0; k < 8; ++k) {
                        const float far = 0.6f + 0.27f * static_cast<float>(k), a = time * 1.4f / std::pow(far, 1.5f) + static_cast<float>(k) * 2.1f;
                        const Vec3 planet = up + Vec3{far * std::cos(a), 0.12f * std::sin(a) * far, far * std::sin(a)};
                        knob(planet, sizes[k], colours[k], 1.6f);
                        if (k == 5) r.add(model::station_hoop, move(planet) * turn_x(1.2f) * scale(0.16f), colours[k], 1.2f);
                    }
                }
                break;
            }
            case Use::match: knob(at, 0.16f, playing ? green : warm, playing ? 3 : 1 + wave); break;
            case Use::telescope: break;
        }
    }
    r.add(model::court_ball, move(ball) * turn(ball_turned) * scale(station::kBallSize), {1, 0.45f, 0.12f});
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
    ground_hit = false;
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
        // Not along the ground but into it, which for a mountain is mostly forwards.
        const Vec3 out = normalize({world::height(at.x - 3, at.z) - world::height(at.x + 3, at.z), 6, world::height(at.x, at.z - 3) - world::height(at.x, at.z + 3)});
        if (const float into = -dot(velocity, out); into > 0) {
            if (into > 6) hit = std::max(hit, into), ground_hit = true;
            velocity += out * (into * (into > 6 ? 1.3f : 1.0f));
        }
        at.y = floor;
        const float hold = std::exp(-4 * dt);
        velocity.x *= hold, velocity.z *= hold;
        // Standing up again, whatever happened.
        if (!c.up && forward <= 0) turned = blend(turned, around({0, 1, 0}, 0) * around({1, 0, 0}, kPi / 2), ease(3, dt));
    }
    at.y = std::min(at.y, 2300.0f);
    if (const float far = std::hypot(at.x, at.z); far > world::kFlight) at.x *= world::kFlight / far, at.z *= world::kFlight / far;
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
