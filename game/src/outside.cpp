#include "outside.h"

using outpost::Find;
using outpost::Part;
using outpost::Stage;

namespace {

constexpr Vec3 kFire{1, 0.5f, 0.18f}, kGreen{0.3f, 1, 0.5f}, kRed{1, 0.2f, 0.1f}, kBlue{0.4f, 0.75f, 1};
constexpr Vec3 kFalls{0.42f, 0.84f, 0.34f};  // where meteors come from
constexpr float kFallSpeed = 190;

float chance() {
    static std::uint32_t n = 0;
    return world::unit(world::hash(static_cast<std::int32_t>(++n), 4, 31));
}
Vec3 ground(float x, float z, float up = 0) { return {x, world::height(x, z) + up, z}; }

void blast(Renderer& r, Vec3 at) {
    for (int i = 0; i < 160; ++i) {  // a cone of dust and grit
        const float a = chance() * 2 * kPi, out = 1.5f + 6 * chance(), up = out * (0.5f + 0.5f * chance());
        r.add(Puff{at + Vec3{0, 0.1f, 0}, {out * std::cos(a), up, out * std::sin(a)}, 0.04f + 0.09f * chance(), 0.07f, 4.5f, {0.62f, 0.6f, 0.56f}, 0.4f});
    }
    for (int i = 0; i < 24; ++i) {
        const float a = chance() * 2 * kPi, out = 5 * chance();
        r.add(Puff{at + Vec3{0, 0.4f, 0}, {out * std::cos(a), 5 * chance(), out * std::sin(a)}, 0.7f, 3.5f, 0.45f + 0.3f * chance(), {5, 2.6f, 1.0f}, 0.5f});
    }
}

}  // namespace

float Outside::time(double now) const {
    if (told_at < 0) return told;
    const double t = static_cast<double>(told) + (now - told_at) / static_cast<double>(world::kDay);
    return static_cast<float>(t - std::floor(t));
}

bool Outside::in_room(Vec3 at) const {
    for (const auto& [number, p] : parts)
        if (p.kind == Part::room && std::hypot(p.at.x - at.x, p.at.z - at.z) < outpost::kRoomAir) return true;
    return false;
}

int Outside::next_gate(int id) const {
    if (race != Stage::on) return -1;
    for (const auto& r : racers)
        if (r.id == id && !r.ms) return std::min(r.gates, outpost::kGateCount - 1);
    return -1;
}

void Outside::settle(Scenery& scenery) const {
    std::vector<Solid> solids;
    std::vector<Vec3> clear;
    for (const auto& [number, p] : parts) {
        clear.push_back({p.at.x, outpost::part(p.kind).radius + 0.8f, p.at.z});
        const auto solid = [&](float radius, float top) { solids.push_back({p.at.x, p.at.z, radius, p.at.y + top}); };
        switch (p.kind) {
            case Part::room:
                solid(5.0f, 0.11f);
                for (int i = 0; i < 6; ++i) {
                    const Vec3 at = p.at + rotate(around({0, 1, 0}, p.yaw), {4.7f * std::cos((static_cast<float>(i) - 1) * kPi / 3), 0, 4.7f * std::sin((static_cast<float>(i) - 1) * kPi / 3)});
                    solids.push_back({at.x, at.z, 0.3f, p.at.y + 3.4f});
                }
                break;
            case Part::light: solid(0.15f, 3.5f); break;
            case Part::turret: solid(0.95f, 1.9f); break;
            case Part::antenna: solid(1.0f, 8.5f); break;
        }
    }
    scenery.set_built(std::move(solids), std::move(clear));
}

float Outside::step(Renderer& r, Vec3 me, double now, float dt) {
    shake = std::max(0.0f, shake - dt * 1.4f);
    if (event == outpost::Event::quake && stage == Stage::on) shake = std::max(shake, 0.45f);
    std::erase_if(marks, [&](const Mark& m) { return now > m.until; });
    std::erase_if(ropes, [&](const Rope& m) { return now > m.until; });
    std::erase_if(pulses, [&](const Pulse& m) { return now - m.since > 1.6; });
    float nearest = -1;
    std::erase_if(strikes, [&](const Strike& s) {
        if (now < s.lands) return false;
        const float far = length(s.at - me);
        if (far < 700 && !r.underground()) blast(r, s.at);
        shake = std::max(shake, 1.1f * std::exp(-far / 28));
        if (nearest < 0 || far < nearest) nearest = far;
        pulses.push_back({s.at, now, kFire, outpost::kBlast * 1.5f});
        return true;
    });
    return nearest;
}

void Outside::draw_part(Renderer& r, const Standing& p, float time, float glow) {
    const Mat4 place = move(p.at) * turn_y(p.yaw);
    const float dark = r.night();
    const bool lit = length(p.at - r.eye()) < 150;
    switch (p.kind) {
        case Part::room:
            r.add(model::shelter, place, {1, 0.5f, 0.16f}, glow);
            if (lit) r.add(Lamp{p.at + Vec3{0, 3.6f, 0}, {}, -2, 1.2f + 2 * dark});
            break;
        case Part::light:
            r.add(model::lamp_post, place * scale(1.3f), {1, 1, 1}, glow * (1 + dark));
            if (lit && dark > 0.02f) r.add(Lamp{p.at + Vec3{0, 3.8f, 0}, {}, -2, 4 * dark});
            break;
        case Part::turret: {
            const bool busy = std::abs(p.aim - p.yaw) > 0.001f;
            r.add(model::turret, place, kGreen, glow * 1.5f);
            r.add(model::turret_head, move(p.at + Vec3{0, 1.36f, 0}) * turn_y(busy ? p.aim : p.yaw + 0.7f * std::sin(time * 0.5f)), {1, 0.5f, 0.16f}, glow);
            break;
        }
        case Part::antenna: r.add(model::tower, place * scale(0.5f), {1, 0.5f, 0.16f}, glow * (std::fmod(time, 1.6f) < 0.2f ? 4.0f : 0.6f)); break;
    }
}

void Outside::draw(Renderer& r, double now, int my_gate, bool on_wheels) const {
    const auto time = static_cast<float>(std::fmod(now, 1000.0));
    const float pulse = 0.75f + 0.25f * std::sin(time * 4);
    const Vec3 eye = r.eye();
    for (const auto& [number, p] : parts)
        if (length(p.at - eye) < 1500) draw_part(r, p, time);
    for (const auto& f : finds) {
        const float d = length(f.at - eye);
        if (d > 1800) continue;
        if (f.kind == Find::rift) {
            r.add(model::rift, move(f.at) * turn_y(f.at.x), kFire, 1.2f + pulse);
            if (d < 200) r.add(Lamp{f.at + Vec3{0, 1.2f, 0}, {}, -2, 2.5f * pulse, {1, 0.5f, 0.2f}});
            r.add(Beam{f.at, 1.6f + d * 0.012f, 160, kFire, 0.5f * world::smooth(18, 60, d)});
        } else if (f.kind == Find::meteorite) {
            r.add(model::rock3, move(f.at + Vec3{0, 0.12f, 0}) * turn_y(f.at.z) * scale(0.34f), {0.35f, 0.3f, 0.28f}, 0.05f * pulse);
            r.add(model::globe, move(f.at + Vec3{0, 0.1f, 0}) * scale(0.27f), kFire, 2 * pulse);
            r.add(Beam{f.at, 0.35f, 10, kFire, 0.5f});
        } else {
            r.add(model::sample, move(f.at) * turn_y(f.at.x) * scale(1.5f), {0.8f, 0.5f, 1}, 1.6f * pulse);
            r.add(Beam{f.at, 0.35f, 9, {0.8f, 0.5f, 1}, 0.5f});
        }
    }
    for (const auto& s : strikes) {
        const auto left = static_cast<float>(s.lands - now);
        const Vec3 from = normalize(kFalls), at = s.at + from * (left * kFallSpeed);
        r.add(model::ring, move(s.at + Vec3{0, 0.25f, 0}) * scale(outpost::kBlast), kRed, 0.5f + 0.7f * pulse);
        r.add(model::bolt, move(at) * turn(upright(from)) * scale(Vec3{0.45f, 34, 0.45f}), kFire, 5);
        r.add(model::globe, move(at) * scale(0.75f), {1, 0.8f, 0.5f}, 9);
        if (left < 0.5f) r.add(Lamp{at, {}, -2, 30, {1, 0.7f, 0.4f}});
    }
    for (const auto& p : pulses) {
        const auto age = static_cast<float>(now - p.since);
        const float wide = p.reach * (1 - std::exp(-age * 2.6f));
        if (wide > 0.3f) r.add(model::ring, move(p.at + Vec3{0, 0.5f, 0}) * scale(Vec3{wide, 1 + wide * 0.15f, wide}), p.colour, 1.6f * std::max(0.0f, 1 - age / 1.6f));
        if (age < 0.35f && p.reach < 20) r.add(Lamp{p.at + Vec3{0, 1.5f, 0}, {}, -2, 40 * (1 - age / 0.35f), p.colour});
    }
    for (const auto& m : marks)
        if (const float d = length(m.at - eye); d < 2500) r.add(Beam{m.at, 0.5f + d * 0.006f, 18 + d * 0.05f, m.what == outpost::Scanned::alien ? kRed : kBlue, 0.7f});

    // The far side.
    const Vec3 middle = ground(world::kFarX, world::kFarZ);
    if (length(middle - eye) < 2200) {
        const bool power = far[0];
        for (int i = 0; i < outpost::kFarCount; ++i) {
            const auto& t = outpost::kFar[i];
            const auto at = outpost::at(t);
            const bool on = far[static_cast<std::size_t>(i)];
            if (t.kind == outpost::FarKind::dish) {
                const Vec3 top = ground(at.x, at.z, 0);
                r.add(model::globe, move(top + Vec3{1.9f, 1.2f, 0}) * scale(0.16f), on ? kGreen : power ? kFire : kRed, on ? 4 : power ? 3 * pulse : 0.6f);
                if (on) r.add(Beam{top + Vec3{0, 5, 0}, 1.2f, 220, kGreen, 0.35f});
                else if (power) r.add(Beam{top, 1.4f, 60, kFire, 0.5f});
            }
        }
        const Vec3 core = ground(world::kFarX + outpost::kFar[0].x, world::kFarZ + outpost::kFar[0].z, 1.4f);
        r.add(model::globe, move(core) * scale(Vec3{0.34f, 0.5f, 0.34f}), power ? kBlue : kRed, power ? 4 : 0.5f * pulse);
        if (power) {
            r.add(Lamp{middle + Vec3{0, 6, 9}, {}, -2, 7});
            r.add(Lamp{core + Vec3{0, 1.5f, 0}, {}, -2, 3, kBlue});
        }
    }

    // The race course: its start at all times, the rest while it is on.
    for (int i = 0; i < outpost::kGateCount - 1; ++i) {
        const bool mine = i == my_gate || (i == 0 && my_gate == outpost::kGateCount - 1);
        if (i && race == Stage::none) break;
        const auto& g = outpost::kGates[i];
        const auto& next = outpost::kGates[i + 1];
        const auto& before = outpost::kGates[i ? i - 1 : outpost::kGateCount - 2];
        const Vec3 way = normalize({next.x - before.x, 0, next.z - before.z}), side{-way.z, 0, way.x};
        const float d = std::hypot(g.x - eye.x, g.z - eye.z);
        if (d > 1500) continue;
        const Vec3 colour = mine ? kGreen : i ? kBlue : kFire;
        for (const float k : {-8.0f, 8.0f}) {
            const Vec3 at = ground(g.x + side.x * k, g.z + side.z * k);
            r.add(model::pylon, move(at) * scale(Vec3{1, 1.4f, 1}), colour, mine ? 4 * pulse : 0.9f);
            if (mine || (!i && on_wheels)) r.add(Beam{at, 0.8f + d * 0.006f, mine ? 50.0f : 20.0f, colour, 0.8f});
        }
    }
}
