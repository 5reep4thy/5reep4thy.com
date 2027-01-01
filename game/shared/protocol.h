#pragma once

// The messages between the game and the server. Each is one binary WebSocket message: a byte
// that says which it is, then its fields, little-endian (as are all machines this runs on).

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace protocol {

// Raise this when anything below, in world.h, station.h, cave.h or outpost.h changes, so that a page left open from
// before an update is told to reload.
inline constexpr std::uint8_t kVersion = 6;

inline constexpr int kMaxPlayers = 32;
inline constexpr int kSeats = 4;
inline constexpr std::size_t kMaxChat = 200;  // bytes
inline constexpr int kColours = 8;

inline constexpr float kReach = 4;            // how close a hand has to be to work on something
inline constexpr float kPadRadius = 3;        // of the marked circles for aligning an array
inline constexpr float kLoadDistance = 16;    // a rover can take a pod from this far
inline constexpr float kDropDistance = 40;    // of the base, where it unloads
inline constexpr float kFindDistance = 30;    // of a landmark
inline constexpr float kSampleTime = 2, kLoadTime = 4;  // seconds
inline constexpr float kCallRange = 6;        // to climb into a rover
inline constexpr float kReviveTime = 4, kDownTime = 40;  // seconds
inline constexpr float kLaserRange = 120, kLaserEvery = 0.2f;
inline constexpr float kSafe = 62;            // of the base: nothing attacks people here
// The missions for people in two places at once.
inline constexpr float kSiteRadius = 17;      // of each of the two sites: who counts as being there
inline constexpr float kSpotterRadius = 45;   // around the crane, to see what it is doing
inline constexpr float kTogether = 1.5f;      // seconds between two keys that count as turned together
inline constexpr float kDigTime = 2.5f, kLoadRadius = 1.8f;
inline constexpr int kRelayPylons = 3, kKeyRounds = 3, kLoads = 3;
// The radio. Speech is 8000 samples a second, in pieces of 60 ms as 4-bit ADPCM: see web/games/moon/radio.js.
inline constexpr std::size_t kVoiceSize = 244;

inline constexpr std::uint8_t kReviving = 255;  // as the task in State: the item is who

enum class ToServer : std::uint8_t {
    hello = 1,  // u8 version
    state,      // State, then RoverState if driving
    chat,       // text
    enter,      // u8 rover
    leave,
    ping,  // f32 x, f32 z
    shoot,   // u8 alien or 0, f32 x, y, z: where the laser ends
    sos,
    home,    // back to the base: out of oxygen, giving up, or with the station's capsule
    undock,
    voice,   // kVoiceSize bytes of speech
    radio,   // u8 1 to talk to everyone + 2 to hear everyone, u32 who else to talk to, u32 who to hear, or
             // whom not to when hearing everyone. One bit for each player, the lowest for id 1
    use,     // u8 thing at the station, or station::kBall, which goes where the player looks. In the tunnels or
             // at the lift down to them, one of cave::kThings
    tool,    // outpost::Tool: taken from the rack at the base
    use_tool,  // f32 x, y, z: where the player aims, for the hook
    build,   // outpost::Part, f32 x, z, u8 which way it faces, a full turn being 256
    unbuild,  // u8 part: one of their own, close by
    race,    // at the start, at the wheel of a rover
    pick,    // u8: one of the finds
    use_far,  // u8: one of outpost::kFar
};
enum class ToClient : std::uint8_t {
    welcome = 1,  // u8 your id, u16 found (one bit per landmark)
    crew,         // u8 n, n * (u8 id, u8 colour, u8 tool, u32 score, u32 account, text name). The account number lasts, the id does not
    snapshot,     // u32 ms, u8 n, n * (u8 id, State, u8 health), u8 m, m * (u8 id, RoverState, u8 cargo, u8 seats[4]),
                  // u8 k, k * AlienState. A rocket's cargo is the port it is docked at, or 0
    tasks,        // u32 done, u8 level, u8 done in this level, u8 needed for the next, u8 n, n * task:
                  // u8 id, u8 kind, f32 x, y, z, u8 progress, u8 needed, u8 workers, u8 carrier,
                  // u8 items, items * (f32 x, y, z, u8 done, u8 who carries it)
    chat,         // u8 id (0 is the base), text
    event,        // Event, u8 player, u8 which
    place,        // f32 x, y, z, u8 1 at the station, 2 in the tunnels: you are here, whatever you thought
    ping,         // u8 id, f32 x, f32 z
    goodbye,      // text; the connection closes next
    shot,         // u8 id, u8 hit, f32 x, y, z
    sos,          // u8 id
    shift,        // u16 seconds left, u8 done, u8 goal
    code,         // u8 task, u8 n, n * u8: for whoever reads the terminal. Of the twin relays, the other site's order
    built,        // u8 n, n * (u8 kind, f32 x, f32 z): what finished tasks left standing
    voice,        // u8 id, u8 1 if only for some, then as it was sent
    achievement,  // u8 id, text name
    bearings,     // u8 task, u8 n, n * (u8 id, u16 metres, u8 which way: 0 is north, then clockwise in eighths):
                  // for whoever is at the survey post, how the others have to go
    things,       // u8 n, n * u8 state: of station::kThings
    used,         // u8 id, u8 thing, u8 state. Of the ball: 0 is a throw, 1 and 2 a goal at -x or +x
    ball,         // f32 x, y, z, then how fast, in m/s: f32 x, y, z
    cave,         // u8 1 if the door is open, u8 n, n * u8 1 if on or taken: of cave::kThings
    cave_used,    // u8 id, u8 thing: to those in touch with whoever it was
    signal,       // u8 1 if the base is in reach, u32 who else is, one bit each as in ToServer::radio
    sky,          // f32 time of day, outpost::Event, outpost::Stage, u16 seconds left of that, f32 x, z: of a quake
    strike,       // f32 x, z, u16 ms until the meteor hits
    finds,        // u8 n, n * (u8 number, outpost::Find, f32 x, z)
    parts,        // u32 stock, u8 n, n * (u8 number, outpost::Part, f32 x, z, u8 facing, u32 account of who built it)
    note,         // text: why something did not work
    scan,         // u8 id, u8 n, n * (outpost::Scanned, f32 x, z)
    tool_used,    // u8 id, outpost::Tool, f32 x, y, z
    turret,       // u8 part, f32 x, y, z: what it shoots at
    race,         // outpost::Stage, u16 tenths of a second left before the start, or since then, u8 n,
                  // n * (u8 id, u8 gates passed, u32 ms it took, or 0)
    match,        // outpost::Stage, u16 seconds left, u8 goals of each team, u32 who is in each
    far_side,     // u8 n, n * u8 1 if on: of outpost::kFar
    far_used,     // u8 id, u8 thing
};
enum class Event : std::uint8_t {
    task_done = 1, level_up, found, sample, loaded,
    killed,      // which: AlienKind
    down, revived, died,  // revived: which is who helped
    code_wrong,
    docked, undocked,
    shift_won, shift_over,  // which: how many tasks were done
    hurt,        // only to the player
    missed,      // two keys were not turned together; which: the task
    placed,      // a load of the crane, or a probe that was dug up; which: the task
    picked,      // which: outpost::Find
    linked,      // the far side can talk to the base
    race_won,
    match_won,   // which: the team, 1 or 2, or 0 if neither. The player is anyone in it
    built,       // which: outpost::Part
};

enum class TaskKind : std::uint8_t {
    samples = 1,  // collect every rock; hands can split up
    repair,       // hold on a mast; more hands are more than proportionally faster
    align,        // stand on every circle at once
    haul,         // load a pod on a rover and drive it to the base
    drill,        // someone holds the drill while the others keep the aliens off
    code,         // the terminal shows an order; the four pylons must be pressed in it
    nest,         // its shield is down only while someone holds the generator
    cells,        // carry power cells to the reactor; whoever carries cannot run or shoot
    salvage,      // at the station: the same with drifting cargo
    breakers,     // at the station: far apart, and each stays on only for a while
    purge,        // at the station: shoot everything
    // For people in two places at once. These are open only while two or more play.
    relays,       // items: terminal A and B, then three pylons at A and three at B. Each terminal shows the
                  // other site's order, and the two sites take turns
    keys,         // items: a key at A and one at B, to be turned at the same moment
    crane,        // items: levers for north, east, south and west at A; the load and where it goes at B
    search,       // items: the survey post, which knows where to go, and the probes that others dig up
};
inline constexpr int kKinds = 15;
inline constexpr bool in_orbit(TaskKind kind) { return kind >= TaskKind::salvage && kind <= TaskKind::purge; }
inline constexpr bool apart(TaskKind kind) { return kind >= TaskKind::relays; }

enum class AlienKind : std::uint8_t { stalker = 1, brute, mite, nest };

struct State {
    enum Flags : std::uint8_t { grounded = 1, jet = 2, lamp = 4, wave = 8, working = 16, aiming = 32,
                                down = 64, orbit = 128 };  // the last two are the server's to say
    float x = 0, y = 0, z = 0;
    std::uint16_t yaw = 0;    // a full turn is 65536
    std::int8_t pitch = 0;    // 127 is straight up
    std::uint8_t speed = 0;   // over the ground, in 0.05 m/s
    std::uint8_t flags = 0;
    std::uint8_t task = 0, item = 0;  // what the hands are on, if working
};
struct RoverState {
    float x = 0, y = 0, z = 0;
    std::int16_t turn[4] = {0, 0, 0, 32767};  // quaternion
    std::int16_t speed = 0;                   // cm/s
    std::int8_t steer = 0;                    // of a rocket: how hard the engine burns
};
struct AlienState {
    std::uint8_t id = 0;
    AlienKind kind{};
    std::int16_t x = 0, y = 0, z = 0;  // tenths of a metre
    std::uint8_t yaw = 0, health = 0;  // a full turn, full health: 256, 255
    std::uint8_t biting = 0;
};

class Writer {
public:
    template <class Kind>
    explicit Writer(Kind kind) { put(static_cast<std::uint8_t>(kind)); }
    template <class T>
    Writer& put(T value) {
        static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
        const auto at = out_.size();
        out_.resize(at + sizeof value);
        std::memcpy(out_.data() + at, &value, sizeof value);
        return *this;
    }
    Writer& text(std::string_view value) {  // up to 255 bytes
        value = value.substr(0, 255);
        put(static_cast<std::uint8_t>(value.size()));
        out_.append(value);
        return *this;
    }
    Writer& state(const State& s) {
        return put(s.x).put(s.y).put(s.z).put(s.yaw).put(s.pitch).put(s.speed).put(s.flags).put(s.task).put(s.item);
    }
    Writer& rover(const RoverState& r) {
        put(r.x).put(r.y).put(r.z);
        for (const auto part : r.turn) put(part);
        return put(r.speed).put(r.steer);
    }
    Writer& alien(const AlienState& a) {
        return put(a.id).put(a.kind).put(a.x).put(a.y).put(a.z).put(a.yaw).put(a.health).put(a.biting);
    }
    Writer& bytes(std::string_view value) { return out_.append(value), *this; }
    std::string take() { return std::move(out_); }

private:
    std::string out_;
};

// Reading past the end gives zeros and makes ok() false.
class Reader {
public:
    explicit Reader(std::string_view in) : in_(in) {}
    template <class T>
    T get() {
        T value{};
        if (in_.size() < sizeof value) {
            ok_ = false;
            in_ = {};
            return value;
        }
        std::memcpy(&value, in_.data(), sizeof value);
        in_.remove_prefix(sizeof value);
        return value;
    }
    std::string text() {
        const auto size = get<std::uint8_t>();
        if (in_.size() < size) {
            ok_ = false;
            return {};
        }
        std::string out(in_.substr(0, size));
        in_.remove_prefix(size);
        return out;
    }
    State state() {
        State s;
        s.x = get<float>(), s.y = get<float>(), s.z = get<float>();
        s.yaw = get<std::uint16_t>(), s.pitch = get<std::int8_t>(), s.speed = get<std::uint8_t>();
        s.flags = get<std::uint8_t>(), s.task = get<std::uint8_t>(), s.item = get<std::uint8_t>();
        return s;
    }
    RoverState rover() {
        RoverState r;
        r.x = get<float>(), r.y = get<float>(), r.z = get<float>();
        for (auto& part : r.turn) part = get<std::int16_t>();
        r.speed = get<std::int16_t>(), r.steer = get<std::int8_t>();
        return r;
    }
    AlienState alien() {
        AlienState a;
        a.id = get<std::uint8_t>(), a.kind = get<AlienKind>();
        a.x = get<std::int16_t>(), a.y = get<std::int16_t>(), a.z = get<std::int16_t>();
        a.yaw = get<std::uint8_t>(), a.health = get<std::uint8_t>(), a.biting = get<std::uint8_t>();
        return a;
    }
    std::string_view rest() { return std::exchange(in_, {}); }
    bool ok() const { return ok_; }

private:
    std::string_view in_;
    bool ok_ = true;
};

}  // namespace protocol
