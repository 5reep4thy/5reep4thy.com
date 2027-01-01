#include "cavern.h"

#include <world.h>

#include <deque>
#include <vector>

bool Cavern::blocked(Vec3 p) const {
    if (!open && cave::past_door(p.x, p.z) != 0) return true;
    const auto here = cave::at(p.x, p.z);
    return here.inside < 0.3f || p.y < here.floor + 0.2f || p.y > here.roof - 0.2f;
}

float Cavern::reach(Vec3 from, Vec3 way, float most) const {
    float d = 0.3f;
    while (d < most && !blocked(from + way * d)) d += 0.3f;
    return std::min(d, most);
}

Vec3 Cavern::on_floor(const cave::Thing& t, float up) {
    const auto at = cave::place(t);
    return {at.x, cave::at(at.x, at.z).floor + up, at.z};
}

void Cavern::draw_heads(Renderer& r) {
    for (const auto& t : cave::kThings) {
        if (t.kind != cave::Kind::lift) continue;
        const auto at = cave::place(t);
        const Vec3 head{at.x, world::height(at.x, at.z), at.z};
        if (length(head - r.eye()) > 1500) continue;
        r.add(model::lift, move(head), {1, 0.72f, 0.35f}, 1.2f);
        if (length(head - r.eye()) < 60) r.add(Lamp{head + Vec3{0, 3, 0}, {}, -2, 1.2f, {1, 0.8f, 0.5f}});
    }
}

void Cavern::draw(Renderer& r, float time) const {
    r.add(model::cavern, move({cave::kStart.x, cave::kDeep, cave::kStart.z}));
    // Loose rock along the walls.
    struct Stone {
        Mat4 place;
        Vec3 at;
        int shape;
    };
    static const std::vector<Stone> stones = [] {
        std::vector<Stone> out;
        for (int i = 0; i < 9000 && out.size() < 420; ++i) {
            const auto any = [i](int k) { return world::unit(world::hash(i, k, 71)); };
            const float x = cave::kWest + any(1) * cave::kWide, z = cave::kNorth + any(2) * cave::kLong;
            const auto here = cave::at(x, z);
            if (here.inside < 0.2f || here.inside > 1.4f) continue;
            const float size = 0.18f + 0.5f * any(3) * any(4);
            const bool hangs = any(5) < 0.3f;
            const Vec3 at{x, hangs ? here.roof + 0.1f : here.floor + size * 0.2f, z};
            out.push_back({move(at) * turn_y(any(6) * 6.28f) * scale(hangs ? Vec3{size * 0.5f, size * 2, size * 0.5f} : Vec3{size, size, size}), at, i % 3});
        }
        return out;
    }();
    for (const auto& s : stones)
        if (length(s.at - r.eye()) < 45) r.add(static_cast<model::Id>(model::rock1 + s.shape), s.place);

    const float pulse = 0.75f + 0.25f * std::sin(time * 2.2f);
    for (int i = 0; i < cave::kThingCount; ++i) {
        const auto& t = cave::kThings[i];
        const Vec3 at = on_floor(t);
        if (length(at - r.eye()) > 130) continue;
        const bool on = states[static_cast<std::size_t>(i)];
        switch (t.kind) {
            case cave::Kind::lift:
                r.add(model::lift, move(at), {1, 0.72f, 0.35f}, 1.5f);
                r.add(Lamp{at + Vec3{0, 3, 0}, {}, -2, 2.2f, {1, 0.8f, 0.5f}});
                break;
            case cave::Kind::post:
                r.add(model::post, move(at) * turn_y(t.x), on ? Vec3{0.55f, 0.85f, 1} : Vec3{1, 0.25f, 0.1f}, on ? 3.0f : 0.25f * pulse);
                if (on) r.add(Lamp{at + Vec3{0, 2.6f, 0}, {}, -2, 3.2f, {0.75f, 0.9f, 1}});
                break;
            case cave::Kind::crystal:
                if (on) break;
                r.add(model::sample, move(at) * turn_y(t.z) * scale(1.7f), {0.35f, 1, 0.8f}, pulse * 0.7f);
                r.add(Lamp{at + Vec3{0, 0.8f, 0}, {}, -2, 0.5f, {0.3f, 1, 0.75f}});
                break;
            case cave::Kind::heart:
                r.add(model::sample, move(at) * scale(Vec3{5, 7, 5}), {1, 0.35f, 0.6f}, on ? 1.6f * pulse : 0.35f * pulse);
                r.add(Lamp{at + Vec3{0, 3, 1.5f}, {}, -2, on ? 3.5f * pulse : 0.8f, {1, 0.35f, 0.55f}});
                break;
        }
    }
    const Vec3 door{cave::kDoor.x, cave::at(cave::kDoor.x, cave::kDoor.z).floor, cave::kDoor.z};
    if (length(door - r.eye()) > 130) return;
    const float turned = std::atan2(cave::kThrough.x, cave::kThrough.z);
    const Vec3 light = open ? Vec3{0.3f, 1, 0.5f} : Vec3{1, 0.25f, 0.1f};
    r.add(model::slab, move(door + Vec3{0, door_ * -8.2f, 0}) * turn_y(turned), light, 1.5f);
    for (const auto& plate : cave::kPlates) {
        const Vec3 at{plate.x, cave::at(plate.x, plate.z).floor + 0.12f, plate.z};
        r.add(model::ring, move(at) * scale(cave::kPlate), light, 0.8f + pulse);
        r.add(Lamp{at + Vec3{0, 0.7f, 0}, {}, -2, 0.35f, light});
    }
}

// Along the floor, not through the rock.
void Cavern::see(Vec3 from, bool lit) {
    const int sx = static_cast<int>((from.x - cave::kWest) / kCell), sz = static_cast<int>((from.z - cave::kNorth) / kCell), most = lit ? 5 : 1;
    struct Step {
        int x, z, far;
    };
    std::deque<Step> next{{sx, sz, 0}};
    std::array<std::uint8_t, 13 * 13> seen{};
    while (!next.empty()) {
        const auto [x, z, far] = next.front();
        next.pop_front();
        if (x < 0 || z < 0 || x >= kAcross || z >= kDown) continue;
        auto& before = seen[static_cast<std::size_t>((z - sz + 6) * 13 + x - sx + 6)];
        if (std::exchange(before, 1)) continue;
        const float px = cave::kWest + (static_cast<float>(x) + 0.5f) * kCell, pz = cave::kNorth + (static_cast<float>(z) + 0.5f) * kCell;
        auto& known = chart[static_cast<std::size_t>(z * kAcross + x)];
        if (!known && far && cave::at(px, pz).inside < 0.8f) continue;
        known = 1;
        // Nobody sees through the closed door.
        if (far == most || (far && !open && cave::distance({px, pz}, cave::kDoor) < 2.5f)) continue;
        for (const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) next.push_back({x + dx, z + dz, far + 1});
    }
}
