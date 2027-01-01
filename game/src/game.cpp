// The Moon game. Runs in the player's browser: the terrain, the physics and every picture
// are made here. The server only says where the others are and how the tasks are going.

#include "aliens.h"
#include "cavern.h"
#include "figures.h"
#include "jobs.h"
#include "net.h"
#include "outside.h"
#include "renderer.h"
#include "scenery.h"
#include "space.h"
#include "terrain.h"
#include "ui.h"

#include <outpost.h>
#include <protocol.h>
#include <station.h>
#include <world.h>

#include <emscripten.h>
#include <emscripten/html5.h>

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace protocol;

namespace {

constexpr float kEyeHeight = 1.68f, kStepHeight = 0.4f;
constexpr float kOxygenTime = 540, kFuelTime = 7;  // seconds
constexpr float kBehind = 0.15f;                    // others are shown this much in the past, to move smoothly
constexpr double kSendEvery = 1.0 / 15;

constexpr Vec3 kTaskColours[] = {{0.5f, 0.75f, 1}, {0.45f, 0.75f, 1.0f}, {1.0f, 0.6f, 0.15f}, {0.35f, 1.0f, 0.55f}, {1.0f, 0.45f, 0.75f},
                                 {1.0f, 0.85f, 0.3f}, {0.55f, 0.6f, 1.0f}, {0.8f, 0.3f, 1.0f}, {0.3f, 0.95f, 1.0f},
                                 {0.4f, 0.9f, 1.0f}, {1.0f, 0.75f, 0.3f}, {0.5f, 1.0f, 0.8f},
                                 {1.0f, 0.5f, 0.45f}, {1.0f, 0.95f, 0.5f}, {0.6f, 0.9f, 0.4f}, {0.75f, 0.6f, 1.0f}};
constexpr Vec3 kPylons[] = {{1, 0.15f, 0.1f}, {0.15f, 0.45f, 1}, {0.2f, 1, 0.3f}, {1, 0.8f, 0.1f}};  // red, blue, green, yellow

struct Moment {
    double time;  // on the server's clock, in seconds
    State state;
};
struct RoverMoment {
    double time;
    RoverState state;
};
struct Other {
    std::deque<Moment> moments;
    Person person;
};
struct SharedRover {
    std::deque<RoverMoment> moments;
    Rover rover;  // of a rocket, only where it is
    Rocket rocket;
    std::uint8_t seats[kSeats] = {};
};
struct Task {
    struct Item {
        Vec3 at;
        bool done;
        int holder;
    };
    int id = 0;
    TaskKind kind{};
    float x = 0, y = 0, z = 0, progress = 0;
    int needed = 0, workers = 0, carrier = 0;
    std::vector<Item> items;
};
struct Member {
    int id, colour, tool;
    std::uint32_t score, account;
    std::string name;
};
struct Bolt {
    Vec3 from, to, colour;
    double until;
};
struct Built {
    TaskKind kind;
    Vec3 at;
};
struct Ping {
    int id;
    Vec3 at;
    double until;
};

std::string quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out + '"';
}
std::string number(double v) {
    char out[32];
    std::snprintf(out, sizeof out, "%.6g", v);
    return out;
}

class Game {
public:
    Game() : light_(ui::on_phone()), renderer_(light_) {
        jobs::start();
        terrain_ = std::make_unique<Terrain>();
        me_.at = {0, world::height(0, 34), 34};
        net_.received = [this](Reader& in) { receive(in); };
        net_.changed = [this](bool connected) {
            if (!connected) others_.clear(), rovers_.clear(), tasks_.clear(), crew_.clear(), aliens_.clear(), sos_.clear(), my_rover_ = 0, me_id_ = 0;
            ui::message(connected ? R"({"type":"connected"})" : R"({"type":"disconnected"})");
        };
        last_ = emscripten_get_now() / 1000;
        emscripten_set_webglcontextlost_callback("#game", this, false, [](int, const void*, void* self) {
            static_cast<Game*>(self)->lose_graphics();
            return true;  // that they are wanted back
        });
        emscripten_set_webglcontextrestored_callback("#game", this, false, [](int, const void*, void* self) {
            static_cast<Game*>(self)->restore_graphics();
            return true;
        });
    }

    void frame();
    void play() {
        if (joined_) return;
        joined_ = true;
        me_.yaw = look_yaw_ = 0, look_pitch_ = -0.06f;
        net_.connect();
    }
    void set_quality(int level) {
        quality_ = light_ && level == 2 ? 1 : level;  // the best is too much for a phone
        renderer_.set_quality(quality_);
        renderer_.set_scale(scale_ = 1);
        pace_ = {};
    }
    // How the player sees the world. `angle` is how much they see from top to bottom, in degrees,
    // and `motion` how much walking moves the picture, from 0 to 1.
    void set_view(bool first, float angle, float motion) {
        first_person_ = first, motion_ = motion;
        focal_ = 1 / std::tan(std::clamp(angle, 40.0f, 110.0f) * kPi / 360);
    }
    int width() const { return renderer_.width(); }
    void say(const char* text) { net_.send(Writer(ToServer::chat).text(text).take()); }
    void talk(const char* speech) { net_.send(Writer(ToServer::voice).bytes({speech, kVoiceSize}).take()); }
    void set_radio(int flags, std::uint32_t talk_to, std::uint32_t hear) { net_.send(Writer(ToServer::radio).put(static_cast<std::uint8_t>(flags)).put(talk_to).put(hear).take()); }
    // What the player is about to build, an outpost::Part, or 0 to stop.
    void build(int part) { building_ = part; }
    void take_down();
    const std::uint8_t* chart() const { return cavern_.chart.data(); }
    void point_at(float x, float z) { net_.send(Writer(ToServer::ping).put(x).put(z).take()); }

private:
    void lose_graphics() { lost_ = true, tell("graphics", ",\"lost\":true"); }
    // All that was on the graphics card is gone, so everything on it is made again.
    void restore_graphics() {
        std::destroy_at(&renderer_);
        std::construct_at(&renderer_, light_);
        renderer_.set_quality(quality_);
        renderer_.set_scale(scale_);
        terrain_ = std::make_unique<Terrain>();
        lost_ = false, restoring_ = true, pace_ = {};
    }
    void receive(Reader& in);
    void receive_snapshot(Reader& in);
    void receive_tasks(Reader& in);
    void tell_parts();
    bool receive_outside(ToClient type, Reader& in);
    void walk(const ui::Input& input, float dt);
    void float_about(const ui::Input& input, float dt);
    void fly(const ui::Input& input, float dt);
    void shoot(const ui::Input& input, float dt);
    void add_bolt(Vec3 from, Vec3 to, int colour, bool hit);
    void breathe(float dt);
    void use_tool();
    void plan(const ui::Input& input);  // where it will stand, while building
    bool pulled(float dt);              // by the hook
    void keep_apart();                  // the rover they drive, and the others
    bool on_grid() const;
    void find_work(const ui::Input& input, float dt);
    void update_others(float dt);
    void place_camera(const ui::Input& input, float dt);
    void draw_hands(const ui::Input& input, float dt, float time);
    float range(Vec3 from, Vec3 ahead, float most) const;  // to the first thing in the way
    bool own_eyes() const { return joined_ && placed_ && first_person_ && !in_rocket() && !telescope_; }
    bool can_aim() { return !building_ && !down_ && !driving() && !in_rocket() && !me_.carries && !telescope_ && !work_task_; }
    void draw_tasks();
    // Its lens is under the station, or on top of it to look up, so that nothing is in the way.
    static Vec3 telescope_at(float pitch) { return space::vec(station::at(pitch < 0 ? station::Spot{0, -35, -42} : station::Spot{0, 29, -42})); }
    // Of missions for two places at once: where B is.
    static const Vec3* other_site(const Task& t) {
        if (t.kind == TaskKind::crane) return t.items.size() > 5 ? &t.items[5].at : nullptr;
        return (t.kind == TaskKind::relays || t.kind == TaskKind::keys) && t.items.size() > 1 ? &t.items[1].at : nullptr;
    }
    void report();
    void send_state(bool now = false);
    void adapt(float dt);
    void tell(std::string_view what, std::string_view fields = {}) {
        ui::message(("{\"type\":" + quoted(what) + std::string(fields) + "}").c_str());
    }
    SharedRover* mine() {
        const auto it = rovers_.find(my_rover_);
        return my_rover_ && it != rovers_.end() ? &it->second : nullptr;
    }
    bool driving() { return mine() && mine()->seats[0] == me_id_; }
    int room() const { return orbit_ ? station::room_at({me_.at.x, me_.at.y + 1, me_.at.z}) : -1; }
    bool in_rocket() const { return station::is_rocket(my_rover_); }
    Vec3 looking() const { return {-std::sin(look_yaw_) * std::cos(look_pitch_), std::sin(look_pitch_), -std::cos(look_yaw_) * std::cos(look_pitch_)}; }
    int ports_taken() const {
        int taken = 0;
        for (const auto& [id, r] : rovers_)
            if (r.rocket.docked) taken |= 1 << (r.rocket.docked - 1);
        return taken;
    }
    void dust(Vec3 at, int count, float speed);

    const bool light_;
    Renderer renderer_;
    std::unique_ptr<Terrain> terrain_;
    Scenery scenery_;
    Net net_;

    double last_ = 0, now_ = 0, sent_ = 0, clock_ = 0;
    bool clock_set_ = false, shown_ = false, joined_ = false, placed_ = false;
    int quality_ = 2;

    Person me_;
    Vec3 velocity_;
    float fuel_ = 1, oxygen_ = 1, faint_ = 0, waving_ = 0, held_jump_ = 0;
    double undocking_ = 0, bumped_ = 0, fell_ = 0;
    bool lamp_ = false, first_person_ = false;
    int me_id_ = 0, my_rover_ = 0;
    bool was_driving_ = false;
    float look_yaw_ = 0.6f, look_pitch_ = -0.12f, distance_ = 4.4f, rover_distance_ = 8, still_ = 0;
    Vec3 pivot_;

    bool nose_ = false;    // the camera in the nose of a rocket
    bool wrist_on_ = false;
    float focal_ = 1.35f, motion_ = 1, zoomed_ = 1;      // zoomed_: how much more than usual, right now
    float sighted_ = 0, power_ = 2, range_ = -1;
    float dip_ = 0, dip_speed_ = 0, roll_ = 0;           // the head, after a landing and when going sideways
    Hands hands_;
    double wrist_drawn_ = 0;

    std::map<int, Other> others_;
    std::map<int, SharedRover> rovers_;
    std::vector<Task> tasks_;
    std::vector<Member> crew_;
    std::vector<Ping> pings_;
    std::map<int, Alien> aliens_;
    std::map<int, Vec3> loads_;  // of cranes, moved smoothly
    space::Inside inside_;
    Cavern cavern_;
    bool cave_ = false;          // down in the tunnels
    std::uint32_t linked_ = 0;   // whom the radio reaches, a bit each
    double seen_ = 0;
    int room_ = -1;                              // of the station, as last told to the page
    bool telescope_ = false;
    float telescope_zoom_ = 9, was_yaw_ = 0, was_pitch_ = 0;
    std::map<int, double> sos_;  // who calls for help, and until when it shows
    std::vector<Bolt> bolts_;
    std::vector<Built> built_;
    Outside outside_;
    outpost::Tool tool_{};
    std::array<double, outpost::kTools> tool_ready_{};  // when each can be used again
    bool hooked_ = false;
    Vec3 hook_;
    float hook_time_ = 0, hook_far_ = 0;
    int building_ = 0;
    Outside::Standing planned_;
    std::string why_not_;
    bool may_build_ = false, placing_ = true;  // placing_: the button is still down
    std::uint32_t account_ = 0;
    bool orbit_ = false, down_ = false, target_ = false;
    float health_ = 1, reload_ = 0, aiming_ = 0, air_yaw_ = 0;
    unsigned found_ = 0;
    int level_ = 1;

    int work_task_ = 0, work_item_ = 0;
    float work_time_ = 0;
    ui::Prompt prompt_ = ui::Prompt::none;
    float prompt_value_ = 0, prompt_progress_ = 0;

    bool lost_ = false, restoring_ = false;  // the graphics
    float scale_ = 1;
    struct Pace {
        float span = 0, before = 0, from = 1;  // before, from: how slow and how sharp it was before giving up pixels
        int frames = 0, skip = 2, lowered = 0, good = 0, wait = 6, held = 0;
        bool raised = false;
    } pace_;
    std::vector<ui::Label> labels_;
};

// ---- messages ----

void Game::tell_parts() {
    const auto& parts = outside_.parts;
    const auto own = std::count_if(parts.begin(), parts.end(), [&](const auto& p) { return p.second.account == account_; });
    tell("parts", ",\"stock\":" + std::to_string(outside_.stock) + ",\"count\":" + std::to_string(parts.size()) + ",\"own\":" + std::to_string(own));
}

bool Game::receive_outside(ToClient type, Reader& in) {
    using namespace outpost;
    const auto num = [](const char* key, double value) { return ",\"" + std::string(key) + "\":" + number(value); };
    const auto place = [&](float up = 0) { const float x = in.get<float>(), z = in.get<float>(); return Vec3{x, world::height(x, z) + up, z}; };
    Outside& o = outside_;
    switch (type) {
        case ToClient::sky: {
            o.told = in.get<float>(), o.told_at = now_;
            o.event = in.get<outpost::Event>(), o.stage = in.get<Stage>();
            const int left = in.get<std::uint16_t>();
            const Vec3 at = place();
            tell("sky", num("time", o.told) + num("event", static_cast<int>(o.event)) + num("stage", static_cast<int>(o.stage)) + num("left", left) + num("far", std::hypot(at.x - me_.at.x, at.z - me_.at.z)));
            return true;
        }
        case ToClient::strike: {
            const Vec3 at = place();
            const double ms = in.get<std::uint16_t>();
            if (in.ok()) o.strikes.push_back({at, now_ + ms / 1000});
            return true;
        }
        case ToClient::finds:
            o.finds.clear();
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                const int which = in.get<std::uint8_t>();
                const auto kind = in.get<Find>();
                const Vec3 at = place();
                if (in.ok()) o.finds.push_back({which, kind, at});
            }
            return true;
        case ToClient::parts: {
            const auto before = std::move(o.parts);
            o.parts.clear();
            o.stock = in.get<std::uint32_t>();
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                const int which = in.get<std::uint8_t>();
                Outside::Standing part;
                part.kind = in.get<Part>(), part.at.x = in.get<float>(), part.at.z = in.get<float>();
                part.yaw = part.aim = static_cast<float>(in.get<std::uint8_t>()) / 256 * 2 * kPi, part.account = in.get<std::uint32_t>();
                if (!in.ok() || static_cast<int>(part.kind) < 1 || static_cast<int>(part.kind) > kPartKinds) return true;
                const auto old = before.find(which);
                if (old != before.end() && old->second.at.x == part.at.x && old->second.at.z == part.at.z) part.at.y = old->second.at.y, part.aim = old->second.aim;
                else part.at.y = stands(part.kind, part.at.x, part.at.z);
                o.parts[which] = part;
            }
            o.settle(scenery_);
            tell_parts();
            return true;
        }
        case ToClient::note: tell("note", ",\"text\":" + quoted(in.text())); return true;
        case ToClient::scan: {
            const int id = in.get<std::uint8_t>(), n = in.get<std::uint8_t>();
            o.marks.clear();
            for (int i = 0; i < n; ++i) {
                const auto what = in.get<Scanned>();
                Vec3 at = place();
                if (what == Scanned::crystal) at.y = cave::at(at.x, at.z).floor;
                if (in.ok()) o.marks.push_back({what, at, now_ + 14});
            }
            tell("scan", num("id", id) + num("count", n));
            return true;
        }
        case ToClient::tool_used: {
            const int id = in.get<std::uint8_t>();
            const auto tool = in.get<Tool>();
            const Vec3 to{in.get<float>(), in.get<float>(), in.get<float>()};
            const auto it = others_.find(id);
            if (!in.ok() || (id != me_id_ && it == others_.end())) return true;
            const Vec3 at = id == me_id_ ? me_.at : it->second.person.at;
            if (tool == Tool::hook) o.ropes.push_back({id, to, now_ + 1.6});
            else o.pulses.push_back({at, now_, tool == Tool::kit ? Vec3{0.3f, 1, 0.5f} : Vec3{0.4f, 0.75f, 1}, tool == Tool::kit ? kKitRange : 60});
            tell("toolUsed", num("id", id) + num("tool", static_cast<int>(tool)) + num("far", length(at - me_.at)));
            return true;
        }
        case ToClient::turret: {
            const auto it = o.parts.find(in.get<std::uint8_t>());
            const Vec3 to{in.get<float>(), in.get<float>(), in.get<float>()};
            if (!in.ok() || it == o.parts.end()) return true;
            const Vec3 from = it->second.at + Vec3{0, 1.65f, 0}, way = to - from;
            it->second.aim = std::atan2(-way.x, -way.z);
            add_bolt(from + normalize(way) * 1.1f, to, 0, true);
            if (length(from - me_.at) < 80) tell("shot");
            return true;
        }
        case ToClient::race: {
            o.race = in.get<Stage>();
            const double time = in.get<std::uint16_t>() / 10.0;
            o.racers.clear();
            std::string list;
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                Outside::Racer r;
                r.id = in.get<std::uint8_t>(), r.gates = in.get<std::uint8_t>(), r.ms = in.get<std::uint32_t>();
                if (!in.ok()) break;
                o.racers.push_back(r);
                list += (list.empty() ? "" : ",") + std::string("{\"id\":") + std::to_string(r.id) + num("gates", r.gates) + num("ms", r.ms) + "}";
            }
            tell("race", num("stage", static_cast<int>(o.race)) + num("time", time) + num("all", kGateCount - 1) + ",\"racers\":[" + list + "]");
            return true;
        }
        case ToClient::match: {
            o.match = in.get<Stage>();
            const int left = in.get<std::uint16_t>(), a = in.get<std::uint8_t>(), b = in.get<std::uint8_t>();
            const auto one = in.get<std::uint32_t>(), two = in.get<std::uint32_t>();
            inside_.playing = o.match != Stage::none;
            tell("match", num("stage", static_cast<int>(o.match)) + num("left", left) + ",\"goals\":[" + std::to_string(a) + "," + std::to_string(b) + "],\"teams\":[" + std::to_string(one) + "," + std::to_string(two) + "]");
            return true;
        }
        case ToClient::far_side: {
            bool linked = true;
            for (int i = 0, n = in.get<std::uint8_t>(); i < n; ++i) {
                const auto state = in.get<std::uint8_t>();
                if (i >= kFarCount) continue;
                o.far[static_cast<std::size_t>(i)] = state;
                linked &= kFar[i].kind != FarKind::dish || state;
            }
            tell("farSide", num("linked", linked));
            return true;
        }
        case ToClient::far_used: {
            const int id = in.get<std::uint8_t>(), thing = in.get<std::uint8_t>();
            if (in.ok() && thing < kFarCount) tell("farUsed", num("id", id) + num("kind", static_cast<int>(kFar[thing].kind)));
            return true;
        }
        default: return false;
    }
}

void Game::receive(Reader& in) {
    const auto type = static_cast<ToClient>(in.get<std::uint8_t>());
    if (receive_outside(type, in)) return;
    switch (type) {
        case ToClient::welcome:
            me_id_ = in.get<std::uint8_t>();
            found_ = in.get<std::uint16_t>();
            clock_set_ = false;
            tell("welcome", ",\"id\":" + std::to_string(me_id_) + ",\"found\":" + std::to_string(found_));
            break;
        case ToClient::crew: {
            crew_.clear();
            std::string list;
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                Member m;
                m.id = in.get<std::uint8_t>(), m.colour = in.get<std::uint8_t>(), m.tool = in.get<std::uint8_t>(), m.score = in.get<std::uint32_t>(), m.account = in.get<std::uint32_t>(), m.name = in.text();
                list += (list.empty() ? "" : ",") + std::string("{\"id\":") + std::to_string(m.id) + ",\"colour\":" + std::to_string(m.colour) +
                        ",\"tool\":" + std::to_string(m.tool) + ",\"score\":" + std::to_string(m.score) + ",\"account\":" + std::to_string(m.account) + ",\"name\":" + quoted(m.name) + "}";
                if (m.id == me_id_) me_.colour = m.colour, tool_ = static_cast<outpost::Tool>(m.tool), account_ = m.account, tell_parts();
                else others_[m.id].person.colour = m.colour;
                crew_.push_back(std::move(m));
            }
            std::erase_if(others_, [&](const auto& o) { return std::none_of(crew_.begin(), crew_.end(), [&](const auto& m) { return m.id == o.first; }); });
            tell("crew", ",\"list\":[" + list + "]");
            break;
        }
        case ToClient::snapshot: receive_snapshot(in); break;
        case ToClient::tasks: receive_tasks(in); break;
        case ToClient::chat: {
            const int id = in.get<std::uint8_t>();
            tell("chat", ",\"id\":" + std::to_string(id) + ",\"text\":" + quoted(in.text()));
            break;
        }
        case ToClient::event: {
            const int kind = in.get<std::uint8_t>(), who = in.get<std::uint8_t>(), which = in.get<std::uint8_t>();
            if (static_cast<Event>(kind) == Event::found && who == me_id_) found_ |= 1u << which;
            if (static_cast<Event>(kind) == Event::down) sos_[who] = now_ + 45;
            if (static_cast<Event>(kind) == Event::revived || static_cast<Event>(kind) == Event::died) sos_.erase(who);
            const std::string name = static_cast<Event>(kind) == Event::found && which < world::kLandmarkCount ? world::kLandmarks[which].name : "";
            tell("event", ",\"kind\":" + std::to_string(kind) + ",\"id\":" + std::to_string(who) + ",\"which\":" + std::to_string(which) + ",\"name\":" + quoted(name));
            break;
        }
        case ToClient::place: {
            const Vec3 at{in.get<float>(), in.get<float>(), in.get<float>()};
            const int where = in.get<std::uint8_t>();
            const bool orbit = where == 1;
            if (!in.ok()) break;
            if (where == 2 && !cave_) cavern_.forget();
            cave_ = where == 2;
            if (orbit && !orbit_) look_yaw_ = kPi, look_pitch_ = 0;  // out of the hub
            orbit_ = orbit, telescope_ = hooked_ = false;
            me_.at = pivot_ = at;
            me_.grounded = !orbit, me_.jet = false;
            velocity_ = {};
            placed_ = true;
            break;
        }
        case ToClient::shot: {
            const int id = in.get<std::uint8_t>();
            const bool hit = in.get<std::uint8_t>();
            const Vec3 to{in.get<float>(), in.get<float>(), in.get<float>()};
            const auto it = others_.find(id);
            if (!in.ok() || it == others_.end()) break;
            Person& p = it->second.person;
            add_bolt(p.at + Vec3{0, p.seated ? 0.7f : 1.35f, 0} + rotate(around({0, 1, 0}, p.yaw), {0.28f, 0, -0.7f}), to, p.colour, hit);
            if (length(p.at - me_.at) < 80) tell("shot");
            break;
        }
        case ToClient::sos: {
            const int id = in.get<std::uint8_t>();
            sos_[id] = now_ + 45;
            tell("sos", ",\"id\":" + std::to_string(id));
            break;
        }
        case ToClient::shift: {
            const int left = in.get<std::uint16_t>(), done = in.get<std::uint8_t>(), goal = in.get<std::uint8_t>();
            tell("shift", ",\"left\":" + std::to_string(left) + ",\"done\":" + std::to_string(done) + ",\"goal\":" + std::to_string(goal));
            break;
        }
        case ToClient::code: {
            const int task = in.get<std::uint8_t>();
            std::string list;
            for (int n = in.get<std::uint8_t>(); n > 0; --n) list += (list.empty() ? "" : ",") + std::to_string(in.get<std::uint8_t>());
            tell("code", ",\"task\":" + std::to_string(task) + ",\"list\":[" + list + "]");
            break;
        }
        case ToClient::voice: {
            const int id = in.get<std::uint8_t>();
            const bool only_some = in.get<std::uint8_t>();
            const auto speech = in.rest();
            if (in.ok()) ui::voice(id, only_some, speech.data(), static_cast<int>(speech.size()));
            break;
        }
        case ToClient::achievement: {
            const int id = in.get<std::uint8_t>();
            tell("achievement", ",\"id\":" + std::to_string(id) + ",\"name\":" + quoted(in.text()));
            break;
        }
        case ToClient::things: {
            std::string list;
            const int n = in.get<std::uint8_t>();
            for (int i = 0; i < n; ++i) {
                const auto state = in.get<std::uint8_t>();
                if (i < station::kThingCount) inside_.states[static_cast<std::size_t>(i)] = state;
            }
            const auto of = [&](station::Use use) { return std::to_string(inside_.state(use)); };
            tell("things", ",\"music\":" + of(station::Use::music) + ",\"alarm\":" + of(station::Use::alarm));
            break;
        }
        case ToClient::used: {
            const int id = in.get<std::uint8_t>(), thing = in.get<std::uint8_t>(), state = in.get<std::uint8_t>();
            const bool ball = thing == station::kBall;
            if (!in.ok() || (!ball && thing >= station::kThingCount)) break;
            if (!ball) inside_.touched[static_cast<std::size_t>(thing)] = 0;
            const Vec3 at = ball ? inside_.ball : space::vec(station::at(station::kThings[thing].at));
            tell("used", ",\"id\":" + std::to_string(id) + ",\"use\":" + std::to_string(ball ? 0 : 1 + static_cast<int>(station::kThings[thing].use)) + ",\"which\":" + std::to_string(ball ? 0 : station::kThings[thing].which) +
                             ",\"state\":" + std::to_string(state) + ",\"far\":" + number(length(at - me_.at)));
            break;
        }
        case ToClient::cave: {
            cavern_.open = in.get<std::uint8_t>();
            const int n = in.get<std::uint8_t>();
            for (int i = 0; i < n; ++i) {
                const auto state = in.get<std::uint8_t>();
                if (i < cave::kThingCount) cavern_.states[static_cast<std::size_t>(i)] = state;
            }
            tell("cave", std::string(",\"open\":") + (cavern_.open ? "true" : "false"));
            break;
        }
        case ToClient::cave_used: {
            const int id = in.get<std::uint8_t>(), thing = in.get<std::uint8_t>();
            if (in.ok() && thing < cave::kThingCount) tell("caveUsed", ",\"id\":" + std::to_string(id) + ",\"kind\":" + std::to_string(static_cast<int>(cave::kThings[thing].kind)));
            break;
        }
        case ToClient::signal: {
            const bool base = in.get<std::uint8_t>();
            linked_ = in.get<std::uint32_t>();
            tell("signal", std::string(",\"base\":") + (base ? "true" : "false") + ",\"linked\":" + std::to_string(linked_));
            break;
        }
        case ToClient::ball: {
            const auto vec = [&] { const float x = in.get<float>(), y = in.get<float>(), z = in.get<float>(); return Vec3{x, y, z}; };
            const Vec3 at = vec(), speed = vec();
            if (in.ok()) inside_.ball_told = at, inside_.ball_speed = speed;
            break;
        }
        case ToClient::bearings: {
            const int task = in.get<std::uint8_t>();
            std::string list;
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                const int id = in.get<std::uint8_t>(), far = in.get<std::uint16_t>(), way = in.get<std::uint8_t>();
                list += (list.empty() ? "" : ",") + std::string("{\"id\":") + std::to_string(id) + ",\"far\":" + std::to_string(far) + ",\"way\":" + std::to_string(way) + "}";
            }
            tell("bearings", ",\"task\":" + std::to_string(task) + ",\"list\":[" + list + "]");
            break;
        }
        case ToClient::built: {
            built_.clear();
            for (int n = in.get<std::uint8_t>(); n > 0; --n) {
                Built b;
                b.kind = in.get<TaskKind>(), b.at.x = in.get<float>(), b.at.z = in.get<float>();
                b.at.y = world::height(b.at.x, b.at.z);
                if (in.ok()) built_.push_back(b);
            }
            break;
        }
        case ToClient::ping: {
            Ping p;
            p.id = in.get<std::uint8_t>();
            p.at.x = in.get<float>(), p.at.z = in.get<float>();
            p.at.y = world::height(p.at.x, p.at.z);
            p.until = now_ + 15;
            std::erase_if(pings_, [&](const Ping& old) { return old.id == p.id; });
            pings_.push_back(p);
            tell("ping", ",\"id\":" + std::to_string(p.id));
            break;
        }
        case ToClient::goodbye:
            net_.stop();
            tell("goodbye", ",\"text\":" + quoted(in.text()));
            break;
        default: break;
    }
}

void Game::receive_snapshot(Reader& in) {
    const double time = in.get<std::uint32_t>() / 1000.0;
    // The messages that came through fastest say best how far apart the clocks are.
    const double ahead = time - now_;
    if (!clock_set_ || ahead > clock_ || clock_ - ahead > 2) clock_ = ahead, clock_set_ = true;
    else clock_ += (ahead - clock_) * 0.01;

    for (int n = in.get<std::uint8_t>(); n > 0; --n) {
        const int id = in.get<std::uint8_t>();
        const State s = in.state();
        const float health = static_cast<float>(in.get<std::uint8_t>()) / 100;
        if (id == me_id_ && in.ok()) {
            if (!down_) fell_ = now_;
            health_ = health, down_ = s.flags & State::down;
        }
        if (id == me_id_ || !in.ok()) continue;
        auto& moments = others_[id].moments;
        moments.push_back({time, s});
        if (moments.size() > 20) moments.pop_front();
    }
    int ride = 0;
    for (int n = in.get<std::uint8_t>(); n > 0; --n) {
        const int id = in.get<std::uint8_t>();
        const RoverState s = in.rover();
        const int cargo = in.get<std::uint8_t>();
        SharedRover& r = rovers_[id];
        for (auto& seat : r.seats) seat = in.get<std::uint8_t>();
        if (!in.ok()) return;
        if (station::is_rocket(id)) {
            if (cargo != r.rocket.docked && id == my_rover_) {
                r.moments.clear();
                was_driving_ = false;
                if (cargo) look_yaw_ = look_pitch_ = 0;
            }
            r.rocket.docked = cargo;
        }
        r.rover.cargo = cargo != 0;
        r.rover.occupied = r.seats[0] != 0;
        r.moments.push_back({time, s});
        if (r.moments.size() > 20) r.moments.pop_front();
        if (std::find(std::begin(r.seats), std::end(r.seats), me_id_) != std::end(r.seats)) ride = id;
    }
    for (int n = in.get<std::uint8_t>(); n > 0; --n) {
        const AlienState s = in.alien();
        if (in.ok()) aliens_[s.id].hear(s, now_);
    }
    if (ride == my_rover_) return;
    if (ride) orbit_ = false;
    if (!ride && !in_rocket()) {  // step out on the left, or wherever there is room
        if (const auto* r = mine()) {
            const Vec3 side = rotate(r->rover.turned, {-1.9f, 0, 0});
            me_.at = r->rover.at + Vec3{side.x, 0, side.z};
            scenery_.push_out(me_.at, 0.35f, kStepHeight);
            // In the middle of a jump they fall from there.
            const float floor = scenery_.floor(me_.at.x, me_.at.z, r->rover.at.y + 1), y = r->rover.at.y - 0.5f;
            me_.grounded = y - floor < 0.5f;
            me_.at.y = me_.grounded ? floor : y;
            velocity_ = {r->rover.velocity.x * 0.5f, me_.grounded ? 0 : r->rover.velocity.y, r->rover.velocity.z * 0.5f};
            me_.yaw = look_yaw_;
        }
    }
    my_rover_ = ride;
    was_driving_ = false;
}

void Game::receive_tasks(Reader& in) {
    const auto total = in.get<std::uint32_t>();
    const int level = in.get<std::uint8_t>(), done = in.get<std::uint8_t>(), needed = in.get<std::uint8_t>();
    if (level != level_) scenery_.set_level(level_ = level);
    tasks_.clear();
    std::string list;
    for (int n = in.get<std::uint8_t>(); n > 0; --n) {
        Task t;
        t.id = in.get<std::uint8_t>(), t.kind = in.get<TaskKind>(), t.x = in.get<float>(), t.y = in.get<float>(), t.z = in.get<float>();
        t.progress = static_cast<float>(in.get<std::uint8_t>()) / 255;
        t.needed = in.get<std::uint8_t>(), t.workers = in.get<std::uint8_t>(), t.carrier = in.get<std::uint8_t>();
        int finished = 0;
        for (int k = in.get<std::uint8_t>(); k > 0; --k) {
            const Vec3 at{in.get<float>(), in.get<float>(), in.get<float>()};
            const bool item_done = in.get<std::uint8_t>() != 0;
            const int holder = in.get<std::uint8_t>();
            finished += item_done;
            t.items.push_back({at, item_done, holder});
        }
        if (!in.ok()) return;
        list += (list.empty() ? "" : ",") + std::string("{\"id\":") + std::to_string(t.id) + ",\"kind\":" + std::to_string(static_cast<int>(t.kind)) +
                ",\"progress\":" + number(t.progress) + ",\"needed\":" + std::to_string(t.needed) + ",\"workers\":" + std::to_string(t.workers) +
                ",\"loaded\":" + (t.carrier ? "true" : "false") + ",\"finished\":" + std::to_string(finished) + ",\"items\":" + std::to_string(t.items.size()) + "}";
        tasks_.push_back(std::move(t));
    }
    me_.carries = 0;
    for (auto& [id, other] : others_) other.person.carries = 0;
    for (const auto& t : tasks_)
        for (const auto& item : t.items) {
            const int what = t.kind == TaskKind::salvage ? 2 : 1;
            if (item.holder && item.holder == me_id_) me_.carries = what;
            else if (const auto it = others_.find(item.holder); it != others_.end()) it->second.person.carries = what;
        }
    tell("tasks", ",\"total\":" + std::to_string(total) + ",\"level\":" + std::to_string(level) + ",\"done\":" + std::to_string(done) +
                      ",\"needed\":" + std::to_string(needed) + ",\"list\":[" + list + "]");
}

void Game::send_state(bool now) {
    if (!me_id_ || (!now && now_ - sent_ < kSendEvery)) return;
    sent_ = now_;
    State s;
    s.x = me_.at.x, s.y = me_.at.y, s.z = me_.at.z;
    s.yaw = static_cast<std::uint16_t>(static_cast<int>(std::lround(me_.yaw / (2 * kPi) * 65536)) & 65535);
    s.pitch = static_cast<std::int8_t>(std::clamp(look_pitch_ / (kPi / 2), -1.0f, 1.0f) * 127);
    s.speed = static_cast<std::uint8_t>(std::min(me_.speed * 20, 255.0f));
    s.flags = static_cast<std::uint8_t>((me_.grounded ? State::grounded : 0) | (me_.jet ? State::jet : 0) | (lamp_ ? State::lamp : 0) |
                                        (me_.waving ? State::wave : 0) | (work_task_ ? State::working : 0) | (me_.aiming ? State::aiming : 0));
    s.task = static_cast<std::uint8_t>(work_task_), s.item = static_cast<std::uint8_t>(work_item_);
    Writer out(ToServer::state);
    out.state(s);
    if (driving()) {
        const Rover& r = mine()->rover;
        const Rocket& rocket = mine()->rocket;
        RoverState state;
        state.x = r.at.x, state.y = r.at.y, state.z = r.at.z;
        const float parts[] = {r.turned.x, r.turned.y, r.turned.z, r.turned.w};
        for (int i = 0; i < 4; ++i) state.turn[i] = static_cast<std::int16_t>(std::lround(parts[i] * 32767));
        state.speed = static_cast<std::int16_t>(std::clamp(r.speed * 100, -32000.0f, 32000.0f));
        state.steer = static_cast<std::int8_t>(std::clamp(r.steer * 200, -127.0f, 127.0f));
        if (in_rocket()) {
            state.speed = static_cast<std::int16_t>(length(rocket.velocity) * 100);
            state.steer = static_cast<std::int8_t>(rocket.burn * 127);
        }
        out.rover(state);
    }
    net_.send(out.take());
}

// ---- the player ----

void Game::dust(Vec3 at, int count, float speed) {
    static std::uint32_t n = 0;
    for (int i = 0; i < count; ++i) {
        const auto r = [&](int k) { return world::unit(world::hash(static_cast<int>(n), k, 8)); };
        ++n;
        const float angle = r(1) * 2 * kPi, out = speed * (0.4f + 0.6f * r(2));
        renderer_.add(Puff{at + Vec3{0, 0.03f, 0}, {out * std::cos(angle), speed * (0.3f + 0.7f * r(3)), out * std::sin(angle)}, 0.03f + 0.04f * r(4), 0.06f, 3, {0.62f, 0.6f, 0.56f}, 0.3f});
    }
}

bool Game::pulled(float dt) {
    if (!hooked_) return false;
    const Vec3 way = hook_ - me_.at - Vec3{0, 1.2f, 0};
    const float far = length(way);
    hook_time_ += dt;
    // Let go there, or when something is in the way.
    if (far < 2.2f || down_ || work_task_ || hook_time_ > 4.5f || (hook_time_ > 0.5f && far > hook_far_ - dt * 1.5f)) {
        hooked_ = false;
        velocity_ = velocity_ * 0.3f + Vec3{0, orbit_ ? 0 : 1.9f, 0};
        return false;
    }
    hook_far_ = far;
    velocity_ = mix(velocity_, way * (outpost::kHookSpeed / far), ease(7, dt));
    me_.grounded = false;
    return true;
}

// Each driver works out their own half of a bump. Empty rovers stay where they are, like a wall that gives a little.
void Game::keep_apart() {
    Rover& mine = rovers_.at(my_rover_).rover;
    for (const auto& [id, other] : rovers_) {
        if (id == my_rover_) continue;
        const bool rocket = station::is_rocket(id);
        const Vec3 gap{mine.at.x - other.rover.at.x, 0, mine.at.z - other.rover.at.z};
        const float far = length(gap), need = rocket ? 3.25f : 2.6f;
        if (far >= need || far < 0.01f || std::abs(mine.at.y - other.rover.at.y) > (rocket ? 6 : 1.6f)) continue;
        const Vec3 out = gap * (1 / far);
        mine.at += out * (need - far);
        const bool driven = !rocket && other.rover.occupied;
        if (const float into = dot(mine.velocity - (driven ? other.rover.velocity : Vec3{}), out); into < 0) mine.velocity = mine.velocity - out * (into * (driven ? 0.65f : 1.25f));
    }
}

void Game::walk(const ui::Input& input, float dt) {
    const int held = static_cast<int>(input.held);
    const Vec3 ahead{-std::sin(look_yaw_), 0, -std::cos(look_yaw_)}, right{-ahead.z, 0, ahead.x};
    Vec3 wish = ahead * input.forward + right * input.right;
    const float much = down_ ? 0 : std::min(length(wish), 1.0f);
    if (much > 0.01f) wish = normalize(wish);
    const bool runs = (held & ui::sprint) && !work_task_ && !me_.carries;
    const float fastest = work_task_ ? 0 : sighted_ > 0.5f ? 2.0f : runs ? 6.4f : 3.3f;
    const bool jump = (held & ui::jump) && !down_;

    const auto floor_at = [&](float up) { return cave_ ? cave::at(me_.at.x, me_.at.z).floor : scenery_.floor(me_.at.x, me_.at.z, me_.at.y + up); };
    const float floor = floor_at(kStepHeight);
    const Vec3 normal = normalize({world::height(me_.at.x - 0.4f, me_.at.z) - world::height(me_.at.x + 0.4f, me_.at.z), 0.8f,
                                   world::height(me_.at.x, me_.at.z - 0.4f) - world::height(me_.at.x, me_.at.z + 0.4f)});
    const bool steep = !cave_ && normal.y < 0.62f && floor <= world::height(me_.at.x, me_.at.z) + 0.01f;
    if (steep && me_.grounded)  // too steep to walk up
        if (const Vec3 down = normalize({normal.x, 0, normal.z}); dot(wish, down) < 0) wish = wish - down * dot(wish, down);
    if (pulled(dt)) {
        me_.jet = false;
    } else if (me_.grounded) {
        const Vec3 target = wish * (fastest * much);
        const float hold = ease(steep ? 1.2f : 7, dt);
        velocity_.x = mix(velocity_.x, target.x, hold), velocity_.z = mix(velocity_.z, target.z, hold);
        if (steep) velocity_ += Vec3{normal.x, 0, normal.z} * (3 * dt);
        fuel_ = std::min(1.0f, fuel_ + dt / 3.5f);
        me_.jet = false;
        if (jump && held_jump_ == 0 && !work_task_) {
            velocity_.y = 2.7f;
            me_.grounded = false;
            dust(me_.at, 10, 1.1f);
        }
    } else {
        // Not how it works without air, but the way of flying follows the way one looks.
        const float angle = std::remainder(look_yaw_ - air_yaw_, 2 * kPi);
        Vec3 flat = rotate(around({0, 1, 0}, angle), {velocity_.x, 0, velocity_.z});
        const float pace = length(flat);
        if (me_.jet) {
            if (much > 0.01f) flat = mix(flat, wish * std::max(pace, 7.5f), ease(1.9f, dt));  // otherwise straight up
        } else if (much > 0.01f) {
            flat = mix(flat, wish * std::max(pace, 1.6f), ease(1.3f, dt));
        }
        velocity_.x = flat.x, velocity_.z = flat.z;
        me_.jet = jump && held_jump_ > 0.28f && fuel_ > 0;
        if (me_.jet) {
            fuel_ = std::max(0.0f, fuel_ - dt / kFuelTime);
            velocity_.y = std::min(velocity_.y + 4.6f * dt, 6.0f);
        }
        velocity_.y -= world::kGravity * dt;
    }
    air_yaw_ = look_yaw_;
    held_jump_ = jump ? held_jump_ + dt : 0;

    me_.at += Vec3{velocity_.x * dt, velocity_.y * dt, velocity_.z * dt};
    const Vec3 free = me_.at;
    if (cave_) {
        cave::push_out(me_.at.x, me_.at.z, cavern_.open);
        if (const float roof = cave::at(me_.at.x, me_.at.z).roof - 1.95f; me_.at.y > roof) me_.at.y = roof, velocity_.y = std::min(velocity_.y, 0.0f);
    } else {
        scenery_.push_out(me_.at, 0.32f, kStepHeight);
    }
    if (my_rover_ == 0 && !cave_)
        for (const auto& [id, r] : rovers_) {  // rovers are solid too
            if (station::is_rocket(id)) {
                const float x = me_.at.x - r.rover.at.x, z = me_.at.z - r.rover.at.z, d = std::hypot(x, z);
                if (d < 1.9f && d > 0.01f && std::abs(me_.at.y - r.rover.at.y) < 5.5f) me_.at.x = r.rover.at.x + x / d * 1.9f, me_.at.z = r.rover.at.z + z / d * 1.9f;
                continue;
            }
            const Vec3 local = rotate(inverse(r.rover.turned), me_.at + Vec3{0, 0.5f, 0} - r.rover.at);
            if (std::abs(local.x) > 1.25f || std::abs(local.z) > 2 || std::abs(local.y) > 1.2f) continue;
            const Vec3 out = 1.25f - std::abs(local.x) < 2 - std::abs(local.z) ? Vec3{std::copysign(1.25f, local.x), local.y, local.z} : Vec3{local.x, local.y, std::copysign(2.0f, local.z)};
            const Vec3 to = r.rover.place(out);
            me_.at.x = to.x, me_.at.z = to.z;
        }
    if (!cave_) world::keep_in(me_.at.x, me_.at.z);
    // Whatever is in the way takes the speed towards it.
    if (const Vec3 back{me_.at.x - free.x, 0, me_.at.z - free.z}; length(back) > 1e-4f) {
        const Vec3 out = normalize(back);
        velocity_ = velocity_ - out * std::min(0.0f, dot(velocity_, out));
    }

    const float below = floor_at(kStepHeight + 0.3f);
    if (me_.grounded) {
        // Keep to the ground downhill, but fly off a crest when running at it.
        if (me_.at.y - below > 0.3f + 0.02f * length(velocity_)) me_.grounded = false, velocity_.y = 0;
        else me_.at.y = me_.at.y < below ? mix(me_.at.y, below, ease(25, dt)) : below;
        if (me_.at.y < below - 0.3f) me_.at.y = below - 0.3f;
        velocity_.y = 0;
    } else if (me_.at.y <= below) {
        dip_speed_ = std::max(velocity_.y * 0.55f, -3.0f);
        if (velocity_.y < -1.5f) dust(me_.at, static_cast<int>(-velocity_.y * 4), 0.5f - velocity_.y * 0.22f);
        me_.at.y = below;
        velocity_.y = 0;
        me_.grounded = true;
    }

    me_.speed = std::hypot(velocity_.x, velocity_.z);
    if (first_person_ || work_task_ || aiming_ > 0 || sighted_ > 0.3f || me_.jet) me_.yaw = turn_to(me_.yaw, look_yaw_, ease(work_task_ || (me_.jet && aiming_ <= 0) ? 8 : 25, dt));
    else if (much > 0.01f) me_.yaw = turn_to(me_.yaw, std::atan2(-wish.x, -wish.z), ease(9, dt));
}

// At the station. Space and shift go up and down, everything else goes where one looks.
void Game::float_about(const ui::Input& input, float dt) {
    const int held = static_cast<int>(input.held);
    const Vec3 ahead = looking(), right{std::cos(look_yaw_), 0, -std::sin(look_yaw_)};
    Vec3 wish = ahead * input.forward + right * input.right + Vec3{0, (held & ui::jump ? 1.0f : 0.0f) - (held & ui::sprint ? 1.0f : 0.0f), 0};
    if (length(wish) > 1) wish = normalize(wish);
    if (down_ || work_task_ || telescope_) wish = {};
    if (!pulled(dt)) velocity_ = mix(velocity_, wish * (me_.carries ? 5.0f : 8.5f), ease(length(wish) > 0.05f ? 1.6f : 1.1f, dt));
    me_.at += velocity_ * dt;
    Vec3 middle = me_.at + Vec3{0, 1, 0}, normal;
    if (space::push_out(middle, 0.75f, &normal)) {
        me_.at = middle - Vec3{0, 1, 0};
        velocity_ = velocity_ - normal * std::min(0.0f, dot(velocity_, normal));
    }
    const Vec3 home = space::vec(station::kMiddle), out = me_.at - home;
    if (const float far = length(out); far > station::kRange) me_.at = home + out * (station::kRange / far), velocity_ = velocity_ * 0.9f;
    me_.speed = 0, me_.grounded = false;
    me_.jet = length(wish) > 0.2f && length(velocity_ - wish * 8) > 2.5f;
    fuel_ = 1;
    me_.yaw = turn_to(me_.yaw, look_yaw_, ease(9, dt));
}

void Game::fly(const ui::Input& input, float dt) {
    Rocket& r = mine()->rocket;
    const int held = static_cast<int>(input.held);
    if (r.docked) {
        if (held & ui::jump) {
            if (now_ - undocking_ > 1) net_.send(Writer(ToServer::undock).take());
            undocking_ = now_;
        }
        return;
    }
    const float hit = r.fly({input.forward, input.right, (held & ui::jump) != 0, (held & ui::sprint) != 0, look_yaw_, look_pitch_}, dt);
    if (hit > station::kDockSpeed && now_ - bumped_ > 1.5) {
        bumped_ = now_;
        tell("bump", ",\"speed\":" + number(hit) + ",\"ground\":" + (r.ground_hit ? "true" : "false"));
    }
}

void Game::add_bolt(Vec3 from, Vec3 to, int colour, bool hit) {
    const Vec3 c = ::kColours[colour % 8];
    bolts_.push_back({from, to, c, now_ + 0.09});
    const Vec3 back = normalize(from - to);
    static std::uint32_t n = 0;
    for (int i = 0; i < (hit ? 14 : 5); ++i) {
        const auto any = [&] { return (world::unit(world::hash(static_cast<int>(++n), 2, 9)) - 0.5f) * 6; };
        renderer_.add(Puff{to, back * 2 + Vec3{any(), any() + 1, any()}, 0.05f, 0.05f, 0.45f, hit ? Vec3{1.2f, 2.6f, 0.6f} : c * 2.0f, 0.8f});
    }
}

float Game::range(Vec3 from, Vec3 ahead, float most) const {
    float far = cave_ ? cavern_.reach(from, ahead, std::min(most, 200.0f)) : space::reach(from, ahead, std::min(most, 400.0f));
    if (!cave_ && most > 400 && far > 399) far = most;
    if (!orbit_ && !cave_)
        for (float d = 1; d < far; d += 0.4f + d * 0.01f)
            if (const Vec3 p = from + ahead * d; p.y < world::height(p.x, p.z)) far = d;
    return far;
}

void Game::shoot(const ui::Input& input, float dt) {
    reload_ = std::max(0.0f, reload_ - dt), aiming_ = std::max(0.0f, aiming_ - dt);
    target_ = false, range_ = -1;
    hands_.kick = mix(hands_.kick, 0, ease(13, dt));
    if (down_ || driving() || in_rocket() || me_.carries || telescope_ || building_) return void(aiming_ = 0);
    // From the player on, not from the camera behind them.
    const Vec3 ahead = looking(), eye = renderer_.eye();
    const float start = std::max(0.0f, dot(me_.at + Vec3{0, 1.4f, 0} - eye, ahead));
    const Vec3 from = eye + ahead * start;
    float far = range(from, ahead, kLaserRange);
    if (sighted_ > 0.5f)
        if (const float d = range(from, ahead, 4000); d < (orbit_ ? 399 : cave_ ? 199 : 3999)) range_ = d;
    int which = 0;
    for (const auto& [id, a] : aliens_) {
        const Vec3 to = a.middle() - from;
        const float along = dot(to, ahead);
        // A little help with aiming, more so on a phone.
        if (along > 0 && along < far + 1 && length(to - ahead * along) < a.size() * (light_ ? 1.8f : 1.1f) + along * 0.008f) far = std::max(0.5f, along - a.size() * 0.4f), which = id;
    }
    target_ = which != 0;
    if (target_ && sighted_ > 0.5f) range_ = far;
    if (!(static_cast<int>(input.held) & ui::shoot) || reload_ > 0) return;
    reload_ = kLaserEvery + 0.01f, aiming_ = 1.2f, hands_.kick = 1, wrist_on_ = false;
    const Vec3 to = from + ahead * far, right{std::cos(look_yaw_), 0, -std::sin(look_yaw_)};
    const Vec3 up = cross(right, ahead);
    const Vec3 gun = own_eyes() ? eye + ahead * 0.9f + right * mix(0.17f, 0, sighted_) - up * mix(0.15f, 0.05f, sighted_) : me_.at + Vec3{0, me_.seated ? 0.7f : 1.42f, 0} + right * 0.28f + ahead * 0.85f;
    add_bolt(gun, to, me_.colour, which != 0);
    tell("fired");
    net_.send(Writer(ToServer::shoot).put(static_cast<std::uint8_t>(which)).put(to.x).put(to.y).put(to.z).take());
}

void Game::breathe(float dt) {
    if (down_) return;
    bool air = false;  // in the tunnels
    for (std::size_t i = 0; cave_ && i < cave::kThingCount; ++i) {
        const auto& t = cave::kThings[i];
        if (t.kind == cave::Kind::lift || (t.kind == cave::Kind::post && cavern_.states[i])) air |= cave::distance({me_.at.x, me_.at.z}, cave::place(t)) < cave::kAir;
    }
    const float far = world::far_side(me_.at.x, me_.at.z) ? std::hypot(me_.at.x - world::kFarX, me_.at.z - world::kFarZ) : 1e6f;
    const bool outpost = far < (outside_.far[0] ? outpost::kFarAirOn : outpost::kFarAir) || outside_.in_room(me_.at);
    const bool safe = my_rover_ || (!cave_ && !orbit_ && outpost) || (cave_ ? air : orbit_ ? room() >= 0 || length(me_.at - space::vec(station::kMiddle)) < 14 : std::hypot(me_.at.x, me_.at.z) < 48);
    oxygen_ = std::clamp(oxygen_ + (safe ? dt / 8 : -dt / kOxygenTime * (me_.speed > 4 ? 1.25f : 1)), 0.0f, 1.0f);
    if (oxygen_ > 0) {
        faint_ = std::max(0.0f, faint_ - dt * 0.7f);
        return;
    }
    faint_ += dt / 7;
    if (faint_ < 1) return;
    net_.send(Writer(ToServer::home).take());
    velocity_ = {};
    oxygen_ = 1;
    tell("rescued");
}

// ---- tools and building ----

bool Game::on_grid() const {
    return outside_.race == outpost::Stage::none && my_rover_ && !in_rocket() && std::hypot(me_.at.x - outpost::kGates[0].x, me_.at.z - outpost::kGates[0].z) < outpost::kGrid;
}

void Game::use_tool() {
    using outpost::Tool;
    if (driving() && on_grid()) return net_.send(Writer(ToServer::race).take());
    if (down_ || my_rover_ || telescope_ || building_) return;
    if (tool_ == Tool::none) return tell("noTool");
    double& ready = tool_ready_[static_cast<std::size_t>(tool_)];
    if (now_ < ready) return;
    Vec3 to = me_.at;
    if (tool_ == Tool::hook) {
        const Vec3 ahead = looking(), eye = renderer_.eye();
        const Vec3 from = eye + ahead * std::max(0.0f, dot(me_.at + Vec3{0, 1.4f, 0} - eye, ahead));
        float far = range(from, ahead, outpost::kHookRange);
        if (!orbit_ && !cave_)
            for (float d = 2; d < far; d += 0.3f) {  // rocks and buildings as well
                Vec3 p = from + ahead * d;
                if (scenery_.push_out(p, 0.05f, 0)) far = d;
            }
        if (far > outpost::kHookRange - 0.5f) return tell("note", ",\"text\":\"Nothing there to hook on to. It reaches 48 m.\"");
        to = hook_ = from + ahead * far;
        hooked_ = true, hook_time_ = 0, hook_far_ = 1e9f;
    }
    ready = now_ + static_cast<double>(tool_ == Tool::hook ? outpost::kHookEvery : tool_ == Tool::kit ? outpost::kKitEvery : outpost::kScanEvery);
    send_state(true);
    net_.send(Writer(ToServer::use_tool).put(to.x).put(to.y).put(to.z).take());
}

void Game::plan(const ui::Input& input) {
    if (!building_) return void(placing_ = true);
    const int held = static_cast<int>(input.held);
    if (down_ || my_rover_ || orbit_ || cave_ || me_.carries || (held & ui::sight)) {
        building_ = 0;
        return tell("planned", ",\"part\":0");
    }
    const auto kind = static_cast<outpost::Part>(building_);
    // Where the player looks, but not further than they reach.
    const Vec3 ahead = looking(), eye = renderer_.eye();
    const float most = outpost::kBuildReach, least = outpost::part(kind).radius + 1;
    float far = most;
    for (float d = 0.5f; d < 40; d += 0.25f)
        if (const Vec3 p = eye + ahead * d; p.y < world::height(p.x, p.z)) { far = std::hypot(p.x - me_.at.x, p.z - me_.at.z); break; }
    far = std::clamp(far, least, most);
    planned_.kind = kind;
    planned_.at = me_.at + Vec3{-std::sin(look_yaw_), 0, -std::cos(look_yaw_)} * far;
    planned_.yaw = planned_.aim = look_yaw_;
    planned_.at.y = outpost::stands(kind, planned_.at.x, planned_.at.z);
    const char* why = outside_.stock < static_cast<std::uint32_t>(outpost::part(kind).cost) ? "The stock is too low for that." : outpost::unfit(kind, planned_.at.x, planned_.at.z);
    for (const auto& [which, part] : outside_.parts)
        if (!why && std::hypot(part.at.x - planned_.at.x, part.at.z - planned_.at.z) < outpost::part(kind).radius + outpost::part(part.kind).radius) why = "Something already stands there.";
    may_build_ = !why;
    if (const std::string now = why ? why : ""; now != why_not_) why_not_ = now, tell("whyNot", ",\"text\":" + quoted(now));
    const bool places = (held & ui::shoot) || (static_cast<int>(input.pressed) & ui::use);
    if (!places) placing_ = false;
    if (!places || placing_ || !may_build_) return;
    const int facing = static_cast<int>(std::lround(planned_.yaw / (2 * kPi) * 256)) & 255;
    net_.send(Writer(ToServer::build).put(kind).put(planned_.at.x).put(planned_.at.z).put(static_cast<std::uint8_t>(facing)).take());
    building_ = 0, placing_ = true;
    reload_ = 0.5f;
    tell("planned", ",\"part\":0");
}

// The nearest of their own.
void Game::take_down() {
    int which = 0;
    float best = outpost::kBuildReach;
    for (const auto& [number, part] : outside_.parts)
        if (const float d = std::hypot(part.at.x - me_.at.x, part.at.z - me_.at.z); part.account == account_ && d < best) best = d, which = number;
    if (!which || orbit_ || cave_) return tell("note", ",\"text\":\"Nothing that you built is close by.\"");
    net_.send(Writer(ToServer::unbuild).put(static_cast<std::uint8_t>(which)).take());
}

void Game::find_work(const ui::Input& input, float dt) {
    using ui::Prompt;
    prompt_ = Prompt::none, prompt_value_ = 0, prompt_progress_ = 0;
    const bool pressed = static_cast<int>(input.pressed) & ui::use, held = static_cast<int>(input.held) & ui::use_held;
    const int was_task = work_task_, was_item = work_item_;
    work_task_ = 0;
    if (!me_id_) return;
    const auto say = [&](Prompt prompt, float value = 0, float progress = 0) { prompt_ = prompt, prompt_value_ = value, prompt_progress_ = progress; };
    if (telescope_) {
        say(Prompt::stop_looking);
        if (pressed || down_ || !orbit_) telescope_ = false, look_yaw_ = was_yaw_, look_pitch_ = was_pitch_;
        return;
    }
    if (down_) {
        say(Prompt::down);
        // Not at once, as people press this key in a fight.
        if (pressed && now_ - fell_ > 2) net_.send(Writer(ToServer::home).take());
        return;
    }
    if (my_rover_) {
        const Rocket& rocket = mine()->rocket;
        if (in_rocket() && !rocket.docked && rocket.altitude() > 2) return;
        say(rocket.docked ? Prompt::aboard : in_rocket() ? Prompt::landed : Prompt::leave, static_cast<float>(driving() + 2 * (driving() && on_grid())));
        if (pressed) net_.send(Writer(ToServer::leave).take());
        return;
    }
    if (building_) return say(Prompt::build, !may_build_);
    const auto away = [&](Vec3 at) { return orbit_ ? length(me_.at - at) : std::hypot(me_.at.x - at.x, me_.at.z - at.z); };
    const auto work = [&](int task, int item) {
        if (!held || (!me_.grounded && !orbit_)) return;
        work_task_ = task, work_item_ = item;
        work_time_ = was_task == task && was_item == item ? work_time_ + dt * (task == kReviving && tool_ == outpost::Tool::kit ? outpost::kKitFaster : 1) : 0;
    };
    // Someone who needs help comes before everything else.
    for (const auto& [id, other] : others_)
        if (other.person.down && !other.moments.empty() && length(other.person.at - me_.at) < kReach) {
            work(kReviving, id);
            return say(Prompt::revive, static_cast<float>(id), work_task_ ? std::min(1.0f, work_time_ / kReviveTime) : 0);
        }
    if (cave_ || (!orbit_ && !me_.carries && cave::distance({me_.at.x, me_.at.z}, cave::kStart) < cave::kUse)) {
        for (int i = 0; i < (cave_ ? cave::kThingCount : 1); ++i) {
            const auto& t = cave::kThings[i];
            const bool on = cave_ ? cavern_.states[static_cast<std::size_t>(i)] : true;
            if (cave::distance({me_.at.x, me_.at.z}, cave::place(t)) > cave::kUse || (cave_ && on)) continue;
            say(Prompt::cave, static_cast<float>(static_cast<int>(t.kind) + (on ? 8 : 0)));
            if (pressed) net_.send(Writer(ToServer::use).put(static_cast<std::uint8_t>(i)).take());
            return;
        }
        for (const auto& plate : cave::kPlates)
            if (cave_ && cave::distance({me_.at.x, me_.at.z}, plate) < cave::kPlate) say(Prompt::cave, 5);
        if (cave_) return;
    }
    if (orbit_ && length(me_.at - space::vec(station::at(station::kCapsule))) < 3.5f) {
        say(Prompt::capsule);
        if (pressed) net_.send(Writer(ToServer::home).take());
        return;
    }
    if (orbit_ && !me_.carries) {
        const Vec3 body = me_.at + Vec3{0, 1, 0};
        int which = -1;
        float near = station::kUseDistance;
        for (int i = 0; i < station::kThingCount; ++i)
            if (const float d = length(space::vec(station::at(station::kThings[i].at)) - body); d < near) near = d, which = i;
        if (which >= 0) {
            const auto& thing = station::kThings[which];
            say(Prompt::thing, static_cast<float>((1 + static_cast<int>(thing.use)) * 16 + inside_.states[static_cast<std::size_t>(which)]));
            if (!pressed) return;
            if (thing.use != station::Use::telescope) return net_.send(Writer(ToServer::use).put(static_cast<std::uint8_t>(which)).take());
            telescope_ = true, telescope_zoom_ = 9, was_yaw_ = look_yaw_, was_pitch_ = look_pitch_;
            // At the base, to begin with.
            const Vec3 down = normalize(Vec3{0, 6, 0} - telescope_at(-1));
            look_yaw_ = std::atan2(-down.x, -down.z), look_pitch_ = std::asin(down.y);
            return;
        }
        if (length(inside_.ball - body) < station::kUseDistance) {
            say(Prompt::ball);
            // Where the player looks goes along with their state, so that has to be there first.
            if (pressed) me_.yaw = look_yaw_, send_state(true), net_.send(Writer(ToServer::use).put(static_cast<std::uint8_t>(station::kBall)).take());
            return;
        }
    }
    const bool on_foot = !orbit_ && !me_.carries;
    const auto swap = [&] {  // the next tool
        const int next = static_cast<int>(tool_) % (outpost::kTools - 1) + 1;
        say(Prompt::rack, static_cast<float>(next));
        if (pressed) net_.send(Writer(ToServer::tool).put(static_cast<std::uint8_t>(next)).take());
    };
    if (on_foot && std::hypot(me_.at.x - outpost::kRack.x, me_.at.z - outpost::kRack.z) < outpost::kRackReach) return swap();
    for (const auto& f : outside_.finds)
        if (on_foot && f.kind != outpost::Find::rift && away(f.at) < outpost::kPick) {
            say(Prompt::pick, static_cast<float>(f.kind));
            if (pressed) net_.send(Writer(ToServer::pick).put(static_cast<std::uint8_t>(f.number)).take());
            return;
        }
    if (on_foot && world::far_side(me_.at.x, me_.at.z))
        for (int i = 0; i < outpost::kFarCount; ++i) {
            const auto& t = outpost::kFar[i];
            const auto at = outpost::at(t);
            if (std::hypot(me_.at.x - at.x, me_.at.z - at.z) > outpost::kFarUse) continue;
            const bool on = outside_.far[static_cast<std::size_t>(i)], lacks = t.kind == outpost::FarKind::dish && !on && !outside_.far[0];
            if (on && t.kind == outpost::FarKind::power) continue;
            say(Prompt::far, static_cast<float>(static_cast<int>(t.kind) + 8 * on + 16 * lacks));
            if (pressed && !(on && t.kind == outpost::FarKind::dish)) net_.send(Writer(ToServer::use_far).put(static_cast<std::uint8_t>(i)).take());
            return;
        }
    const Task* task = nullptr;
    int item = 0;
    float best = kReach;
    for (const auto& t : tasks_) {
        if (in_orbit(t.kind) != orbit_) continue;
        if (t.kind == TaskKind::align) {
            for (const auto& pad : t.items)
                if (away(pad.at) < kPadRadius) say(t.workers >= t.needed ? Prompt::hold_still : Prompt::wait_for_others, static_cast<float>(t.needed - t.workers), t.progress);
            continue;
        }
        if (t.kind == TaskKind::cells && me_.carries && away({t.x, 0, t.z}) < 60) say(Prompt::bring);
        if (t.kind == TaskKind::salvage && me_.carries) say(Prompt::bring, 1);
        if (t.carrier) continue;
        for (std::size_t i = 0; i < t.items.size(); ++i) {
            if (t.items[i].holder || (t.items[i].done && t.kind != TaskKind::repair && t.kind != TaskKind::nest && t.kind != TaskKind::breakers && t.kind != TaskKind::keys && t.kind != TaskKind::crane && !(t.kind == TaskKind::search && i == 0))) continue;
            if (t.kind == TaskKind::crane && i > 3) continue;  // moved from afar, not by hand
            if (me_.carries && (t.kind == TaskKind::cells || t.kind == TaskKind::salvage)) continue;
            if (const float d = away(t.items[i].at); d < best) best = d, task = &t, item = static_cast<int>(i);
        }
    }
    int rover = 0;
    float nearest = 1;
    for (const auto& [id, r] : rovers_) {
        const bool rocket = station::is_rocket(id);
        if ((orbit_ && !rocket) || (!orbit_ && rocket && r.rocket.docked)) continue;
        const float d = away(r.rover.at) / (orbit_ ? 9 : rocket ? 5 : 3.4f);
        if (d < nearest && std::find(std::begin(r.seats), std::end(r.seats), 0) != std::end(r.seats)) nearest = d, rover = id;
    }
    if (task && (!rover || best < nearest * 3.4f)) {
        const auto workers = static_cast<float>(task->workers);
        work(task->id, item);
        const auto short_work = [&](float time) { return work_task_ ? std::min(1.0f, work_time_ / time) : 0; };
        switch (task->kind) {
            case TaskKind::samples: return say(Prompt::collect, 0, short_work(kSampleTime));
            case TaskKind::repair:
                if (item == 1) return say(Prompt::generator, task->needed, task->progress);
                return say(task->items[1].done ? Prompt::repair : Prompt::wait_for_power, workers, task->progress);
            case TaskKind::drill: return say(Prompt::run_drill, 0, task->progress);
            case TaskKind::nest: return say(Prompt::generator, 2, 0);
            case TaskKind::code:
                if (item == 0) return void(work_task_ = 0), say(Prompt::read_code);
                return say(Prompt::press_pylon, static_cast<float>(item), short_work(0.55f));
            case TaskKind::relays:
                if (item < 2) return void(work_task_ = 0), say(Prompt::read_code, 1);
                return say(Prompt::press_pylon, static_cast<float>((item - 2) % kRelayPylons + 1), short_work(0.55f));
            case TaskKind::keys: return say(Prompt::turn_key, task->items[static_cast<std::size_t>(item)].done);
            case TaskKind::crane: return say(Prompt::lever, static_cast<float>(item));
            case TaskKind::search:
                if (item == 0) return void(work_task_ = 0), say(Prompt::guide);
                return say(Prompt::dig, task->items[0].done, task->items[0].done ? short_work(kDigTime) : 0);
            case TaskKind::cells:
            case TaskKind::salvage: return say(Prompt::take, task->kind == TaskKind::salvage, short_work(0.85f));
            case TaskKind::breakers: return say(Prompt::flip, task->items[static_cast<std::size_t>(item)].done, short_work(1.25f));
            default: break;
        }
        if (std::none_of(rovers_.begin(), rovers_.end(), [&](const auto& r) { return !station::is_rocket(r.first) && !r.second.rover.cargo && std::hypot(r.second.rover.at.x - task->x, r.second.rover.at.z - task->z) < kLoadDistance; })) {
            work_task_ = 0;
            return say(Prompt::bring_rover);
        }
        return say(Prompt::load, workers, task->progress);
    }
    if (rover && !me_.carries) {
        const bool taken = rovers_[rover].seats[0];
        say(station::is_rocket(rover) ? Prompt::board : taken ? Prompt::ride : Prompt::drive, taken);
        if (pressed) net_.send(Writer(ToServer::enter).put(static_cast<std::uint8_t>(rover)).take());
        return;
    }
    if (prompt_ == Prompt::none && on_foot && outside_.in_room(me_.at)) swap();
}

// ---- everyone else ----

void Game::update_others(float dt) {
    const double time = now_ + clock_ - static_cast<double>(kBehind);
    // The two moments around `time`, and how far between them it is.
    const auto around = [time](auto& moments) {
        while (moments.size() > 2 && moments[1].time <= time) moments.pop_front();
        const auto& a = moments.front();
        const auto& b = moments.size() > 1 ? moments[1] : a;
        const double span = b.time - a.time;
        const float t = span > 1e-4 ? static_cast<float>(std::clamp((time - a.time) / span, 0.0, 1.25)) : 1;
        return std::tuple{a.state, b.state, t};
    };
    for (auto& [id, shared] : rovers_) {
        Rover& r = shared.rover;
        const bool rocket = station::is_rocket(id), own = driving() && id == my_rover_ && !shared.rocket.docked;
        if (own && was_driving_) {
            // moved by drive()
        } else if (!shared.moments.empty()) {
            const auto [a, b, t] = around(shared.moments);
            const Vec3 before = r.at;
            r.at = mix(Vec3{a.x, a.y, a.z}, Vec3{b.x, b.y, b.z}, t);
            const auto quat = [](const RoverState& s) { return Quat{static_cast<float>(s.turn[0]) / 32767, static_cast<float>(s.turn[1]) / 32767, static_cast<float>(s.turn[2]) / 32767, static_cast<float>(s.turn[3]) / 32767}; };
            r.turned = blend(quat(a), quat(b), t);
            r.speed = mix(static_cast<float>(a.speed), static_cast<float>(b.speed), t) / 100;
            r.steer = mix(static_cast<float>(a.steer), static_cast<float>(b.steer), t) / 200;
            r.velocity = length(r.at - before) < 5 ? (r.at - before) * (1 / std::max(dt, 0.001f)) : Vec3{};
            if (own) r.velocity = rotate(r.turned, {0, 0, -r.speed}), r.spin = {}, was_driving_ = true;
            if (rocket) {
                shared.rocket.at = r.at, shared.rocket.turned = r.turned, shared.rocket.velocity = r.velocity;
                shared.rocket.burn = r.steer * 200 / 127, shared.rocket.puffing = 0;
                if (own) {
                    shared.rocket.velocity = now_ - undocking_ < 3 ? Vec3{0, 0, 1.6f} : Vec3{};
                    look_yaw_ = 0, look_pitch_ = std::max(look_pitch_, 0.0f);
                }
            }
        }
        if (rocket) {
            r.at = shared.rocket.at, r.turned = shared.rocket.turned, r.velocity = shared.rocket.velocity;
            continue;
        }
        r.step(renderer_, dt);
    }
    for (auto& [id, other] : others_) {
        if (other.moments.empty()) continue;
        Person& p = other.person;
        const auto [a, b, t] = around(other.moments);
        const auto yaw = [](const State& s) { return static_cast<float>(s.yaw) / 65536 * 2 * kPi; };
        p.at = mix(Vec3{a.x, a.y, a.z}, Vec3{b.x, b.y, b.z}, t);
        if (length(p.at - Vec3{b.x, b.y, b.z}) > 30) p.at = {b.x, b.y, b.z};
        p.yaw = turn_to(yaw(a), yaw(b), t);
        p.pitch = static_cast<float>(b.pitch) / 127 * kPi / 2;
        p.speed = mix(static_cast<float>(a.speed), static_cast<float>(b.speed), t) / 20;
        p.grounded = b.flags & State::grounded, p.jet = b.flags & State::jet, p.lamp = b.flags & State::lamp;
        p.waving = b.flags & State::wave, p.working = b.flags & State::working, p.seated = false;
        p.orbit = b.flags & State::orbit, p.down = b.flags & State::down, p.aiming = b.flags & State::aiming;
        // Where the ground is drawn beats what was sent, by a few centimetres.
        if (p.grounded && p.at.y > cave::kTop) p.at.y = std::max(p.at.y, world::height(p.at.x, p.at.z));
    }
    for (auto& [id, shared] : rovers_)
        for (std::size_t seat = 0; seat < kSeats; ++seat) {
            Person* p = shared.seats[seat] == me_id_ && me_id_ ? &me_ : nullptr;
            if (const auto it = others_.find(shared.seats[seat]); !p && it != others_.end()) p = &it->second.person;
            if (!p) continue;
            p->at = station::is_rocket(id) ? shared.rover.at : shared.rover.place(Rover::kSeats[seat]);
            p->seat = shared.rover.turned;
            p->seated = true, p->grounded = true, p->jet = p->working = false, p->speed = 0;
        }
}

void Game::place_camera(const ui::Input& input, float dt) {
    if (!joined_ || !placed_) {  // behind the menu: slowly round the base
        const float a = static_cast<float>(now_) * 0.025f + 0.9f;
        const Vec3 eye{46 * std::sin(a), 0, 12 + 46 * std::cos(a)};
        const float y = world::height(eye.x, eye.z) + 7.5f;
        renderer_.begin({eye.x, y, eye.z}, Vec3{-1, 3.5f, 9} - Vec3{eye.x, y, eye.z}, 1.5f);
        return;
    }
    const SharedRover* ride = mine();
    const float calm = telescope_ ? 1.35f / telescope_zoom_ : 1 / zoomed_;
    look_yaw_ = std::remainder(look_yaw_ - input.look_x * calm, 2 * kPi);
    look_pitch_ = std::clamp(look_pitch_ - input.look_y * calm, -1.45f, 1.4f);
    if (telescope_) {
        telescope_zoom_ = std::clamp(telescope_zoom_ * std::exp(input.zoom * -0.12f + input.forward * dt * 1.2f), 2.5f, 40.0f);
        me_.headless = me_.armless = false;
        return renderer_.begin(telescope_at(look_pitch_), looking(), telescope_zoom_);
    }
    still_ = std::abs(input.look_x) + std::abs(input.look_y) > 1e-4f ? 0 : still_ + dt;
    const bool sights = (static_cast<int>(input.held) & ui::sight) && can_aim();
    sighted_ = std::clamp(sighted_ + (sights ? dt : -dt) / 0.16f, 0.0f, 1.0f);
    if (sights) power_ = std::clamp(power_ * std::exp(input.zoom * -0.12f), 1.5f, 8.0f), wrist_on_ = false;
    zoomed_ = mix(1, power_, world::smooth(0, 1, sighted_));
    float& distance = ride ? rover_distance_ : distance_;
    if (!sights && !first_person_) distance = std::clamp(distance * std::exp(input.zoom * 0.12f), 1.6f, 16.0f);
    // Swing in behind, but for the driver only: passengers look where they like. A finger that is
    // lifted from a trackpad to start again is not a wish for this, so it takes a while.
    if (driving() && !in_rocket() && still_ > 3 && std::abs(ride->rover.speed) > 1.5f) {
        const Vec3 ahead = rotate(ride->rover.turned, {0, 0, -1});
        look_yaw_ = turn_to(look_yaw_, std::atan2(-ahead.x, -ahead.z), ease(1.8f, dt));
        look_pitch_ = mix(look_pitch_, -0.16f, ease(0.8f, dt));
    }
    const Vec3 ahead{-std::sin(look_yaw_) * std::cos(look_pitch_), std::sin(look_pitch_), -std::cos(look_yaw_) * std::cos(look_pitch_)};
    const Vec3 right{std::cos(look_yaw_), 0, -std::sin(look_yaw_)};
    const float shakes = orbit_ || cave_ ? 0 : outside_.shake * motion_ * 0.11f, when = static_cast<float>(std::fmod(now_, 100.0));
    const Vec3 jolt = (right * std::sin(when * 41) + Vec3{0, std::sin(when * 53 + 1), 0}) * shakes;
    if (in_rocket()) {
        const Rocket& r = ride->rocket;
        me_.headless = me_.armless = false;
        // The camera in the nose is the one to dock with.
        if (nose_) return renderer_.begin(r.at + r.nose() * (station::kNose + 0.3f), r.docked ? ahead : std::abs(r.nose().y) > 0.97f ? normalize(r.nose() + Vec3{-std::sin(look_yaw_), 0, -std::cos(look_yaw_)} * 0.3f) : r.nose(), 1.2f);
        Vec3 eye = r.at + Vec3{0, 2.5f, 0} - ahead * (rover_distance_ * 2.6f);
        eye.y = std::max(eye.y, world::height(eye.x, eye.z) + 0.6f);
        pivot_ = me_.at;
        return renderer_.begin(eye, ahead, 1.5f);
    }
    const Vec3 want = ride ? ride->rover.at + Vec3{0, 1.25f, 0} : me_.at + Vec3{0, 1.55f, 0};
    pivot_ = length(want - pivot_) > 6 ? want : Vec3{want.x, mix(pivot_.y, want.y, ease(ride ? 9 : 14, dt)), want.z};

    me_.headless = first_person_, me_.armless = first_person_ && (!me_.seated || me_.aimed > 0.05f || sighted_ > 0);
    if (first_person_) {
        // Knees give way on landing, steps move the head a little, and going sideways tilts it.
        dip_speed_ += (-dip_ * 130 - dip_speed_ * 15) * dt;
        dip_ = std::clamp(dip_ + dip_speed_ * dt, -0.4f, 0.1f);
        roll_ = mix(roll_, ride || orbit_ ? 0 : input.right * -0.012f, ease(6, dt));
        const float walks = ride ? 0 : std::min(me_.moving, 1.5f) * motion_ / zoomed_, fallen = ride ? 0 : me_.fallen;
        const Vec3 eye = ride ? me_.at + rotate(me_.seat, {0, 0.8f, -0.05f}) : Vec3{me_.at.x, pivot_.y + mix(kEyeHeight, orbit_ ? 1.2f : 0.45f, fallen) - 1.55f + dip_ * motion_ - std::abs(std::cos(me_.phase)) * 0.03f * walks, me_.at.z} + Vec3{-std::sin(look_yaw_), 0, -std::cos(look_yaw_)} * (0.12f + 0.2f * world::smooth(0.3f, 1.2f, -look_pitch_)) + right * (std::sin(me_.phase) * 0.018f * walks);
        renderer_.begin(eye + jolt * 0.6f, ahead, focal_ * zoomed_, std::sin(when * 37) * shakes * 0.25f + (roll_ + std::sin(me_.phase) * 0.004f * walks) * motion_ + fallen * 0.5f);
        return;
    }
    const Vec3 shoulder = pivot_ + right * (ride ? 0.0f : mix(0.6f, 0.95f, me_.aimed));
    // Come closer where a hill is in the way.
    float back = distance;
    for (float d = 0.4f; d < distance; d += 0.4f) {
        const Vec3 p = shoulder - ahead * d;
        Vec3 clear = p;
        if (cave_ ? cavern_.blocked(p) : orbit_ ? space::push_out(clear, 0.3f) : p.y < world::ground(p.x, p.z, 0.5f).height + 0.25f) {
            back = std::max(0.7f, d - 0.4f);
            break;
        }
    }
    Vec3 eye = shoulder - ahead * back;
    if (cave_) {
        const auto here = cave::at(eye.x, eye.z);
        if (cavern_.blocked(eye)) eye = pivot_ - ahead * 0.3f;  // the shoulder itself is in the rock
        else eye.y = std::clamp(eye.y, here.floor + 0.25f, std::max(here.floor + 0.25f, here.roof - 0.25f));
    } else {
        eye.y = std::max(eye.y, world::height(eye.x, eye.z) + 0.25f);
    }
    renderer_.begin(eye + jolt, ahead, 1.55f * zoomed_);
}

// ---- drawing ----

void Game::draw_hands(const ui::Input& input, float dt, float time) {
    const bool gun = can_aim(), runs = me_.speed > 4.6f && me_.grounded && aiming_ <= 0;
    hands_.sighted = sighted_, hands_.bob = motion_;
    hands_.lowered = mix(hands_.lowered, me_.carries ? 0 : !gun ? 1.0f : runs ? 0.45f : 0, ease(9, dt));
    hands_.wrist = std::clamp(hands_.wrist + (wrist_on_ && !down_ && !me_.seated && !me_.carries && !work_task_ ? dt : -dt) / 0.28f, 0.0f, 1.0f);
    const auto follow = [&](float& sway, float look) { sway = mix(sway, std::clamp(look / std::max(dt, 0.004f) * 0.009f, -0.035f, 0.035f) * motion_, ease(8, dt)); };
    follow(hands_.sway_x, -input.look_x);
    follow(hands_.sway_y, input.look_y);
    if (!own_eyes() || down_ || (me_.seated && !me_.armless)) return;
    if (hands_.wrist > 0 && now_ - wrist_drawn_ > 0.2) wrist_drawn_ = now_, ui::draw_wrist(renderer_.screen_picture());
    me_.draw_hands(renderer_, time, hands_);
}

void Game::draw_tasks() {
    const float pulse = 0.75f + 0.25f * std::sin(static_cast<float>(now_) * 3);
    const bool blink = std::fmod(now_, 1.0) < 0.5;
    const Vec3 green{0.3f, 1, 0.5f}, red{1, 0.25f, 0.1f};
    const auto standing = [](Vec3 at) { return move({at.x, world::height(at.x, at.z), at.z}); };
    const bool below = renderer_.underground();
    for (const auto& b : built_) {  // what finished tasks have left
        if (below) break;
        if (length(b.at - renderer_.eye()) > 2500) continue;
        switch (b.kind) {
            case TaskKind::repair: renderer_.add(model::mast, move(b.at), green, blink ? 2.0f : 0.8f); break;
            case TaskKind::align: renderer_.add(model::sensor, move(b.at) * turn_y(2.7f), green, 1.5f); break;
            case TaskKind::drill: renderer_.add(model::drill, move(b.at), green, 1.2f); break;
            case TaskKind::cells: renderer_.add(model::reactor, move(b.at), {0.3f, 0.9f, 1}, 2 + pulse); break;
            default: break;
        }
    }
    for (const auto& t : tasks_) {
        if (below) break;
        const Vec3 colour = kTaskColours[static_cast<int>(t.kind)];
        Vec3 at{t.x, t.y, t.z};
        if (t.carrier) at = {0, 0, 0};
        const float d = length(at - me_.at);
        if (!in_orbit(t.kind)) renderer_.add(Beam{at, 1.6f + d * 0.012f, 190, colour, 0.55f * world::smooth(18, 60, d)});
        switch (t.kind) {
            case TaskKind::samples:
                for (const auto& item : t.items) {
                    if (item.done) continue;
                    renderer_.add(model::sample, standing(item.at) * turn_y(item.at.x), colour, pulse * 1.6f);
                    renderer_.add(Beam{item.at, 0.35f, 9, colour, 0.5f});
                }
                break;
            case TaskKind::repair:
                renderer_.add(model::mast, standing(at), mix(red, green, t.progress), blink ? 2.0f : 0.2f);
                if (t.items.size() > 1) renderer_.add(model::generator, standing(t.items[1].at) * turn_y(t.x), t.items[1].done ? green : red, t.items[1].done ? 2.5f : pulse);
                break;
            case TaskKind::align:
                renderer_.add(model::sensor, standing(at) * turn_y(0.5f + t.progress * 2.2f), green, 0.4f + t.progress * 2);
                for (const auto& pad : t.items) {
                    renderer_.add(model::ring, standing(pad.at) * move({0, 0.12f, 0}) * scale(kPadRadius), pad.done ? green : Vec3{1, 0.85f, 0.4f}, pad.done ? 2 : pulse);
                    renderer_.add(Beam{pad.at, 0.6f, 6, pad.done ? colour : Vec3{1, 0.8f, 0.35f}, 0.5f});
                }
                break;
            case TaskKind::haul:
                if (!t.carrier) renderer_.add(model::pod, standing(at), {1, 0.85f, 0.95f}, pulse * 1.5f);
                break;
            case TaskKind::drill:
                renderer_.add(model::drill, standing(at) * move({0, t.workers ? 0.05f * std::sin(static_cast<float>(now_) * 40) : 0, 0}), t.workers ? green : red, t.workers ? 2.5f : pulse);
                if (t.workers && d < 80) dust(at, 2, 2.2f);
                break;
            case TaskKind::code:
                renderer_.add(model::terminal, standing(at), {0.5f, 0.7f, 1}, pulse * 2);
                for (std::size_t i = 1; i < t.items.size() && i <= 4; ++i) {
                    renderer_.add(model::pylon, standing(t.items[i].at), kPylons[i - 1], t.items[i].done ? 4.0f : 0.7f);
                    renderer_.add(Beam{t.items[i].at, 0.5f, t.items[i].done ? 14.0f : 6.0f, kPylons[i - 1], t.items[i].done ? 0.9f : 0.3f});
                }
                break;
            case TaskKind::nest:  // the server draws the nest itself, as one of its aliens
                if (t.items.empty()) break;
                renderer_.add(model::generator, standing(t.items[0].at) * turn_y(t.x), t.items[0].done ? green : red, t.items[0].done ? 2.5f : pulse);
                if (!t.items[0].done)
                    for (int i = 0; i < 3; ++i) renderer_.add(model::ring, move(at + Vec3{0, 0.8f + 1.3f * static_cast<float>(i), 0}) * scale(5.4f - 0.9f * static_cast<float>(i * i) * 0.6f), {0.8f, 0.3f, 1}, 1.2f + pulse);
                break;
            case TaskKind::cells:
                renderer_.add(model::reactor, standing(at), {0.3f, 0.9f, 1}, 0.1f + t.progress * 2);
                for (const auto& item : t.items)
                    if (!item.done && !item.holder) {
                        renderer_.add(model::cell, standing(item.at), {0.4f, 0.9f, 1}, pulse * 2);
                        renderer_.add(Beam{item.at, 0.4f, 9, colour, 0.5f});
                    }
                break;
            case TaskKind::salvage:
                for (const auto& item : t.items)
                    if (!item.done && !item.holder) renderer_.add(model::crate, move(item.at + Vec3{0, 0.8f, 0}) * turn(around(normalize({1, item.at.x, 0.5f}), static_cast<float>(std::fmod(now_ * 0.4, 6.2832)))) * scale(1.5f), {0.4f, 0.9f, 1}, pulse * 2.5f);
                break;
            case TaskKind::breakers:
                for (const auto& item : t.items) renderer_.add(model::breaker, move(item.at), item.done ? green : red, item.done ? 2.5f : pulse * 1.5f);
                break;
            case TaskKind::purge: break;
            case TaskKind::relays:
                for (std::size_t i = 0; i < t.items.size(); ++i) {
                    const auto& item = t.items[i];
                    if (i < 2) {
                        renderer_.add(model::terminal, standing(item.at), {0.5f, 0.7f, 1}, pulse * 2);
                        continue;
                    }
                    const Vec3 mark = kPylons[(i - 2) % kRelayPylons];
                    renderer_.add(model::pylon, standing(item.at), mark, item.done ? 4.0f : 0.7f);
                    renderer_.add(Beam{item.at, 0.5f, item.done ? 14.0f : 6.0f, mark, item.done ? 0.9f : 0.3f});
                }
                break;
            case TaskKind::keys:
                for (const auto& item : t.items) renderer_.add(model::breaker, standing(item.at) * move({0, 0.8f, 0}), item.done ? green : red, item.done ? 3.0f : pulse);
                break;
            case TaskKind::crane: {
                if (t.items.size() < 6) break;
                renderer_.add(model::terminal, standing(at), {0.5f, 0.7f, 1}, pulse * 2);
                for (std::size_t i = 0; i < 4; ++i) renderer_.add(model::breaker, standing(t.items[i].at) * move({0, 0.8f, 0}) * turn_y(-static_cast<float>(i) * kPi / 2), t.items[i].done ? green : colour, t.items[i].done ? 3.0f : pulse);
                // Only for whoever is there: telling the other what happens is the whole point.
                const Vec3 yard = t.items[5].at;
                if (std::hypot(yard.x - me_.at.x, yard.z - me_.at.z) > 110) break;
                Vec3& load = loads_.try_emplace(t.id, t.items[4].at).first->second;
                load = length(load - t.items[4].at) > 12 ? t.items[4].at : mix(load, t.items[4].at, 0.12f);
                renderer_.add(model::crate, move({load.x, world::height(load.x, load.z) + 1.6f, load.z}) * scale(1.8f), t.items[4].done ? green : colour, pulse * 2);
                renderer_.add(Beam{{load.x, world::height(load.x, load.z) + 2, load.z}, 0.25f, 60, {0.7f, 0.85f, 1}, 0.6f});
                renderer_.add(model::ring, standing(yard) * move({0, 0.15f, 0}) * scale(kLoadRadius + 0.6f), green, 1 + pulse);
                renderer_.add(Beam{yard, 0.6f, 12, green, 0.5f});
                break;
            }
            case TaskKind::search:
                for (std::size_t i = 0; i < t.items.size(); ++i) {
                    const auto& item = t.items[i];
                    if (i == 0) renderer_.add(model::sensor, standing(item.at) * turn_y(static_cast<float>(std::fmod(now_ * 0.5, 6.2832))), item.done ? green : colour, item.done ? 2.0f : pulse);
                    else if (item.done) renderer_.add(model::cell, standing(item.at) * scale(1.6f), green, 2.5f);
                    // Unmarked until someone nearly stands on it.
                    else if (std::hypot(item.at.x - me_.at.x, item.at.z - me_.at.z) < 9) renderer_.add(model::cell, standing(item.at) * move({0, -0.3f, 0}) * turn_x(0.5f), colour, pulse);
                }
                break;
        }
        // The other site has a light of its own.
        if (const Vec3* other = other_site(t)) {
            const float away = length(*other - me_.at);
            renderer_.add(Beam{*other, 1.6f + away * 0.012f, 190, colour, 0.55f * world::smooth(18, 60, away)});
        }
    }
    std::erase_if(loads_, [&](const auto& l) { return std::none_of(tasks_.begin(), tasks_.end(), [&](const Task& t) { return t.id == l.first && t.kind == TaskKind::crane; }); });
    for (const auto& b : bolts_) {
        const Vec3 way = b.to - b.from;
        renderer_.add(model::bolt, move(b.from) * turn(upright(normalize(way))) * scale(Vec3{0.028f, length(way), 0.028f}), mix(b.colour, {1, 1, 1}, 0.25f), 7);
    }
}

void Game::report() {
    labels_.clear();
    const auto label = [&](ui::Kind kind, int id, Vec3 at) {
        ui::Label l{static_cast<float>(kind), static_cast<float>(id), 0, 0, length(at - me_.at), 0, at.x, at.z};
        l.visible = renderer_.on_screen(at, l.screen_x, l.screen_y) && l.screen_x > 0 && l.screen_x < 1 && l.screen_y > 0 && l.screen_y < 1;
        labels_.push_back(l);
    };
    if (cave_) {
        // Only what is close, and those the radio reaches. The way back shows while the base is in reach.
        for (int i = 0; i < cave::kThingCount; ++i) {
            const auto& t = cave::kThings[i];
            const Vec3 at = Cavern::on_floor(t, t.kind == cave::Kind::lift ? 3.9f : t.kind == cave::Kind::post ? 3 : 1.8f);
            const float far = length(at - me_.at);
            const bool on = cavern_.states[static_cast<std::size_t>(i)];
            if (far < 16 && !(on && t.kind == cave::Kind::crystal) && cavern_.reach(me_.at + Vec3{0, 1.5f, 0}, normalize(at - me_.at - Vec3{0, 1.5f, 0}), far) > far - 2) label(ui::Kind::cave, static_cast<int>(t.kind) * 32 + i, at);
        }
        for (const auto& [id, other] : others_)
            if (!other.moments.empty() && other.person.at.y < cave::kTop && linked_ >> (id - 1) & 1) label(ui::Kind::person, id, other.person.at + Vec3{0, 2.25f, 0});
    }
    const auto over = [](float x, float z, float up) { return Vec3{x, world::height(x, z) + up, z}; };
    if (!cave_) {
    label(ui::Kind::base, 0, {0, 9.4f, 0});
    if (!orbit_) label(ui::Kind::cave, 32, over(cave::kStart.x, cave::kStart.z, 4.6f));
    const bool up = orbit_ || (in_rocket() && me_.at.y > 700);
    if (!orbit_) label(ui::Kind::station, 0, space::vec(station::kMiddle) + Vec3{0, 24, 0});
    for (const auto& t : tasks_)
        if (!in_orbit(t.kind)) {
            if (const Vec3* other = other_site(t); other && !up) {
                label(ui::Kind::site, t.id * 2, over(t.x, t.z, 4.5f));
                label(ui::Kind::site, t.id * 2 + 1, over(other->x, other->z, 4.5f));
            } else if (!up) label(ui::Kind::task, t.id, t.carrier ? Vec3{0, 6, 22} : over(t.x, t.z, t.kind == TaskKind::repair || t.kind == TaskKind::drill ? 9 : 4.5f));
        }
    for (const auto& t : tasks_) {
        if (t.kind == TaskKind::relays)
            for (std::size_t i = 2; i < t.items.size(); ++i)
                if (length(t.items[i].at - me_.at) < 90) label(ui::Kind::pylon, static_cast<int>(i - 2) % kRelayPylons + 1, t.items[i].at + Vec3{0, 3.8f, 0});
        if (in_orbit(t.kind) != orbit_ || length(Vec3{t.x, t.y, t.z} - me_.at) > 140) continue;
        const bool guided = t.kind == TaskKind::samples || t.kind == TaskKind::cells || t.kind == TaskKind::salvage;
        for (std::size_t i = 0; i < t.items.size(); ++i) {
            const auto& item = t.items[i];
            const int id = t.id * 16 + static_cast<int>(i);
            if (guided && !item.done && !item.holder) label(ui::Kind::item, id, item.at + Vec3{0, 0.9f, 0});
            if (t.kind == TaskKind::code && i) label(ui::Kind::pylon, static_cast<int>(i), item.at + Vec3{0, 3.8f, 0});
            if ((t.kind == TaskKind::repair && i == 1) || t.kind == TaskKind::nest) label(ui::Kind::helper, id, item.at + Vec3{0, 2, 0});
            if (t.kind == TaskKind::crane && i < 4) label(ui::Kind::lever, static_cast<int>(i), item.at + Vec3{0, 2.2f, 0});
            if (t.kind == TaskKind::breakers) label(ui::Kind::breaker, id * 2 + item.done, item.at + Vec3{0, 1.6f, 0});
        }
    }
    for (const auto& [id, a] : aliens_)
        if (length(a.at - me_.at) < 220 && a.kind != AlienKind::nest) label(ui::Kind::alien, id, a.middle() + Vec3{0, a.size(), 0});
    for (const auto& [id, until] : sos_)
        if (const auto it = others_.find(id); it != others_.end()) label(ui::Kind::sos, id, it->second.person.at + Vec3{0, 3, 0});
    for (int i = 0; i < world::kLandmarkCount; ++i) {
        const auto& mark = world::kLandmarks[i];
        const bool known = found_ >> i & 1;
        if (known || std::hypot(mark.x - me_.at.x, mark.z - me_.at.z) < 750) label(ui::Kind::landmark, known ? i : i + 100, over(mark.x, mark.z, 7));
    }
    for (const auto& [id, other] : others_)
        if (!other.moments.empty() && other.person.at.y > cave::kTop) label(ui::Kind::person, id, other.person.at + Vec3{0, other.person.seated ? 1.3f : 2.25f, 0});
    for (const auto& [id, r] : rovers_)
        if (id != my_rover_ && !up) label(ui::Kind::rover, id, r.rover.at + Vec3{0, station::is_rocket(id) ? 6.0f : 2.1f, 0});
    if (orbit_)
        for (int i = 0; i < station::kThingCount; ++i)
            // One name is enough for a row of the same.
            if (const auto& thing = station::kThings[i]; !(thing.use == station::Use::bell && thing.which != 2) && !(thing.use == station::Use::plant && thing.which % 2))
                if (const Vec3 at = space::vec(station::at(thing.at)); length(at - me_.at) < 9) label(ui::Kind::thing, (1 + static_cast<int>(thing.use)) * 32 + i, at + Vec3{0, 0.5f, 0});
    for (const auto& p : pings_) label(ui::Kind::ping, p.id, p.at + Vec3{0, 2, 0});
    const bool far = world::far_side(me_.at.x, me_.at.z);
    if (in_rocket() && !far) label(ui::Kind::far, 0, over(world::kFarX, world::kFarZ, 12));
    for (int i = 0; far && i < outpost::kFarCount; ++i) {
        const auto at = outpost::at(outpost::kFar[i]);
        label(ui::Kind::far, static_cast<int>(outpost::kFar[i].kind) * 32 + i * 2 + (outside_.far[static_cast<std::size_t>(i)] ? 1 : 0), over(at.x, at.z, outpost::kFar[i].kind == outpost::FarKind::dish ? 9 : 3.4f));
    }
    if (!orbit_) {
        for (const auto& f : outside_.finds)
            if (f.kind == outpost::Find::rift || length(f.at - me_.at) < 250) label(ui::Kind::find, static_cast<int>(f.kind) * 256 + f.number, f.at + Vec3{0, 1.2f, 0});
        if (std::hypot(me_.at.x - outpost::kRack.x, me_.at.z - outpost::kRack.z) < 40) label(ui::Kind::rack, 0, over(outpost::kRack.x, outpost::kRack.z, 2.3f));
        if (const int gate = outside_.next_gate(me_id_); gate >= 0) label(ui::Kind::gate, gate + 1, over(outpost::kGates[gate].x, outpost::kGates[gate].z, 5));
        else if (!up && outside_.race != outpost::Stage::on) label(ui::Kind::gate, 0, over(outpost::kGates[0].x, outpost::kGates[0].z, 5));
    }
    }
    for (std::size_t i = 0; i < outside_.marks.size(); ++i)
        if (const auto& m = outside_.marks[i]; (m.at.y < cave::kTop) == cave_ && !orbit_) label(ui::Kind::scan, static_cast<int>(m.what) * 64 + static_cast<int>(i), m.at + Vec3{0, 1.4f, 0});

    auto* ride = mine();
    ui::Frame f{};
    f.oxygen = oxygen_, f.fuel = fuel_;
    f.speed = in_rocket() ? length(ride->rocket.velocity) : ride ? std::abs(ride->rover.speed) : orbit_ ? length(velocity_) : me_.speed;
    f.heading = look_yaw_;
    f.x = me_.at.x, f.z = me_.at.z;
    f.mode = cave_ ? 6 : orbit_ ? 5 : !ride ? 0 : (driving() ? 1.0f : 2.0f) + (in_rocket() ? 2.0f : 0.0f);
    f.health = health_, f.down = down_, f.target = target_, f.port = -1;
    if (in_rocket()) {
        f.up = std::max(0.0f, ride->rocket.altitude());
        const auto docking = ride->rocket.docking(ports_taken());
        f.port = docking.distance, f.closing = docking.closing, f.angle = docking.angle, f.side = docking.side;
    }
    f.prompt = static_cast<float>(prompt_), f.prompt_value = prompt_value_, f.progress = prompt_progress_;
    f.jet = me_.jet, f.motor = ride && !in_rocket() ? std::min(1.0f, std::abs(ride->rover.speed) / 14) : -1;
    if (in_rocket()) f.jet = ride->rocket.burn > 0.1f || ride->rocket.puffing > 0.3f;
    f.steps = static_cast<float>(me_.steps), f.effort = std::min(1.0f, me_.speed / 6) + (oxygen_ < 0.12f ? 1 : 0);
    f.first = own_eyes() ? hands_.wrist > 0.3f ? 2.0f : 1.0f : 0.0f, f.sighted = sighted_ > 0.5f, f.range = range_, f.power = power_;
    f.wait = static_cast<float>(std::max(0.0, tool_ready_[static_cast<std::size_t>(tool_)] - now_)), f.building = static_cast<float>(building_);
    f.connected = me_id_ != 0, f.labels = static_cast<float>(labels_.size());
    ui::show(f, labels_.data());
}

// Draws fewer pixels on a machine that cannot keep up, and more again once it can.
void Game::adapt(float dt) {
    if (dt > 0.2f) return;  // the page was hidden, or something else held it up
    Pace& p = pace_;
    p.span += dt, ++p.frames;
    if (p.span < 3) return;
    const float slow = p.span / static_cast<float>(p.frames);
    p.span = 0, p.frames = 0;
    if (p.held > 0) --p.held;
    if (p.skip > 0) return void(--p.skip);
    const auto use = [&](float scale) { renderer_.set_scale(scale_ = scale), p.skip = 1; };
    if (slow > 0.027f) {
        p.good = 0;
        if (std::exchange(p.raised, false)) p.wait = std::min(p.wait * 2, 200);  // that was too early
        if (p.held > 0) return;
        if (!p.lowered) p.before = slow, p.from = scale_;
        if (p.lowered >= 2 && slow > p.before * 0.92f) {  // it is not the pixels that take long
            use(p.from), p.lowered = 0, p.held = 200;
            return;
        }
        if (scale_ > 0.5f) use(std::max(0.5f, scale_ * 0.82f)), ++p.lowered;
    } else {
        p.lowered = 0, ++p.good;
        if (p.good > 2) p.raised = false;
        if (slow < 0.0195f && scale_ < 1 && p.good >= p.wait) use(std::min(1.0f, scale_ / 0.82f)), p.good = 0, p.raised = true;
    }
}

void Game::frame() {
    const double now = emscripten_get_now() / 1000;
    const float real = static_cast<float>(now - last_), dt = std::clamp(real, 0.001f, 0.05f);
    last_ = now_ = now;
    ui::Input input;
    ui::read(input);
    const int pressed = static_cast<int>(input.pressed);

    if (lost_) return send_state();  // the others still see them standing there
    if (!shown_ || restoring_) {
        // Everything near the base first, so that the menu opens on a finished picture.
        terrain_->update(joined_ && placed_ ? Vec3{me_.at.x, world::height(me_.at.x, me_.at.z) + 2, me_.at.z} : Vec3{35, 8, 40}, 2);
        terrain_->follow_sun(outside_.time(now_));
        if (!shown_) ui::loading(terrain_->loaded());
        if (!terrain_->ready()) return send_state();
        if (std::exchange(restoring_, false)) tell("graphics", ",\"lost\":false");
        if (!std::exchange(shown_, true)) ui::ready(terrain_->relief().data(), terrain_->relief_size());
    }
    if (joined_ && placed_) {
        if (pressed & ui::lamp) lamp_ = !lamp_;
        if (pressed & ui::camera) {
            if (in_rocket()) nose_ = !nose_;
            else first_person_ = !first_person_, tell("view", std::string(",\"first\":") + (first_person_ ? "true" : "false"));
        }
        if (!in_rocket()) nose_ = false;
        if (pressed & ui::wrist) {
            wrist_on_ = !wrist_on_ && own_eyes() && !me_.seated;
            if (!own_eyes()) tell("noWrist");
        }
        if (pressed & ui::wave) waving_ = 2.6f;
        waving_ = std::max(0.0f, waving_ - dt);
        me_.lamp = lamp_, me_.waving = waving_ > 0, me_.pitch = look_pitch_;
        find_work(input, dt);
        me_.working = work_task_ != 0, me_.orbit = orbit_, me_.down = down_;
        plan(input);
        if ((pressed & ui::tool) && me_id_) use_tool();
        if ((pressed & ui::sos) && me_id_) net_.send(Writer(ToServer::sos).take());
        // A stall must not turn into slow motion, so make up for up to a quarter of a second.
        int parts = std::clamp(static_cast<int>(std::ceil(std::min(real, 0.25f) / 0.02f)), 1, 13);
        const float part = std::min(real, 0.25f) / static_cast<float>(parts);
        const bool drives = driving() && was_driving_;
        if (!my_rover_) me_.seated = false;
        for (; parts > 0; --parts) {
            if (in_rocket()) {
                if (drives) fly(input, part);
            } else if (drives) {
                mine()->rover.drive(scenery_, input.forward, input.right, static_cast<int>(input.held) & ui::brake, part);
                keep_apart();
            } else if (orbit_) float_about(input, part);
            else if (!my_rover_) walk(input, part);
        }
        breathe(dt);
    }
    update_others(dt);
    std::erase_if(pings_, [&](const Ping& p) { return now_ > p.until; });

    const int steps = me_.steps;
    const auto time = static_cast<float>(std::fmod(now_, 1000.0));
    me_.step(dt, time);
    renderer_.set_sun([&] { const auto sun = world::sun(outside_.time(now_)); return Vec3{sun.x, sun.y, sun.z}; }());
    place_camera(input, dt);
    if (joined_ && placed_ && me_id_) shoot(input, dt);
    me_.aiming = aiming_ > 0 || sighted_ > 0.5f;
    std::erase_if(bolts_, [&](const Bolt& b) { return now_ > b.until; });
    std::erase_if(sos_, [&](const auto& s) { return now_ > s.second; });
    std::erase_if(aliens_, [&](const auto& a) { return now_ - a.second.seen > 0.6; });
    const auto footprint = [&](const Person& p) {
        const float side = p.steps % 2 ? 0.12f : -0.12f;
        const Vec3 at = p.at + rotate(around({0, 1, 0}, p.yaw), {side, 0, -0.1f});
        renderer_.add(Mark{at.x, at.z, p.yaw + side * 0.5f, 0, 0});
        dust(at, p.speed > 4 ? 5 : 2, 0.35f + p.speed * 0.13f);
    };
    if (me_.steps != steps) footprint(me_);

    // Where on the ground the player points.
    if ((pressed & ui::point_out) && joined_ && placed_ && !cave_) {
        const Vec3 ahead{-std::sin(look_yaw_) * std::cos(look_pitch_), std::sin(look_pitch_), -std::cos(look_yaw_) * std::cos(look_pitch_)};
        for (float d = 3, step = 0.5f; d < 2500; d += step, step = 0.4f + d * 0.01f) {
            const Vec3 p = renderer_.eye() + ahead * d;
            if (p.y > world::height(p.x, p.z)) continue;
            point_at(p.x, p.z);
            break;
        }
    }

    const bool below = renderer_.underground();
    Vec3 above = renderer_.eye();
    if (below) above.y = world::height(above.x, above.z) + 2;  // so that the surface is there when the lift comes up
    terrain_->update(above, quality_ == 0 ? 1.0f : quality_ == 1 || light_ ? 1.5f : quality_ == 2 ? 2.1f : 2.6f);
    terrain_->follow_sun(outside_.time(now_));
    cavern_.step(dt);
    if (const float far = outside_.step(renderer_, me_.at, now_, dt); far >= 0 && far < 400 && !cave_ && !orbit_) tell("strike", ",\"far\":" + number(far));
    if (below) {
        cavern_.draw(renderer_, time);
    } else {
        scenery_.draw(renderer_, renderer_.eye(), light_ ? std::min(quality_, 1) : quality_);
        space::draw(renderer_, time);
        Cavern::draw_heads(renderer_);
        outside_.draw(renderer_, now_, outside_.next_gate(me_id_), my_rover_ && !in_rocket());
        if (building_) {
            Outside::draw_part(renderer_, planned_, time);
            renderer_.add(model::ring, move(planned_.at + Vec3{0, 0.35f, 0}) * scale(outpost::part(planned_.kind).radius), may_build_ ? Vec3{0.3f, 1, 0.5f} : Vec3{1, 0.2f, 0.1f}, 3);
        }
    }
    for (const auto& rope : outside_.ropes) {
        const auto it = others_.find(rope.who);
        const bool own = rope.who == me_id_;
        if ((!own && it == others_.end()) || (own && !hooked_)) continue;
        const Vec3 from = (own ? me_.at : it->second.person.at) + Vec3{0, 1.1f, 0}, way = rope.to - from;
        const float long_ = length(way);
        if (long_ < 0.5f || long_ > 80) continue;
        renderer_.add(model::bolt, move(from) * turn(upright(way * (1 / long_))) * scale(Vec3{0.014f, long_, 0.014f}), {0.9f, 0.9f, 0.85f}, 0.25f);
        renderer_.add(model::hook, move(rope.to) * turn(upright(way * (1 / long_))) * turn_x(kPi / 2) * scale(1.4f));
    }
    if (cave_ && now_ - seen_ > 0.25) {
        seen_ = now_;
        cavern_.see(me_.at, lamp_);
        for (const auto& [id, other] : others_)
            if (!other.moments.empty() && other.person.at.y < cave::kTop && linked_ >> (id - 1) & 1) cavern_.see(other.person.at, other.person.lamp);
    }
    inside_.step(dt);
    if (length(space::vec(station::kMiddle) - renderer_.eye()) < 400) inside_.draw(renderer_, time);
    if (const int now_in = joined_ && placed_ ? room() : -1; now_in != room_) {
        room_ = now_in;
        const char* name = room_ >= 0 ? station::kRooms[room_].name : nullptr;
        tell("room", ",\"room\":" + std::to_string(room_) + ",\"name\":" + quoted(name ? name : ""));
    }
    for (auto& [id, a] : aliens_) {
        a.step(dt);
        if (length(a.at - renderer_.eye()) < 500) a.draw(renderer_, time);
    }
    for (auto& [id, r] : rovers_)
        if (!below && length(r.rover.at - renderer_.eye()) < 2500) {
            if (!station::is_rocket(id)) r.rover.draw(renderer_);
            else if (id != my_rover_ || !nose_) r.rocket.draw(renderer_, time);
        }
    for (auto& [id, other] : others_) {
        if (other.moments.empty()) continue;
        const int before = other.person.steps;
        other.person.step(dt, time);
        const float d = length(other.person.at - renderer_.eye());
        if (other.person.steps != before && d < 50) footprint(other.person);
        if (below != (other.person.at.y < cave::kTop)) continue;
        const bool inside = std::any_of(rovers_.begin(), rovers_.end(), [&, who = id](const auto& r) { return station::is_rocket(r.first) && std::find(std::begin(r.second.seats), std::end(r.second.seats), who) != std::end(r.second.seats); });
        if (d < (telescope_ ? 3500 : 900) && !inside) other.person.draw(renderer_, time + static_cast<float>(id), false);
    }
    if (joined_ && placed_ && !in_rocket()) me_.draw(renderer_, time, true);
    draw_hands(input, dt, time);
    draw_tasks();
    for (const auto& [id, until] : sos_)
        if (const auto it = others_.find(id); !below && it != others_.end() && !it->second.moments.empty())
            renderer_.add(Beam{it->second.person.at, 2 + length(it->second.person.at - me_.at) * 0.01f, 140, {1, 0.12f, 0.08f}, 0.6f + 0.4f * std::sin(static_cast<float>(now_) * 6)});
    if (!below)
        for (const auto& p : pings_) renderer_.add(Beam{p.at, 1.2f, 60, {1, 1, 1}, 0.8f});
    Glass glass;
    glass.faint = std::min(faint_, 1.0f);
    if (own_eyes()) {
        // Breath settles on the glass when air runs short or one has run, and hits leave cracks.
        const float breath = 0.5f + 0.5f * std::sin(static_cast<float>(std::fmod(now_ * 1.9, 6.2832)));
        glass.visor = 1;
        glass.fog = std::clamp((me_.speed > 4.6f ? 0.1f : 0.03f) + 0.6f * world::smooth(0.3f, 0, oxygen_) + 0.05f * breath, 0.0f, 0.8f);
        glass.cracks = down_ ? 1 : std::clamp((0.85f - health_) / 0.8f, 0.0f, 1.0f);
    }
    renderer_.end(*terrain_, dt, now_, glass);
    if (joined_) report();
    send_state();
    adapt(real);
}

Game* game = nullptr;

}  // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE void moon_play() { game->play(); }
EMSCRIPTEN_KEEPALIVE void moon_say(const char* text) { game->say(text); }
// Speech goes through this, as the page cannot allocate memory here by itself.
char speech[kVoiceSize];
EMSCRIPTEN_KEEPALIVE char* moon_speech() { return speech; }
EMSCRIPTEN_KEEPALIVE void moon_talk() { game->talk(speech); }
EMSCRIPTEN_KEEPALIVE void moon_radio(int flags, unsigned talk_to, unsigned hear) { game->set_radio(flags, talk_to, hear); }
EMSCRIPTEN_KEEPALIVE void moon_point(float x, float z) { game->point_at(x, z); }
EMSCRIPTEN_KEEPALIVE void moon_build(int part) { game->build(part); }
EMSCRIPTEN_KEEPALIVE void moon_take_down() { game->take_down(); }
EMSCRIPTEN_KEEPALIVE void moon_quality(int level) { game->set_quality(level); }
// One byte for each cell of the tunnels, row by row from the north-west: 1 where someone in touch has been.
EMSCRIPTEN_KEEPALIVE const std::uint8_t* moon_chart() { return game->chart(); }
EMSCRIPTEN_KEEPALIVE int moon_chart_shape(int what) { return what == 0 ? Cavern::kAcross : what == 1 ? Cavern::kDown : what == 2 ? Cavern::kCell : static_cast<int>(what == 3 ? cave::kWest : cave::kNorth); }
EMSCRIPTEN_KEEPALIVE void moon_view(int first, float angle, float motion) { game->set_view(first, angle, motion); }
EMSCRIPTEN_KEEPALIVE int moon_width() { return game->width(); }
EMSCRIPTEN_KEEPALIVE const char* moon_landmark(int i) { return i >= 0 && i < world::kLandmarkCount ? world::kLandmarks[i].name : ""; }
}

int main() {
    game = new Game;
    emscripten_set_main_loop([] { game->frame(); }, 0, false);
}
