#include "scenery.h"

#include <outpost.h>
#include <station.h>
#include <world.h>

namespace {
constexpr Vec3 kOrange{1.0f, 0.5f, 0.16f};
}

Scenery::Scenery() : boulders_{24, 230, 13, 0.14f, 2.3f, 900, {}}, pebbles_{4, 24, 7, 0.018f, 0.1f, 950, {}} {
    const auto part = [&](int level, model::Id id, float x, float z, float yaw = 0, float size = 1) {
        const Vec3 at{x, world::height(x, z), z};
        parts_.push_back({id, move(at) * turn_y(yaw) * scale(size), at, kOrange, level});
    };
    const auto solid = [&](int level, float x, float z, float radius, float top) { solids_.push_back({{x, z, radius, top}, level}); };
    part(1, model::hab, 0, 0);
    solid(1, 0, 0, 5.9f, 5.2f);
    solid(1, 0, 6.2f, 1.45f, 3);
    part(1, model::pad, 0, 34);
    for (const float z : {11.5f, 17.0f, 22.5f})
        for (const float x : {-2.2f, 2.2f}) part(1, model::lamp_post, x, z);
    for (int i = 0; i < 6; ++i) part(1, model::lamp_post, -12.7f + 5 * static_cast<float>(i), 49.5f);
    part(1, model::flag, 9.5f, 12);
    solid(1, 9.5f, 12, 0.3f, 7);
    for (const auto& pad : station::kPads) part(1, model::pad, pad.x, pad.z, 0, 0.55f);
    const auto panel = [&](int level, float x, float z) { part(level, model::solar, x, z); solid(level, x, z, 0.5f, 4); };
    for (const float z : {-20.0f, -12.0f, -4.0f}) panel(1, -27, z);
    part(2, model::tower, 15, -13);
    solid(2, 15, -13, 1.9f, 17);
    part(3, model::airlock, -13.2f, 0, kPi / 2);
    solid(3, -7.5f, 0, 1.3f, 3), solid(3, -9.8f, 0, 1.3f, 3), solid(3, -12, 0, 1.3f, 3);
    part(3, model::greenhouse, -16.2f, 0);
    for (const float z : {-4.0f, 0.0f, 4.0f}) solid(3, -16.2f, z, 3.2f, 3);
    part(4, model::tank, 16, 5);
    solid(4, 14.3f, 5, 1.5f, 3.7f), solid(4, 17.7f, 5, 1.5f, 3.7f);
    for (const float z : {-20.0f, -12.0f, -4.0f}) panel(4, -36, z);
    part(5, model::garage, 26, 34, -kPi / 2);
    for (const float x : {23.0f, 26.0f, 29.0f}) solid(5, x, 30, 0.9f, 3), solid(5, x, 38, 0.9f, 3);
    part(6, model::observatory, 5, -29);
    solid(6, 5, -29, 2.8f, 5);
    part(7, model::hab, 32, -8, -kPi / 2, 0.8f);
    solid(7, 32, -8, 4.8f, 4.2f), solid(7, 27, -8, 1.2f, 2.5f);
    part(8, model::greenhouse, -20, 26, 0.5f);
    for (const float k : {-4.0f, 0.0f, 4.0f}) solid(8, -20 + k * std::sin(0.5f), 26 + k * std::cos(0.5f), 3.2f, 3);
    part(1, model::rack, outpost::kRack.x, outpost::kRack.z, 0.4f);
    solid(1, outpost::kRack.x, outpost::kRack.z, 0.8f, 2);
    // The far side, which someone left long ago.
    const float fx = world::kFarX, fz = world::kFarZ;
    part(1, model::hab, fx, fz, 0, 0.8f);
    solid(1, fx, fz, 4.75f, 4.2f), solid(1, fx, fz + 5, 1.2f, 2.5f);
    part(1, model::pad, fx + outpost::kFarPad.x, fz + outpost::kFarPad.z, 0, 0.9f);
    for (const float x : {-22.0f, -30.0f}) part(1, model::solar, fx + x, fz - 8), solid(1, fx + x, fz - 8, 0.5f, 4);
    part(1, model::wreck, fx + 26, fz + 20, 2.4f);
    solid(1, fx + 26, fz + 20, 1.4f, 1);
    for (const auto& thing : outpost::kFar) {
        const auto p = outpost::at(thing);
        const float h = world::height(p.x, p.z);
        switch (thing.kind) {
            case outpost::FarKind::power: part(1, model::reactor, p.x, p.z, 0, 0.6f), solid(1, p.x, p.z, 1.3f, h + 2); break;
            case outpost::FarKind::dish: part(1, model::old_dish, p.x, p.z, p.x * 0.7f, 0.7f), solid(1, p.x, p.z, 1.7f, h + 5); break;
            case outpost::FarKind::pod: part(1, model::lander, p.x, p.z, 0.6f, 0.6f), solid(1, p.x, p.z, 1.5f, h + 2.4f); break;
            case outpost::FarKind::log: part(1, model::terminal, p.x, p.z), solid(1, p.x, p.z, 0.4f, h + 2); break;
            case outpost::FarKind::listen: part(1, model::sensor, p.x, p.z, 0.8f), solid(1, p.x, p.z, 0.7f, h + 2.2f); break;
        }
    }
    add_landmarks();
}

void Scenery::add_landmarks() {
    const auto part = [&](model::Id id, float x, float z, float yaw, float sink, float size, float radius, float top, bool slope = false) {
        const Vec3 at{x, world::height(x, z) - sink, z};
        Mat4 place = move(at) * turn_y(yaw) * scale(size);
        if (slope) {
            const Vec3 up = normalize({world::height(x - 1.5f, z) - world::height(x + 1.5f, z), 3, world::height(x, z - 1.5f) - world::height(x, z + 1.5f)});
            place = move(at) * turn(upright(up)) * turn_y(yaw) * scale(size);
        }
        parts_.push_back({id, place, at, {0.75f, 0.75f, 0.78f}, 1});
        if (radius > 0) solids_.push_back({{x, z, radius, at.y + top}, 1});
    };
    const auto& l = world::kLandmarks;
    part(model::lander, l[0].x, l[0].z, 0.5f, 0.1f, 1, 2.3f, 3);
    part(model::probe, l[1].x, l[1].z, 1.1f, 0.15f, 1, 1.2f, 1.3f, true);
    part(model::monolith, l[2].x, l[2].z, 0.35f, 0.5f, 1, 1.6f, 9);
    part(model::crystals, l[3].x, l[3].z, 0, 0.4f, 1, 1.5f, 4);
    part(model::giant, l[4].x, l[4].z, 0.8f, 3, 1, 9.5f, 13);
    part(model::wreck, l[5].x, l[5].z, 0.4f, -0.35f, 1, 1.4f, 0.9f, true);
    part(model::wreck, l[5].x + 7, l[5].z - 4, 2.1f, -0.3f, 1, 1.4f, 0.9f, true);
    part(model::wreck, l[5].x - 5, l[5].z - 7, 3.9f, -0.25f, 1, 1.4f, 0.9f, true);
    part(model::old_dish, l[6].x, l[6].z, 2.2f, 0.3f, 1, 2.4f, 6);
    part(model::arch, l[7].x, l[7].z, 0.7f, 1, 1, 0, 0);
    for (const float side : {-8.5f, 8.5f}) {
        const float x = l[7].x + side * std::cos(0.7f), z = l[7].z - side * std::sin(0.7f);
        solids_.push_back({{x, z, 2.4f, world::height(x, z) + 6}, 1});
    }
    part(model::columns, l[8].x, l[8].z, 0, 0.5f, 1, 9, 6);
    part(model::mirror, l[9].x, l[9].z, 0, 0.2f, 1, 0, 0);
    part(model::buried, l[10].x, l[10].z, 0.9f, 0.3f, 1, 4.6f, 2.2f);
    part(model::lookout, l[11].x, l[11].z, 0, 0.2f, 1, 0, 0);
    solids_.push_back({{l[11].x, l[11].z, 3.4f, world::height(l[11].x, l[11].z) + 1.55f}, 1});
}

void Scenery::set_level(int level) { level_ = level; }

bool Scenery::cleared(const Rock& rock) const {
    return std::any_of(clear_.begin(), clear_.end(), [&](Vec3 c) { return std::hypot(rock.at.x - c.x, rock.at.z - c.z) < c.y + rock.radius; });
}

const std::vector<Scenery::Rock>& Scenery::rocks(Layer& layer, int x, int z) {
    const auto key = static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32 | static_cast<std::uint32_t>(z);
    const auto [it, added] = layer.cells.try_emplace(key);
    if (!added) return it->second;
    const float crowd = 0.5f + 0.5f * world::noise(static_cast<float>(x) * layer.cell / 90, static_cast<float>(z) * layer.cell / 90, layer.seed);
    const int count = static_cast<int>(static_cast<float>(layer.most) * (0.25f + 0.75f * crowd * crowd) + world::unit(world::hash(x, z, layer.seed)));
    for (int i = 0; i < count; ++i) {
        const auto r = [&](int k) { return world::unit(world::hash(x * 31 + i, z * 17 + k, layer.seed + 1)); };
        const float px = (static_cast<float>(x) + r(1)) * layer.cell, pz = (static_cast<float>(z) + r(2)) * layer.cell;
        const float radius = layer.smallest + (layer.largest - layer.smallest) * std::pow(r(3), 7.0f);
        const float home = std::hypot(px, pz);
        if (home < (radius > 0.12f ? 85.0f : 12.0f) || (home > world::kRadius + 700 && std::hypot(px - world::kFarX, pz - world::kFarZ) > world::kFarRadius + 250)) continue;
        bool near_landmark = false;
        for (const auto& mark : world::kLandmarks) near_landmark |= std::hypot(px - mark.x, pz - mark.z) < 15;
        for (const auto& gate : outpost::kGates) near_landmark |= std::hypot(px - gate.x, pz - gate.z) < outpost::kGateRadius;
        for (const auto& thing : outpost::kFar) near_landmark |= outpost::distance(outpost::at(thing), {px, pz}) < 9;
        near_landmark |= std::hypot(px - world::kFarX, pz - world::kFarZ) < 16 || std::hypot(px - world::kFarX - outpost::kFarPad.x, pz - world::kFarZ - outpost::kFarPad.z) < 13;
        if (near_landmark && radius > 0.12f) continue;
        const Vec3 at{px, world::height(px, pz) + radius * (0.42f - 0.5f * r(4)), pz};
        const Vec3 size{radius * (0.85f + 0.4f * r(5)), radius * (0.75f + 0.4f * r(6)), radius * (0.85f + 0.4f * r(7))};
        it->second.push_back({at, radius, static_cast<int>(r(8) * 2.999f), move(at) * turn_y(r(9) * 6.28f) * scale(size)});
    }
    return it->second;
}

void Scenery::draw(Renderer& renderer, Vec3 around, int quality) {
    for (Layer* layer : {&boulders_, &pebbles_}) {
        if (layer == &pebbles_ && quality == 0) continue;
        const float range = layer->range * (quality == 0 ? 0.45f : quality == 1 ? 0.7f : 1.0f);
        if (around.y - world::height(around.x, around.z) > range) continue;
        const int reach = static_cast<int>(std::ceil(range / layer->cell));
        const int cx = static_cast<int>(std::floor(around.x / layer->cell)), cz = static_cast<int>(std::floor(around.z / layer->cell));
        for (int z = cz - reach; z <= cz + reach; ++z)
            for (int x = cx - reach; x <= cx + reach; ++x)
                for (const auto& rock : rocks(*layer, x, z)) {
                    const float d = length(rock.at - around);
                    if (d > range || d > 30 + rock.radius * 500 || cleared(rock)) continue;
                    const bool fine = layer == &boulders_ && d < 25 + rock.radius * 45;
                    // Grown out of the ground at the edge, so that none pops up.
                    const float size = std::min(1.0f, (range - d) / (range * 0.12f));
                    const float shade = 0.85f + 0.3f * world::unit(static_cast<std::uint32_t>(static_cast<int>(rock.at.x * 991)));
                    renderer.add(fine ? static_cast<model::Id>(model::rock1 + rock.shape) : model::pebble, size < 1 ? rock.place * scale(size) : rock.place, {shade, shade, shade}, 0);
                }
        if (layer->cells.size() > 6000) layer->cells.clear();
    }
    for (const auto& part : parts_) {
        if (part.level > level_ || length(part.at - around) > 2600) continue;
        renderer.add(part.id, part.place, part.tint);
        if (const float dark = renderer.night(); dark > 0.02f && part.id == model::lamp_post && length(part.at - around) < 160) renderer.add(Lamp{part.at + Vec3{0, 2.9f, 0}, {}, -2, 2.4f * dark});
    }
}

template <class F>
void Scenery::each_solid(float x, float z, F use) {
    for (const auto& [solid, level] : solids_)
        if (level <= level_ && std::abs(solid.x - x) < 16 && std::abs(solid.z - z) < 16) use(solid);
    for (const auto& solid : built_)
        if (std::abs(solid.x - x) < 16 && std::abs(solid.z - z) < 16) use(solid);
    const int cx = static_cast<int>(std::floor(x / boulders_.cell)), cz = static_cast<int>(std::floor(z / boulders_.cell));
    for (int j = cz - 1; j <= cz + 1; ++j)
        for (int i = cx - 1; i <= cx + 1; ++i)
            for (const auto& rock : rocks(boulders_, i, j))
                if (rock.radius > 0.38f && !cleared(rock)) use(Solid{rock.at.x, rock.at.z, rock.radius * 0.88f, rock.at.y + rock.radius * 0.6f});
}

bool Scenery::push_out(Vec3& at, float radius, float step_height, Vec3* normal) {
    bool touched = false;
    each_solid(at.x, at.z, [&](const Solid& s) {
        const float dx = at.x - s.x, dz = at.z - s.z, d = std::hypot(dx, dz), need = s.radius + radius;
        if (d >= need || at.y > s.top - step_height) return;
        const Vec3 out = d > 1e-3f ? Vec3{dx / d, 0, dz / d} : Vec3{1, 0, 0};
        at.x = s.x + out.x * need, at.z = s.z + out.z * need;
        if (normal) *normal = out;
        touched = true;
    });
    return touched;
}

float Scenery::floor(float x, float z, float y) {
    float best = world::height(x, z);
    each_solid(x, z, [&](const Solid& s) {
        if (s.top <= y && s.top > best && std::hypot(x - s.x, z - s.z) < s.radius) best = s.top;
    });
    return best;
}
