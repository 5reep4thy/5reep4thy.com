#include "figures.h"

#include <cave.h>
#include <world.h>

namespace {

constexpr Vec3 kDust{0.62f, 0.6f, 0.56f};
float chance() {
    static std::uint32_t n = 0;
    return world::unit(world::hash(static_cast<std::int32_t>(++n), 0, 5));
}
float either() { return chance() * 2 - 1; }
float ground_at(float x, float z) { return world::ground(x, z, 0.4f).height; }

}  // namespace

void Person::step(float dt, float) {
    moving = mix(moving, grounded && !seated ? std::min(speed / 3, 1.6f) : 0, ease(8, dt));
    flying = mix(flying, grounded || seated ? 0 : 1, ease(7, dt));
    bent = mix(bent, working ? 1 : 0, ease(6, dt));
    raised = mix(raised, waving ? 1 : 0, ease(8, dt));
    fallen = mix(fallen, down ? 1 : 0, ease(5, dt));
    aimed = mix(aimed, aiming ? 1 : 0, ease(aiming ? 25 : 6, dt));
    if (seated || !grounded) return;
    const float before = phase;
    phase += dt * speed * 2 * kPi / (0.95f + 0.33f * speed);
    if (std::floor(before / kPi) != std::floor(phase / kPi) && speed > 0.4f) ++steps;
    if (phase > 200 * kPi) phase -= 200 * kPi;
}

void Person::draw(Renderer& r, float time, bool own) const {
    const Vec3 tint = kColours[colour % 8];
    const float s = std::sin(phase), a = moving;
    const float bob = a * (0.05f + 0.05f * a) * std::abs(std::cos(phase)) - 0.03f * a - bent * 0.25f;
    const float lean = -0.1f * a - 0.12f * flying - 0.42f * bent;
    const Mat4 root = move(at + Vec3{0, seated ? 0 : mix(0.9f + bob, orbit ? 0.6f : 0.28f, fallen), 0}) * (seated ? turn(seat) : turn_y(yaw) * turn_x(fallen * 1.45f + (orbit ? flying * (pitch * 0.5f - 0.25f) : 0)));
    const Mat4 chest = root * turn_x(lean) * turn_y(0.12f * a * s);
    // One's own chest, seen from above, is further back than where the head is drawn from.
    r.add(model::torso, headless && !seated ? chest * move({0, -0.05f, 0.1f + 0.1f * std::min(a, 1.0f)}) : chest, tint);
    const Mat4 head = chest * move({0, 0.64f, 0}) * turn_x(std::clamp(pitch, -0.7f, 0.7f) * 0.7f - lean * 0.7f);
    if (headless) r.add_shadow(model::helmet, head);
    else r.add(model::helmet, head, tint);
    const auto arm_part = [&](model::Id id, const Mat4& place, float glow = 1) { armless ? r.add_shadow(id, place) : r.add(id, place, tint, glow); };
    for (const int k : {0, 1}) {
        const float side = k ? 1.0f : -1.0f, swing = k ? s : -s, lift = std::max(0.0f, k ? std::cos(phase) : -std::cos(phase));
        float hip = 0.55f * a * swing, knee = 0.12f + a * (0.15f + 0.75f * lift);
        hip = mix(hip, k ? 0.5f : 0.12f, flying), knee = mix(knee, k ? 0.8f : 0.45f, flying);
        hip = mix(hip, k ? 0.95f : 0.35f, bent), knee = mix(knee, k ? 1.15f : 0.95f, bent);
        if (seated) hip = 1.38f, knee = 1.25f;
        const Mat4 thigh = root * move({side * 0.115f, 0, 0}) * turn_z(side * 0.05f) * turn_x(hip);
        r.add(model::thigh, thigh, tint);
        r.add(model::shin, thigh * move({0, -0.4f, 0}) * turn_x(-knee), tint);

        float shoulder = -0.5f * a * swing + 0.12f, out = 0.2f, elbow = 0.35f + 0.35f * a;
        shoulder = mix(shoulder, 0.45f, flying), out = mix(out, 0.55f, flying);
        const float busy = std::sin(time * 9 + side) * 0.12f;
        shoulder = mix(shoulder, 1.25f + busy, bent), elbow = mix(elbow, 0.45f - busy, bent);
        if (seated) shoulder = 0.85f, elbow = 0.55f, out = 0.08f;
        if (k) {
            shoulder = mix(shoulder, 0.1f, raised), out = mix(out, 2.45f + 0.3f * std::sin(time * 8), raised), elbow = mix(elbow, 0.3f, raised);
        }
        // Both hands on what they carry; the right one on the laser.
        if (carries) shoulder = 1.15f, elbow = 0.55f, out = -0.05f;
        if (k) shoulder = mix(shoulder, kPi / 2 + pitch - lean, aimed), elbow = mix(elbow, 0, aimed), out = mix(out, 0, aimed);
        const Mat4 arm = chest * move({side * 0.285f, 0.5f, 0}) * turn_z(side * out) * turn_x(shoulder);
        arm_part(model::upper_arm, arm);
        const Mat4 lower = arm * move({0, -0.29f, 0}) * turn_x(elbow);
        arm_part(model::lower_arm, lower);
        if (k && aimed > 0.05f) arm_part(model::gun, lower * move({0, -0.27f, -0.05f}), 1.5f);
    }
    if (carries && armless) r.add_shadow(carries == 1 ? model::cell : model::crate, chest * move({0, 0.15f, -0.6f}));
    else if (carries == 1) r.add(model::cell, chest * move({0, 0.12f, -0.52f}), {0.4f, 0.9f, 1}, 2);
    else if (carries == 2) r.add(model::crate, chest * move({0, 0.2f, -0.85f}), {0.4f, 0.9f, 1}, 1.5f);
    if (lamp && !seated) {
        const Vec3 ahead = normalize(vector(turn_y(yaw) * turn_x(pitch - 0.12f), {0, 0, -1}));
        r.add(Lamp{point(head, {0, 0.24f, -0.3f}), ahead, 0.86f, own ? 6.0f : 4.5f});
    }
    if (jet)
        for (const float side : {-0.13f, 0.13f}) {
            const Vec3 from = point(chest, {side, -0.05f, 0.3f});
            const Vec3 out = vector(chest, {either() * 0.4f, -8 + either(), 0.6f + either() * 0.4f});
            // Several along the way it goes in one frame, so that they join up.
            for (int i = 0; i < 6; ++i) r.add(Puff{from + out * (static_cast<float>(i) / 360), out, 0.045f, 0.55f, 0.13f + 0.06f * chance(), {1.1f, 1.7f, 3.0f}, 0.1f, 0, false});
            const float ground = at.y < cave::kTop ? cave::at(at.x, at.z).floor : ground_at(at.x, at.z);
            if (at.y - ground < 4 && chance() < 0.7f) {
                const float angle = chance() * 2 * kPi, out = 2.5f + 3 * chance();
                r.add(Puff{{at.x, ground + 0.05f, at.z}, {out * std::cos(angle), 0.5f + chance(), out * std::sin(angle)}, 0.07f, 0.1f, 1.6f, kDust, 0.3f});
            }
        }
}

void Person::draw_hands(Renderer& r, float time, const Hands& h) const {
    const Vec3 tint = kColours[colour % 8];
    // Closer together on a phone held upright.
    const float narrow = std::clamp(static_cast<float>(r.width()) / static_cast<float>(r.height()) / 1.5f, 0.45f, 1.0f);
    const float aim = h.sighted * h.sighted * (3 - 2 * h.sighted), calm = 1 - 0.9f * aim;
    const float walking = std::min(moving, 1.4f) * h.bob * calm, drift = h.bob * calm;
    const Mat4 all = move({std::sin(phase) * 0.011f * walking + h.sway_x * calm + std::sin(time * 0.9f) * 0.0018f * drift,
                           -std::abs(std::cos(phase)) * 0.013f * walking + h.sway_y * calm + std::sin(time * 1.5f) * 0.0025f * drift - flying * 0.012f, 0}) *
                     turn_z(-h.sway_x * 0.9f * calm) * turn_y(-h.sway_x * 1.4f * calm) * turn_x(h.sway_y * 1.2f * calm);
    const auto fist = [&](const Mat4& hand, bool left) { r.add_held(model::sleeve, left ? hand * scale(Vec3{-1, 1, 1}) : hand, tint); };
    const float busy = std::sin(time * 9) * 0.014f;

    if (carries) {  // both hands on it
        const Mat4 load = all * move({0, -0.3f - 0.1f * h.lowered, -0.62f});
        if (carries == 1) r.add_held(model::cell, load * move({0, -0.12f, 0}) * scale(0.8f), {0.4f, 0.9f, 1}, 2);
        else r.add_held(model::crate, load * scale(0.4f), {0.4f, 0.9f, 1}, 1.5f);
        for (const float side : {-1.0f, 1.0f}) fist(load * move({side * 0.19f, 0.03f, 0.08f}) * turn_y(side * 0.3f) * turn_x(0.5f), side < 0);
        return;
    }
    if (bent > 0.02f)
        for (const float side : {-1.0f, 1.0f})
            fist(all * move({side * 0.15f * narrow, -0.17f - 0.35f * (1 - bent) + busy * side, -0.47f + busy * 0.6f}) * turn_y(side * 0.35f) * turn_x(0.55f) * turn_z(side * 0.5f + busy * 6), side < 0);
    if (raised > 0.02f) fist(all * move({0.27f * narrow + 0.05f * std::sin(time * 8), -0.5f + 0.52f * raised, -0.55f}) * turn_z(-0.22f * std::sin(time * 8)) * turn_x(1.35f) * turn_z(kPi), false);
    if (h.wrist > 0.02f) {
        const float up = h.wrist * h.wrist * (3 - 2 * h.wrist);
        const Mat4 arm = all * move({-0.06f * narrow, -0.04f - 0.45f * (1 - up), -0.32f}) * turn_x(-0.22f - 0.8f * (1 - up)) * turn_z(0.05f);
        fist(arm * move({0.27f, -0.01f, -0.085f}) * turn_y(-kPi / 2), true);
        r.add_held(model::wrist_computer, arm, tint);
        r.add_screen(arm * move({0, 0, 0.0008f}), 0.086f, 0.0538f);
    }
    const float away = std::max({h.lowered, bent, raised, h.wrist});
    if (away > 0.97f) return;
    const Vec3 hip{0.175f * narrow, -0.205f, -0.4f}, sighted{0, -0.1f, -0.44f};
    const Mat4 gun = all * move(mix(hip, sighted, aim) + Vec3{0.02f * away, -0.34f * away, h.kick * mix(0.05f, 0.022f, aim)}) * turn_y(mix(0.07f, 0, aim) + 0.5f * away) *
                     turn_x(mix(0.03f, 0, aim) + h.kick * mix(0.1f, 0.012f, aim) - 0.75f * away) * turn_z(-0.06f * (1 - aim));
    r.add_held(model::laser, gun, tint, 1.2f + 5 * h.kick);
    fist(gun * turn_x(0.28f) * move({0.002f, -0.008f, 0.012f}) * turn_y(0.22f) * turn_x(0.25f), false);
    // The other hand is under the barrel, palm up.
    fist(gun * move({-0.004f, -0.012f, -0.155f}) * turn_y(-0.55f) * turn_x(0.5f) * turn_z(1.25f), true);
}

// ---- rover ----

void Rover::drive(Scenery& scenery, float throttle, float steering, bool brake, float dt) {
    constexpr float kStep = 1.0f / 120, kLong = 0.36f;
    constexpr Vec3 kLazy{1.0f, 1.35f, 0.62f};  // how hard it is to turn, per unit of mass
    const int steps = std::clamp(static_cast<int>(std::lround(dt / kStep)), 1, 12);
    const float h = dt / static_cast<float>(steps);
    for (int n = 0; n < steps; ++n) {
        const Vec3 up = rotate(turned, {0, 1, 0}), ahead = rotate(turned, {0, 0, -1}), side = rotate(turned, {1, 0, 0});
        speed = dot(velocity, ahead);
        const float most = 0.52f / (1 + std::abs(speed) * 0.11f);
        steer = mix(steer, -steering * most, ease(6, h));
        Vec3 push{0, -world::kGravity, 0}, twist;
        const auto force = [&](Vec3 where, Vec3 f) { push += f, twist += cross(where - at, f); };
        int touching = 0;
        for (int i = 0; i < 4; ++i) {
            const float x = i % 2 ? kWheelX : -kWheelX, z = i < 2 ? -kWheelZ : kWheelZ;
            const Vec3 mount = place({x, 0.1f, z});
            const float gap = (mount.y - ground_at(mount.x, mount.z) - kWheelRadius) / std::max(up.y, 0.3f);
            drop[i] = std::clamp(gap, 0.0f, kLong);
            if (gap >= kLong || up.y < 0.2f) continue;
            ++touching;
            const Vec3 contact = mount - up * (drop[i] + kWheelRadius), v = velocity + cross(spin, contact - at);
            const float squeeze = kLong - gap, closing = -dot(v, up);
            const float press = std::max(0.0f, squeeze * 6 + std::max(0.0f, squeeze - 0.22f) * 60 + closing * 2.1f);
            force(contact, up * std::min(press, 14.0f));
            // Tyres: push along the way they point, resist sliding across it. Stronger than real
            // ones would be with this little weight on them, or nobody would get round a corner.
            const float angle = i < 2 ? steer : -steer * 0.55f;
            const Vec3 along = normalize(ahead * std::cos(angle) - side * std::sin(angle)), across = cross(along, up);
            const float grip = std::min(press, 2.5f) * 3 + 0.35f, slide = dot(v, across), forward = dot(v, along);
            float drive = 0;
            // Firm down to a standstill, so that it stays put on a slope.
            const auto firm = [](float v) { return std::copysign(std::min(std::abs(v) * 6, 0.9f), v); };
            const float hold = firm(forward), across_it = std::abs(slide) > 0.35f ? slide * 2.6f : firm(slide);
            if (brake) drive = std::abs(forward) > 0.65f ? -forward * 1.4f : -hold;
            else if (std::abs(throttle) > 0.05f) {
                const float top = throttle > 0 ? 15.0f : 5.0f;
                drive = std::abs(forward) < top || forward * throttle < 0 ? throttle * 0.95f : 0;
            } else {
                drive = std::abs(forward) < 0.5f ? -hold : -forward * 0.09f;
            }
            const Vec3 low = mix(contact, at, 0.72f);  // applied near the middle, so that it does not trip
            force(low, across * std::clamp(-across_it, -grip, grip) + along * std::clamp(drive, -grip, grip));
        }
        // The frame itself, when the wheels do not save it.
        for (const Vec3 corner : {Vec3{-0.7f, -0.05f, -1.75f}, {0.7f, -0.05f, -1.75f}, {-0.7f, -0.05f, 1.75f}, {0.7f, -0.05f, 1.75f}, {-0.62f, 1.45f, 1.2f}, {0.62f, 1.45f, 1.2f}, {-0.6f, 0.8f, -1.2f}, {0.6f, 0.8f, -1.2f}}) {
            const Vec3 p = place(corner);
            const float deep = ground_at(p.x, p.z) - p.y;
            if (deep <= 0) continue;
            const Vec3 v = velocity + cross(spin, p - at);
            force(p, Vec3{-v.x * 0.8f, std::clamp(deep * 40 - v.y * 3, 0.0f, 16.0f), -v.z * 0.8f});
        }
        // On its side or roof for a while: help it up.
        // Once begun, all the way, and slowly enough not to go over on the other side.
        upside_down = up.y < (upside_down > 1.2f ? 0.9f : 0.45f) && length(velocity) < 3 ? upside_down + h : 0;
        if (upside_down > 1.2f) {
            twist += cross(up, {0, 1, 0}) * 9 - spin * 6 + side * (up.y < -0.95f ? 2.0f : 0.0f);
            if (at.y - world::height(at.x, at.z) < 1.3f) push.y += 2.2f;  // room to turn in
        }
        velocity += push * h;
        const Vec3 t = rotate(inverse(turned), twist);
        spin += rotate(turned, {t.x / kLazy.x, t.y / kLazy.y, t.z / kLazy.z}) * h;
        spin = spin * std::exp(-(touching ? 1.6f : 0.35f) * h);
        if (const float fast = length(spin); fast > 5) spin = spin * (5 / fast);
        at += velocity * h;
        const Quat q = Quat{spin.x, spin.y, spin.z, 0} * turned;
        turned = unit_turn(Quat{turned.x + q.x * h / 2, turned.y + q.y * h / 2, turned.z + q.z * h / 2, turned.w + q.w * h / 2});
        const float floor = world::height(at.x, at.z);
        if (at.y < floor + 0.1f) at.y = floor + 0.1f, velocity.y = std::max(velocity.y, 0.0f);
    }
    Vec3 low = at - Vec3{0, 0.4f, 0}, normal;
    if (scenery.push_out(low, 1.35f, 0.25f, &normal)) {
        at.x = low.x, at.z = low.z;
        const float into = dot(velocity, normal);
        if (into < 0) velocity = velocity - normal * (into * 1.25f);
    }
    if (!world::open(at.x, at.z)) {
        const Vec3 before = at;
        world::keep_in(at.x, at.z);
        const Vec3 out = normalize(before - at);
        velocity = velocity - out * std::max(0.0f, dot(velocity, out));
    }
}

void Rover::step(Renderer& r, float dt) {
    rolled = std::fmod(rolled - speed * dt / kWheelRadius, 2 * kPi);
    const Vec3 up = rotate(turned, {0, 1, 0}), ahead = rotate(turned, {0, 0, -1});
    const bool near = length(at - r.eye()) < 60;
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec3 mount = place({i % 2 ? kWheelX : -kWheelX, 0.1f, i < 2 ? -kWheelZ : kWheelZ});
        const float gap = (mount.y - ground_at(mount.x, mount.z) - kWheelRadius) / std::max(up.y, 0.3f);
        drop[i] = mix(drop[i], std::clamp(gap, 0.0f, 0.36f), ease(25, dt));
        if (gap > 0.4f || std::abs(speed) < 0.15f || !near) continue;
        rolled_since[i] += std::abs(speed) * dt;
        const Vec3 foot = mount - up * (gap + kWheelRadius);
        if (rolled_since[i] > 0.3f) {
            rolled_since[i] = 0;
            r.add(Mark{foot.x, foot.z, std::atan2(-ahead.x, -ahead.z), 0.18f + std::abs(speed) * dt * 0.5f, 1});
        }
        // Without air the dust does not hang about. It flies off in arcs, like a fountain.
        if (chance() < std::abs(speed) * 0.09f) {
            const float throw_ = speed * (0.25f + 0.35f * chance());
            r.add(Puff{foot + Vec3{either() * 0.1f, 0.05f, either() * 0.1f}, ahead * -throw_ * 0.5f + Vec3{either() * 0.4f, std::abs(throw_) * 0.42f + 0.2f, either() * 0.4f}, 0.06f + 0.05f * chance(), 0.09f, 4, kDust, 0.3f});
        }
    }
}

void Rover::draw(Renderer& r) const {
    const Mat4 body = move(at) * turn(turned);
    const Vec3 orange{1, 0.5f, 0.16f};
    r.add(model::rover, body, orange, occupied ? 1 : 0.25f);
    for (std::size_t i = 0; i < 4; ++i) {
        const float angle = i < 2 ? steer : -steer * 0.55f;
        const Mat4 hub = body * move({i % 2 ? kWheelX : -kWheelX, 0.1f - drop[i], i < 2 ? -kWheelZ : kWheelZ}) * turn_y(angle + (i % 2 ? 0 : kPi));
        r.add(model::wheel, hub * turn_x(i % 2 ? rolled : -rolled));
    }
    if (cargo) r.add(model::cargo, body * move({0, 0.27f, 1.48f}) * scale(0.85f), {1, 0.85f, 0.95f}, 1);
    if (occupied) {
        const Vec3 ahead = rotate(turned, normalize({0, -0.1f, -1}));
        r.add(Lamp{place({0, 0.3f, -1.9f}), ahead, 0.8f, 9});
    }
}
