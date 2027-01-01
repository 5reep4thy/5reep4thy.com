#include "moon.h"

#include "api.h"
#include "moon_stats.h"

#include <cave.h>
#include <outpost.h>
#include <protocol.h>
#include <station.h>
#include <world.h>

#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <vector>

namespace asio = boost::asio;
namespace http = boost::beast::http;
namespace json = boost::json;
using namespace protocol;
using namespace std::chrono_literals;
using moon_stats::Stat;
using outpost::Find;
using outpost::Part;
using outpost::Stage;
using outpost::Tool;
using Clock = std::chrono::steady_clock;

namespace {

constexpr auto kTick = 66ms;
constexpr float kFastest = 45, kFastestRocket = 170;  // m/s, with room to spare over a rover downhill
constexpr std::size_t kSkipWhenWaiting = 16 * 1024;  // someone this far behind gets no more positions for now
constexpr int kTasks = 3;                     // open at the same time, and one more at the station
constexpr int kTaskPoints = 10, kSamplePoints = 2, kFindPoints = 5;
constexpr int kRevivePoints = 5, kShiftPoints = 20, kApartPoints = 20;
constexpr float kRepairTime = 28, kAlignTime = 8, kDrillTime = 40, kPressTime = 0.5f, kGrabTime = 0.8f, kSwitchTime = 1.2f;  // seconds
constexpr float kShiftTime = 15 * 60;
constexpr float kAlienEvery = 5 * 60;         // a stray one, in the whole world
constexpr std::size_t kMostAliens = 40;
constexpr float kAlienHome = 78;              // aliens keep this far from the base
constexpr float kHealthTime = 7;              // unhurt for this many seconds, people recover
constexpr float kMetresAtOnce = 250;          // driven before they are saved
constexpr float kAloneTime = 60;              // missions for two stay open this long for someone alone
constexpr float kCraneSpeed = 3, kSettleTime = 1.2f, kKeyRest = 3;
constexpr float kVoiceRate = 20, kVoiceBurst = 30;  // pieces a second; speaking takes 17
constexpr int kCrystalPoints = 2, kHeartPoints = 10;
constexpr float kCaveRest = 90;               // empty for this many seconds, the tunnels are as at first
constexpr float kNightAliens = 0.35f;         // after sunset they come this much sooner
constexpr float kFarRest = 10 * 60;           // the same for the far side
constexpr int kPickPoints = 5, kFarPoints = 15, kRacePoints = 5, kWinPoints = 10;
constexpr float kFindTime = 300;              // seconds that finds lie around
constexpr float kRaceOut = 12, kRaceShown = 10;  // out of the rover before one is out of the race; the result
constexpr auto kAway = 45s;                   // standing still this long, tasks do not count on you
constexpr auto kGone = 10min;                 // without a word, such as from a tab in the background
constexpr auto kRoverRecall = 4min;           // an empty rover far from everyone goes home

// 3 for the first level, one more for each after it.
struct Progress {
    int level = 1, done = 0, needed = 3;
};
Progress progress(std::int64_t total) {
    Progress p;
    while (total >= p.needed) {
        total -= p.needed;
        ++p.level, ++p.needed;
        if (p.level == 255) break;
    }
    p.done = static_cast<int>(std::min<std::int64_t>(total, p.needed));
    return p;
}

float distance(float ax, float az, float bx, float bz) { return std::hypot(ax - bx, az - bz); }

struct Breed {
    float health, speed, reach, bite, every, size;  // every: seconds between bites
    int points;
};
const Breed& breed(AlienKind kind) {
    static constexpr Breed breeds[] = {{75, 5.3f, 2.1f, 12, 1.1f, 1.2f, 3}, {300, 3.4f, 3.1f, 28, 1.8f, 2.4f, 8}, {50, 4.6f, 1.9f, 9, 1.2f, 1, 3}, {600, 0, 0, 0, 1, 4, 0}};
    return breeds[static_cast<int>(kind) - 1];
}

// The kinds of task that may open, on the ground or at the station. All, unless a test asks for
// certain ones: SITE_MOON_TASKS has a letter for each, from a for samples.
enum class Where { ground, orbit, apart };
std::vector<TaskKind> kinds(Where where) {
    std::vector<TaskKind> all, some;
    const char* only = std::getenv("SITE_MOON_TASKS");
    for (int k = 1; k <= kKinds; ++k) {
        const auto kind = static_cast<TaskKind>(k);
        if ((in_orbit(kind) ? Where::orbit : apart(kind) ? Where::apart : Where::ground) != where) continue;
        all.push_back(kind);
        if (only && std::strchr(only, 'a' + k - 1)) some.push_back(kind);
    }
    return some.empty() && !(only && where == Where::apart) ? all : some;
}

std::string default_name(std::int64_t user_id) {
    static constexpr const char* first[] = {"Quiet", "Amber", "Brisk", "Lucky", "Silver", "Rapid", "Dusty", "Bold", "Calm", "Bright", "Copper", "Nimble"};
    static constexpr const char* second[] = {"Comet", "Falcon", "Crater", "Heron", "Rover", "Orbit", "Basalt", "Badger", "Lantern", "Otter", "Signal", "Meteor"};
    const auto h = world::hash(static_cast<std::int32_t>(user_id), 0, 77);
    return std::string(first[h % 12]) + ' ' + second[(h >> 8) % 12] + ' ' + std::to_string(user_id % 1000);
}

// Letters and digits of plain ASCII, so that no name can pass for another.
std::string name_problem(std::string_view name) {
    if (name.size() < 3 || name.size() > 18) return "Use 3 to 18 characters for your callsign.";
    for (const char c : name) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-';
        if (!allowed) return "Use only the letters A to Z, digits, spaces and hyphens.";
    }
    if (name.front() == ' ' || name.back() == ' ' || name.find("  ") != std::string_view::npos)
        return "Leave out the extra spaces.";
    return {};
}

// Valid UTF-8 without control characters, or empty.
std::string clean_chat(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t size = lead < 0x80 ? 1 : lead >= 0xC2 && lead < 0xE0 ? 2 : lead >= 0xE0 && lead < 0xF0 ? 3 : lead >= 0xF0 && lead < 0xF5 ? 4 : 0;
        if (size == 0 || i + size > text.size()) return {};
        std::uint32_t code = size == 1 ? lead : lead & (0x7F >> size);
        for (std::size_t k = 1; k < size; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) return {};
            code = code << 6 | (next & 0x3F);
        }
        if ((size == 3 && (code < 0x800 || (code >= 0xD800 && code < 0xE000))) || (size == 4 && (code < 0x10000 || code > 0x10FFFF)))
            return {};
        // Controls, and the marks that could turn the rest of the line around.
        const bool hidden = code < 0x20 || (code >= 0x7F && code < 0xA0) || (code >= 0x200E && code <= 0x200F) ||
                            (code >= 0x2028 && code <= 0x202E) || (code >= 0x2066 && code <= 0x2069);
        if (!hidden) out.append(text.substr(i, size));
        i += size;
    }
    const auto from = out.find_first_not_of(' '), to = out.find_last_not_of(' ');
    return from == std::string::npos ? std::string() : out.substr(from, to - from + 1);
}

// Another site's page could open a WebSocket here with the visitor's cookie, and unlike for
// other requests the browser would let it. It always says which site the page is from.
bool from_this_site(const RequestHeader& req) {
    std::string_view origin = req[http::field::origin];
    const auto scheme = origin.find("://");
    return scheme != std::string_view::npos && origin.substr(scheme + 3) == std::string_view(req[http::field::host]);
}

}  // namespace

// Only touched on its strand, apart from the two counts.
class Moon::World : public std::enable_shared_from_this<World> {
public:
    World(asio::io_context& io, AccountsApi& accounts, Store& store)
        : strand(asio::make_strand(io)), accounts_(accounts), store_(store), timer_(strand), random_(std::random_device{}()),
          kinds_(kinds(Where::ground)), orbit_kinds_(kinds(Where::orbit)), apart_kinds_(kinds(Where::apart)), built_(store.moon_built()), stock_(store.moon_stock()) {
        total_ = store_.moon_tasks_done();
        level = progress(total_).level;
        for (auto& part : store_.moon_parts())
            if (static_cast<int>(parts_.size()) < outpost::kMostParts && part.kind >= 1 && part.kind <= outpost::kPartKinds) parts_[free_part()] = {part, 0};
        // For tests: m, f or q for what should come out of the sky at once.
        if (const char* only = std::getenv("SITE_MOON_EVENT")) only_event_ = *only, next_event_in_ = 1.5f;
        add_rovers();
        for (int i = 0; i < station::kRockets; ++i) rovers_[station::kFirstRocket + i].state = parked(station::kFirstRocket + i);
    }

    void opened(const User& user, const MoonPlayer& profile, const RequestHeader& header, std::shared_ptr<Socket> socket, std::uint64_t key) {
        for (auto& [id, other] : players_) {
            if (other.user_id != user.id) continue;
            say_goodbye(other, "You opened the game somewhere else.");
            leave(id);
            break;
        }
        int id = 1;
        while (players_.contains(id)) ++id;
        if (id > kMaxPlayers) {
            Player late;
            late.socket = std::move(socket);
            return say_goodbye(late, "The Moon is full right now. Try again later.");
        }
        Player& p = players_[id];
        p.key = key;
        p.user_id = user.id;
        p.profile = profile;
        p.stats = store_.moon_stats(user.id);
        p.header = header;
        // Whoever had this number before may have been picked to talk to, or not to hear.
        for (auto& [other_id, other] : players_) other.talk_to &= ~bit(id), other.hear &= ~bit(id);
        p.socket = std::move(socket);
        p.heard = p.moved = p.checked = p.second = p.joined = Clock::now();
        // In a ring round the landing pad.
        const float angle = static_cast<float>(id) * 2.4f;
        p.state.x = 9 * std::cos(angle), p.state.z = 34 + 5 * std::sin(angle);
        p.state.y = world::height(p.state.x, p.state.z);
        online = static_cast<int>(players_.size());
        send(p, Writer(ToClient::welcome).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint16_t>(profile.found)).take());
        send_place(p);
        send(p, built_message());
        send(p, things_message());
        send(p, ball_message());
        send(p, cave_message());
        send(p, sky_message());
        send(p, finds_message());
        send(p, parts_message());
        send(p, far_message());
        send(p, race_message());
        send(p, match_message());
        send_crew();
        if (players_.size() == 1) start_shift();
        send_shift();
        fill_tasks();
        send_tasks();
        if (!running_) {
            running_ = true;
            last_tick_ = Clock::now();
            wait();
        }
    }

    void closed(std::uint64_t key) {
        if (const int id = find(key)) leave(id);
    }

    void message(std::uint64_t key, const std::string& bytes) {
        const int id = find(key);
        if (!id) return;
        Player& p = players_[id];
        const auto now = Clock::now();
        if (now - p.second > 1s) p.second = now, p.messages = 0;
        if (++p.messages > 90) return end(id, "Too many messages. Reload the page to go on.");
        Reader in(bytes);
        const auto kind = static_cast<ToServer>(in.get<std::uint8_t>());
        if (!p.greeted) {
            if (kind != ToServer::hello || in.get<std::uint8_t>() != kVersion)
                return end(id, "The game was updated. Reload the page to go on.");
            p.greeted = true;
            return;
        }
        switch (kind) {
            case ToServer::state: return moved(id, p, in, now);
            case ToServer::chat: return chat(id, p, in, now);
            case ToServer::enter: return enter(id, p, in.get<std::uint8_t>());
            case ToServer::leave: {
                step_out(id);
                return;
            }
            case ToServer::ping: {
                const auto x = in.get<float>(), z = in.get<float>();
                if (!in.ok() || !std::isfinite(x) || !std::isfinite(z) || p.cave || now - p.pinged < 700ms) return;
                p.pinged = now;
                return send_near(p, Writer(ToClient::ping).put(static_cast<std::uint8_t>(id)).put(x).put(z).take());
            }
            case ToServer::shoot: return shoot(id, p, in, now);
            case ToServer::sos:
                if (now - p.called < 8s) return;
                p.called = p.moved = now;
                return send_near(p, Writer(ToClient::sos).put(static_cast<std::uint8_t>(id)).take());
            case ToServer::home:
                if (now - p.went_home < 2s) return;
                p.went_home = now;
                return go_home(id);
            case ToServer::undock: {
                const auto r = rovers_.find(p.rover);
                if (r == rovers_.end() || !r->second.docked || r->second.seats[0] != id) return;
                r->second.docked = 0;
                r->second.undocked = r->second.used = r->second.accepted = now;
                r->second.state.z += 2.5f;
                p.heard = now;
                send_event(Event::undocked, id, 0);
                return send_positions();
            }
            case ToServer::use: return p.orbit ? use(id, p, in, now) : use_cave(id, p, in, now);
            case ToServer::voice: return voice(id, p, in.rest(), now);
            case ToServer::radio: {
                const auto flags = in.get<std::uint8_t>();
                const auto talk_to = in.get<std::uint32_t>(), hear = in.get<std::uint32_t>();
                if (!in.ok()) return;
                p.talk_all = flags & 1, p.hear_all = flags & 2, p.talk_to = talk_to, p.hear = hear;
                return;
            }
            case ToServer::tool: return take_tool(p, in.get<Tool>());
            case ToServer::use_tool: return use_tool(id, p, in, now);
            case ToServer::build: return build(id, p, in, now);
            case ToServer::unbuild: return unbuild(p, in.get<std::uint8_t>());
            case ToServer::race: return call_race(id, p);
            case ToServer::pick: return pick(id, p, in.get<std::uint8_t>());
            case ToServer::use_far: return use_far(id, p, in.get<std::uint8_t>(), now);
            default: return;
        }
    }

    asio::strand<asio::io_context::executor_type> strand;
    std::atomic<int> online{0}, level{1};

private:
    struct Player {
        std::uint64_t key = 0;
        std::int64_t user_id = 0;
        MoonPlayer profile;
        RequestHeader header;  // to ask again whether they are still signed in
        std::shared_ptr<Socket> socket;
        State state;
        bool greeted = false;
        bool orbit = false;  // floating at the station
        bool cave = false;   // down in the tunnels
        int net = 0;         // those with the same number can hear each other; 0 is the base's
        std::pair<int, std::uint32_t> signal_sent{-1, 0};
        int rover = 0;       // or a rocket; 0 is on foot
        int messages = 0;
        float chats = 5;     // how many more can be sent right now
        float shots = 14;    // the same
        float health = 100, down = 0, revived = 0;  // down: seconds left to be helped, or 0 if up
        int carries_task = 0, carries_item = 0;
        std::map<int, std::int64_t> stats;
        float driven = 0;  // metres that are not saved yet
        bool talk_all = false, hear_all = true;  // nobody is heard before their page says to whom they talk
        std::uint32_t talk_to = 0, hear = 0;     // see ToServer::radio
        float voices = kVoiceBurst;
        Clock::time_point spoke;
        Clock::time_point heard, moved, checked, second, pinged, chatted, placed, joined, hurt, called, went_home, shot, used;
        Tool tool = Tool::none;
        int team = 0;          // in the ball court
        bool far = false;      // has set foot on the far side this time
        Clock::time_point scanned, hooked, mended, built;
        station::Spot was{};  // at the last tick, to tell how hard they push the ball
    };
    struct Rover {
        RoverState state;
        std::array<std::uint8_t, kSeats> seats{};  // the first drives
        int cargo = 0;                             // a task
        int docked = 0;                            // rockets: a port, from 1
        Clock::time_point used = Clock::now(), accepted = used, undocked;
        bool empty() const { return std::all_of(seats.begin(), seats.end(), [](auto s) { return s == 0; }); }
    };
    struct Item {
        float x = 0, y = 0, z = 0, progress = 0;
        std::uint8_t done = 0;
        int holder = 0;   // who carries it
        float until = 0;  // seconds it stays on
        bool touched = false;
    };
    struct Task {
        int id = 0;
        TaskKind kind = TaskKind::samples;
        float x = 0, y = 0, z = 0, progress = 0;
        int needed = 0, workers = 0, carrier = 0;
        std::vector<Item> items;
        std::set<int> crew;  // who helped
        std::vector<std::uint8_t> code;
        std::size_t step = 0;
        float bx = 0, bz = 0;  // the other site, of missions with two
        float wave = 0;      // seconds to the next aliens
        int spawned = 0, killed = 0;
    };
    struct Alien {
        int id = 0;
        AlienKind kind = AlienKind::stalker;
        float x = 0, y = 0, z = 0, yaw = 0, health = 0, most = 0;
        float wait = 0, biting = 0, alone = 0;
        int task = 0;  // the one it belongs to
        std::set<int> hit_by;
        station::Spot spot() const { return {x, y, z}; }
    };

    struct Standing {
        MoonPart row;
        float wait = 0;  // of a turret, until the next shot
        outpost::Place at() const { return {static_cast<float>(row.x) / 100, static_cast<float>(row.z) / 100}; }
        Part kind() const { return static_cast<Part>(row.kind); }
    };
    struct Lying {
        int number = 0;
        Find kind{};
        float x = 0, z = 0, left = kFindTime;
    };
    struct Strike {
        float x, z, left;
    };
    struct Racer {
        int gates = 1;
        std::uint32_t ms = 0;
        float out = 0;
    };

    int find(std::uint64_t key) const {
        for (const auto& [id, p] : players_)
            if (p.key == key) return id;
        return 0;
    }
    static std::uint32_t bit(int id) { return 1u << (id - 1); }
    float random(float from, float to) { return std::uniform_real_distribution<float>(from, to)(random_); }

    static bool flying(const Rover& r) {
        return !r.docked && r.state.y - world::height(r.state.x, r.state.z) > station::kTail + 3;
    }
    static station::Spot spot(const State& s) { return {s.x, s.y, s.z}; }
    // Whether aliens can get at them.
    bool exposed(const Player& p) const {
        if (p.down > 0 || p.cave || station::is_rocket(p.rover)) return false;
        return p.orbit ? !station::indoors(spot(p.state)) : std::hypot(p.state.x, p.state.z) > kSafe && !in_room(p.state.x, p.state.z);
    }
    // In a room that someone built.
    bool in_room(float x, float z) const {
        return std::any_of(parts_.begin(), parts_.end(), [&](const auto& part) {
            return part.second.kind() == Part::room && outpost::distance(part.second.at(), {x, z}) < outpost::kRoomAir; });
    }
    static bool on_far(const Player& p) { return !p.orbit && !p.cave && world::far_side(p.state.x, p.state.z); }

    // ---- sending ----
    static void send(Player& p, std::string message) { p.socket->send(std::make_shared<const std::string>(std::move(message))); }
    void send_all(std::string message, bool can_skip = false) {
        const auto shared = std::make_shared<const std::string>(std::move(message));
        for (auto& [id, p] : players_)
            if (!can_skip || p.socket->waiting() < kSkipWhenWaiting) p.socket->send(shared);
    }
    // To everyone whom someone's radio reaches, and back to themselves.
    void send_near(const Player& from, std::string message) {
        const auto shared = std::make_shared<const std::string>(std::move(message));
        for (auto& [id, p] : players_)
            if (p.net == from.net) p.socket->send(shared);
    }
    void send_event(Event event, int player, int which) {
        send_all(Writer(ToClient::event).put(event).put(static_cast<std::uint8_t>(player)).put(static_cast<std::uint8_t>(which)).take());
    }
    void send_crew() {
        Writer out(ToClient::crew);
        out.put(static_cast<std::uint8_t>(players_.size()));
        for (const auto& [id, p] : players_)
            out.put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(p.profile.colour)).put(p.tool)
               .put(static_cast<std::uint32_t>(p.profile.score)).put(static_cast<std::uint32_t>(p.user_id)).text(p.profile.name);
        send_all(out.take());
    }
    static void send_place(Player& p) {
        send(p, Writer(ToClient::place).put(p.state.x).put(p.state.y).put(p.state.z).put(static_cast<std::uint8_t>(p.cave ? 2 : p.orbit)).take());
    }
    std::string built_message() const {
        Writer out(ToClient::built);
        out.put(static_cast<std::uint8_t>(built_.size()));
        for (const auto& b : built_) out.put(static_cast<std::uint8_t>(b.kind)).put(static_cast<float>(b.x) / 100).put(static_cast<float>(b.z) / 100);
        return out.take();
    }
    void send_shift() {
        send_all(Writer(ToClient::shift).put(static_cast<std::uint16_t>(std::max(0.0f, shift_left_))).put(static_cast<std::uint8_t>(std::min(shift_done_, 255)))
                     .put(static_cast<std::uint8_t>(shift_goal_)).take());
    }
    // To everyone, or only if something changed since the last time.
    void send_tasks(bool if_changed = false) {
        const auto now = progress(total_);
        Writer out(ToClient::tasks);
        out.put(static_cast<std::uint32_t>(total_)).put(static_cast<std::uint8_t>(now.level)).put(static_cast<std::uint8_t>(now.done))
           .put(static_cast<std::uint8_t>(std::min(now.needed, 255))).put(static_cast<std::uint8_t>(tasks_.size()));
        for (const auto& t : tasks_) {
            out.put(static_cast<std::uint8_t>(t.id)).put(t.kind).put(t.x).put(t.y).put(t.z).put(static_cast<std::uint8_t>(std::clamp(t.progress, 0.0f, 1.0f) * 255))
               .put(static_cast<std::uint8_t>(t.needed)).put(static_cast<std::uint8_t>(t.workers)).put(static_cast<std::uint8_t>(t.carrier))
               .put(static_cast<std::uint8_t>(t.items.size()));
            for (const auto& item : t.items) 
                out.put(item.x).put(item.y).put(item.z).put(item.done).put(static_cast<std::uint8_t>(item.holder));
        }
        auto message = out.take();
        if (if_changed && message == tasks_sent_) return;
        tasks_sent_ = message;
        send_all(std::move(message));
    }
    static void say_goodbye(Player& p, std::string_view why) {
        send(p, Writer(ToClient::goodbye).text(why).take());
        p.socket->close();
    }

    // ---- people ----
    void leave(int id) {
        step_out(id, true);
        drop(players_[id]);
        save_drive(id);
        players_.erase(id);
        for (auto& task : tasks_) task.crew.erase(id);  // the number is free for the next person
        racers_.erase(id);
        online = static_cast<int>(players_.size());
        if (!players_.empty()) send_crew();
    }
    void end(int id, std::string_view why) {
        say_goodbye(players_[id], why);
        leave(id);
    }
    void score(int id, int points, std::uint32_t found = 0) {
        Player& p = players_[id];
        p.profile.score += points;
        p.profile.found |= found;
        store_.add_moon_score(p.user_id, points, found);
        store_.add_moon_stock(points);
        stock_ += points;
    }
    void count(int id, Stat stat, std::int64_t much = 1) {
        Player& p = players_[id];
        const auto before = moon_stats::count(p.profile, p.stats, stat);
        p.stats[static_cast<int>(stat)] += much;
        store_.add_moon_stat(p.user_id, static_cast<int>(stat), much);
        congratulate(id, stat, before);
    }
    // Tells everyone about the achievements that came with going on from `before`.
    void congratulate(int id, Stat stat, std::int64_t before) {
        const Player& p = players_[id];
        const auto now = moon_stats::count(p.profile, p.stats, stat);
        for (const auto& a : moon_stats::kAchievements)
            if (a.stat == stat && before < a.goal && now >= a.goal) send_all(Writer(ToClient::achievement).put(static_cast<std::uint8_t>(id)).text(a.name).take());
    }
    void save_drive(int id) {
        Player& p = players_[id];
        const auto metres = static_cast<std::int64_t>(p.driven);
        if (metres < 1) return;
        p.driven -= static_cast<float>(metres);
        count(id, Stat::metres, metres);
    }
    // Passes speech on, to those the speaker wants to reach who also want to hear them. It is
    // neither stored nor logged.
    void voice(int id, Player& p, std::string_view speech, Clock::time_point now) {
        p.voices = std::min(kVoiceBurst, p.voices + std::chrono::duration<float>(now - p.spoke).count() * kVoiceRate);
        p.spoke = now;
        if (speech.size() != kVoiceSize || p.voices < 1) return;
        --p.voices;
        p.moved = now;
        const auto message = std::make_shared<const std::string>(
            Writer(ToClient::voice).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(!p.talk_all)).bytes(speech).take());
        for (auto& [other_id, other] : players_) {
            const bool wanted = other.hear_all ? !(other.hear & bit(id)) : other.hear & bit(id);
            if (other_id != id && other.net == p.net && wanted && (p.talk_all || p.talk_to & bit(other_id)) && other.socket->waiting() < kSkipWhenWaiting) other.socket->send(message);
        }
    }

    void go_home(int id) {
        step_out(id, true);
        Player& p = players_[id];
        drop(p);
        p.orbit = p.cave = false;
        p.health = 100, p.down = 0;
        p.state.x = random(-3, 3), p.state.z = random(12, 16);
        p.state.y = world::height(p.state.x, p.state.z);
        p.heard = p.moved = Clock::now();
        send_place(p);
        send_positions();
    }

    void moved(int id, Player& p, Reader& in, Clock::time_point now) {
        State s = in.state();
        const auto ride = rovers_.find(p.rover);
        const bool drives = ride != rovers_.end() && ride->second.seats[0] == id;
        RoverState r;
        if (drives) r = in.rover();
        // The last state sent before getting in or out is of the wrong length, or is ignored below.
        if (!in.ok() || !std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) return;
        const float seconds = std::min(std::chrono::duration<float>(now - p.heard).count(), 3.0f);
        const auto too_far = [&](float x, float z, float from_x, float from_z, float fastest, float seconds) {
            const bool inside = fastest == kFastestRocket ? std::hypot(x, z) < world::kFlight + 60 : world::open(x, z, 60);
            return !inside || distance(x, z, from_x, from_z) > fastest * seconds + 6;
        };
        const auto too_high = [](float x, float y, float z, float most) {
            const float up = y - world::height(x, z);
            return up < -8 || up > most;
        };
        const auto back = [&] {
            if (now - p.placed < 1s) return;
            p.placed = now;
            send_place(p);
        };
        p.heard = now;
        if (ride != rovers_.end()) {
            Rover& rover = ride->second;
            const bool rocket = station::is_rocket(p.rover);
            if (drives && !rover.docked) {
                // Counted from where it was last accepted: after a stall, several messages come at once.
                const float since = std::min(std::chrono::duration<float>(now - rover.accepted).count(), 3.0f);
                const bool finite = std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.z);
                if (!finite || (rocket && std::abs(r.y - rover.state.y) > kFastestRocket * since + 6) || too_far(r.x, r.z, rover.state.x, rover.state.z, rocket ? kFastestRocket : kFastest, since) || too_high(r.x, r.y, r.z, rocket ? 2400 : 160)) return;
                if (distance(r.x, r.z, rover.state.x, rover.state.z) > 0.02f || std::abs(r.y - rover.state.y) > 0.02f) p.moved = now;
                if (!rocket) p.driven += distance(r.x, r.z, rover.state.x, rover.state.z);
                rover.state = r;
                rover.used = rover.accepted = now;
                if (!rocket) pass_gate(id, r.x, r.z);
                if (rocket) dock(id, rover, now);
                else if (p.driven >= kMetresAtOnce) save_drive(id);
                // Passengers come along, whether or not their browser has anything to say.
                for (const int seat : rover.seats)
                    if (seat) players_[seat].state.x = r.x, players_[seat].state.y = r.y, players_[seat].state.z = r.z;
            }
            s.x = rover.state.x, s.y = rover.state.y, s.z = rover.state.z;
        } else if (p.orbit) {
            if (station::distance(spot(s), station::kMiddle) > station::kRange + 15 || station::distance(spot(s), spot(p.state)) > 25 * seconds + 6) return back();
        } else if (p.cave) {
            const auto here = cave::at(s.x, s.z);
            if (distance(s.x, s.z, p.state.x, p.state.z) > 12 * seconds + 6 || here.roof - here.floor < 1.2f || s.y < here.floor - 2 || s.y > here.roof + 1) return back();
        } else if (too_far(s.x, s.z, p.state.x, p.state.z, kFastest, seconds) || too_high(s.x, s.y, s.z, 160)) {
            return back();
        }
        if (distance(s.x, s.z, p.state.x, p.state.z) > 0.02f || s.yaw != p.state.yaw || (s.flags & State::working)) p.moved = now;
        s.flags &= p.down > 0 ? State::grounded : State::down - 1;
        p.state = s;
        if (p.orbit || p.cave || station::is_rocket(p.rover)) return;
        if (const bool far = on_far(p); far != p.far) {
            p.far = far;
            if (far) count(id, Stat::far_visits);
        }
        for (int i = 0; i < world::kLandmarkCount; ++i) {
            const auto& mark = world::kLandmarks[i];
            if ((p.profile.found >> i & 1) || distance(s.x, s.z, mark.x, mark.z) > kFindDistance) continue;
            const auto before = moon_stats::count(p.profile, p.stats, Stat::landmarks);
            score(id, kFindPoints, 1u << i);
            congratulate(id, Stat::landmarks, before);
            send_event(Event::found, id, i);
            send_crew();
        }
    }

    void chat(int id, Player& p, Reader& in, Clock::time_point now) {
        const auto text = in.text();
        p.chats = std::min(5.0f, p.chats + std::chrono::duration<float>(now - p.chatted).count() / 2);
        p.chatted = now;
        if (!in.ok() || text.size() > kMaxChat || p.chats < 1) return;
        const auto clean = clean_chat(text);
        if (clean.empty()) return;
        --p.chats;
        p.moved = now;
        send_near(p, Writer(ToClient::chat).put(static_cast<std::uint8_t>(id)).text(clean).take());
    }

    // ---- rovers and rockets ----
    static RoverState parked(int id) {
        RoverState r;
        if (station::is_rocket(id)) {
            const auto& pad = station::kPads[id - station::kFirstRocket];
            r.x = pad.x, r.z = pad.z;
            r.y = world::height(r.x, r.z) + station::kTail + 0.15f;
            r.turn[0] = r.turn[3] = 23170;  // nose up
            return r;
        }
        r.x = -15 + 5 * static_cast<float>(id), r.z = 46;
        r.y = world::height(r.x, r.z) + 0.6f;
        return r;
    }
    void add_rovers() {
        const int wanted = std::min(3 + (level - 1) / 2, 6);
        for (int id = 1; id <= wanted; ++id)
            if (const auto [it, added] = rovers_.try_emplace(id); added) it->second.state = parked(id);
    }
    void enter(int id, Player& p, int which) {
        const auto it = rovers_.find(which);
        if (p.rover || p.cave || p.down > 0 || it == rovers_.end()) return;
        Rover& r = it->second;
        if (station::is_rocket(which)) {
            const bool near = p.orbit ? r.docked && station::distance(spot(p.state), {r.state.x, r.state.y, r.state.z}) < 14
                                      : !r.docked && !flying(r) && distance(p.state.x, p.state.z, r.state.x, r.state.z) < kCallRange + 3;
            if (!near) return;
        } else if (p.orbit || distance(p.state.x, p.state.z, r.state.x, r.state.z) > kCallRange + 3) {
            return;
        }
        const auto seat = std::find(r.seats.begin(), r.seats.end(), 0);
        if (seat == r.seats.end()) return;
        *seat = static_cast<std::uint8_t>(id);
        drop(p);
        p.rover = which;
        p.orbit = false;
        p.heard = r.used = r.accepted = Clock::now();
        send_positions();
    }
    // Nobody gets out of a rocket in flight, unless `anyhow`.
    void step_out(int id, bool anyhow = false) {
        Player& p = players_[id];
        const auto it = rovers_.find(p.rover);
        if (it == rovers_.end()) return;
        Rover& r = it->second;
        const bool rocket = station::is_rocket(p.rover);
        if (rocket && !r.docked && !anyhow && (flying(r) || !world::open(r.state.x, r.state.z))) return;
        const bool drove = r.seats[0] == id;
        std::replace(r.seats.begin(), r.seats.end(), static_cast<std::uint8_t>(id), std::uint8_t{0});
        p.rover = 0;
        if (drove) {
            r.state.speed = 0, r.state.steer = 0;
            const float ground = world::height(r.state.x, r.state.z) + 0.6f;
            if (!rocket && r.state.y - ground > 0.25f) r.state.y = ground;
            // Someone who stays in it takes the wheel.
            const auto next = std::find_if(r.seats.begin(), r.seats.end(), [](auto s) { return s != 0; });
            if (next != r.seats.end()) {
                std::swap(*next, r.seats[0]);
                players_[r.seats[0]].heard = Clock::now();
            }
        }
        r.used = Clock::now();
        if (rocket) {
            if (r.docked) {
                const auto in = station::at(station::kArrival);
                p.orbit = true;
                p.state.x = in.x + random(-2, 2), p.state.y = in.y, p.state.z = in.z;
            } else {
                p.state.x = r.state.x + 4, p.state.z = r.state.z;
                p.state.y = world::height(p.state.x, p.state.z);
            }
            send_place(p);
        }
        send_positions();
    }
    void dock(int id, Rover& r, Clock::time_point now) {
        if (now - r.undocked < 5s || std::abs(r.state.speed) > station::kDockSpeed * 100 + 10) return;
        const float q[4] = {static_cast<float>(r.state.turn[0]) / 32767, static_cast<float>(r.state.turn[1]) / 32767, static_cast<float>(r.state.turn[2]) / 32767, static_cast<float>(r.state.turn[3]) / 32767};
        // Where -z of the rocket points.
        const station::Spot nose{-2 * (q[0] * q[2] + q[3] * q[1]), -2 * (q[1] * q[2] - q[3] * q[0]), -(1 - 2 * (q[0] * q[0] + q[1] * q[1]))};
        if (nose.z > -std::cos(station::kDockAngle)) return;
        const station::Spot tip{r.state.x + nose.x * station::kNose, r.state.y + nose.y * station::kNose, r.state.z + nose.z * station::kNose};
        for (int i = 0; i < station::kPortCount; ++i) {
            const auto port = station::at(station::kPorts[i]);
            if (station::distance(tip, port) > station::kDockDistance) continue;
            if (std::any_of(rovers_.begin(), rovers_.end(), [&](const auto& other) { return other.second.docked == i + 1; })) return;
            r.docked = i + 1;
            r.state = {};
            r.state.x = port.x, r.state.y = port.y, r.state.z = port.z + station::kNose + 0.1f;
            send_event(Event::docked, id, i + 1);
            count(id, Stat::dockings);
            return;
        }
    }

    // ---- things at the station ----
    std::string things_message() const {
        Writer out(ToClient::things);
        out.put(static_cast<std::uint8_t>(things_.size()));
        for (const auto state : things_) out.put(state);
        return out.take();
    }
    std::string ball_message() const {
        return Writer(ToClient::ball).put(ball_.x).put(ball_.y).put(ball_.z).put(ball_speed_.x).put(ball_speed_.y).put(ball_speed_.z).take();
    }
    void send_used(int id, int thing, int state) {
        send_all(Writer(ToClient::used).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(thing)).put(static_cast<std::uint8_t>(state)).take());
    }
    static station::Spot body(const Player& p) { return {p.state.x, p.state.y + 1, p.state.z}; }
    void use(int id, Player& p, Reader& in, Clock::time_point now) {
        const int which = in.get<std::uint8_t>();
        if (!in.ok() || !p.orbit || p.down > 0 || p.carries_task || now - p.used < 200ms) return;
        // A little further than the game itself allows, as people move while the message travels.
        const float reach = station::kUseDistance + 2;
        if (which == station::kBall) {
            if (station::distance(body(p), ball_) > reach) return;
            const float yaw = static_cast<float>(p.state.yaw) / 65536 * 6.2832f, pitch = static_cast<float>(p.state.pitch) / 127 * 1.5708f;
            ball_speed_ = {-std::sin(yaw) * std::cos(pitch) * station::kThrow, std::sin(pitch) * station::kThrow, -std::cos(yaw) * std::cos(pitch) * station::kThrow};
            ball_by_ = id;
            p.used = p.moved = now;
            send_used(id, which, 0);
            return send_all(ball_message());
        }
        if (which >= station::kThingCount) return;
        const auto& thing = station::kThings[which];
        if (station::distance(body(p), station::at(thing.at)) > reach) return;
        p.used = p.moved = now;
        if (thing.use == station::Use::match) return call_match(id);
        auto& state = things_[static_cast<std::size_t>(which)];
        state = static_cast<std::uint8_t>((state + 1) % thing.states);
        if (thing.use == station::Use::alarm) alarm_ = state ? station::kAlarmTime : 0;
        if (thing.states > 1) send_all(things_message());
        send_used(id, which, state);
    }
    void move_things(float seconds) {
        if (alarm_ > 0 && (alarm_ -= seconds) <= 0) {
            for (int i = 0; i < station::kThingCount; ++i)
                if (station::kThings[i].use == station::Use::alarm) things_[static_cast<std::size_t>(i)] = 0;
            send_all(things_message());
        }
        const auto& court = station::kRooms[station::kCourt];
        const auto middle = station::at(court.middle);
        for (auto& [id, p] : players_) {
            const auto at = body(p), was = std::exchange(p.was, at);
            if (!p.orbit || p.down > 0) continue;
            const float dx = ball_.x - at.x, dy = ball_.y - at.y, dz = ball_.z - at.z, d = std::hypot(dx, dy, dz);
            if (d > station::kBallSize + 0.8f || d < 0.01f) continue;
            const auto fast = [&](float to, float from) { return std::clamp((to - from) / std::max(seconds, 0.01f), -10.0f, 10.0f); };
            const float push = std::max(1.0f, (fast(at.x, was.x) * dx + fast(at.y, was.y) * dy + fast(at.z, was.z) * dz) / d * 1.3f);
            const float along = (ball_speed_.x * dx + ball_speed_.y * dy + ball_speed_.z * dz) / d;
            if (along >= push) continue;
            const float more = (push - along) / d;
            ball_speed_ = {ball_speed_.x + dx * more, ball_speed_.y + dy * more, ball_speed_.z + dz * more};
            ball_by_ = id;
        }
        if (std::hypot(ball_speed_.x, ball_speed_.y, ball_speed_.z) < 0.03f) {
            if (std::exchange(ball_speed_, {}).x != 0) send_all(ball_message());
            return;
        }
        const float slower = std::exp(-0.12f * seconds);
        int goal = 0;
        const auto step = [&](float& at, float& speed, float from, float half) {
            speed *= slower;
            at += speed * seconds;
            const float room = half - station::kBallSize, off = at - from;
            if (std::abs(off) <= room) return false;
            at = from + std::copysign(room, off);
            speed = -std::copysign(std::abs(speed) * 0.85f, off);
            return true;
        };
        step(ball_.y, ball_speed_.y, middle.y, court.half.y);
        step(ball_.z, ball_speed_.z, middle.z, court.half.z);
        if (step(ball_.x, ball_speed_.x, middle.x, court.half.x) && std::hypot(ball_.y - middle.y, ball_.z - middle.z) < station::kGoalSize - station::kBallSize / 2) goal = ball_.x < middle.x ? 1 : 2;
        if (goal) {
            ball_ = middle, ball_speed_ = {};
            send_used(ball_by_, station::kBall, goal);
            if (match_ == Stage::on) ++goals_[goal == 1], send_all(match_message());
        }
        send_all(ball_message(), !goal);
    }

    // ---- the tunnels ----
    std::string cave_message() const {
        Writer out(ToClient::cave);
        out.put(static_cast<std::uint8_t>(door_open_)).put(static_cast<std::uint8_t>(cave_.size()));
        for (const auto state : cave_) out.put(state);
        return out.take();
    }
    // The lift, down from the surface or up to it.
    void ride(int id, Player& p, int lift, bool down) {
        drop(p);
        const auto at = cave::place(cave::kThings[lift]);
        const float angle = random(0, 6.2832f);
        p.cave = down;
        p.state.x = at.x + 1.5f * std::cos(angle), p.state.z = at.z + 1.5f * std::sin(angle);
        p.state.y = down ? cave::at(p.state.x, p.state.z).floor : world::height(p.state.x, p.state.z);
        p.heard = Clock::now();
        find_signals();
        send_place(p);
        send_positions();
        if (down) count(id, Stat::descents);
    }
    void use_cave(int id, Player& p, Reader& in, Clock::time_point now) {
        const int which = in.get<std::uint8_t>();
        if (!in.ok() || which >= cave::kThingCount || p.rover || p.down > 0 || now - p.used < 200ms) return;
        const auto& thing = cave::kThings[which];
        if (cave::distance({p.state.x, p.state.z}, cave::place(thing)) > cave::kUse + 2) return;
        if (!p.cave) {  // only the first lift goes down
            if (which) return;
            p.used = p.moved = now;
            return ride(id, p, 0, true);
        }
        p.used = p.moved = now;
        auto& state = cave_[static_cast<std::size_t>(which)];
        // What is found counts for everyone down there who is in touch.
        std::vector<int> together;
        for (const auto& [other_id, other] : players_)
            if (other.cave && other.net == p.net) together.push_back(other_id);
        switch (thing.kind) {
            case cave::Kind::lift: return ride(id, p, which, false);
            case cave::Kind::post:
                if (state) return;
                break;
            case cave::Kind::crystal:
                if (state) return;
                for (const int who : together) score(who, kCrystalPoints), count(who, Stat::crystals);
                break;
            case cave::Kind::heart:
                if (!hearts_.insert(p.user_id).second) return;
                score(id, kHeartPoints), count(id, Stat::hearts);
                break;
        }
        state = 1;
        send_near(p, Writer(ToClient::cave_used).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(which)).take());
        send_all(cave_message());
        send_crew();
        find_signals();
    }
    // Who can hear whom: from suit to suit, and over the lifts and the posts that are on.
    void find_signals() {
        enum Realm { surface, orbit, tunnels, far };
        struct Radio {
            cave::Place at;
            float reach;
            Player* who;
            int net;
            Realm realm = tunnels;
        };
        const bool flare = event_ == outpost::Event::flare && stage_ == Stage::on, home = far_linked() && !flare;
        std::vector<Radio> radios;
        for (int i = 0; i < cave::kThingCount; ++i) {
            const auto& t = cave::kThings[i];
            if (t.kind == cave::Kind::lift) radios.push_back({cave::place(t), cave::kPostSignal, nullptr, 0});
            else if (t.kind == cave::Kind::post && cave_[static_cast<std::size_t>(i)]) radios.push_back({cave::place(t), cave::kPostSignal, nullptr, -1});
        }
        for (auto& [id, p] : players_) {
            const cave::Place at{p.state.x, p.state.z};
            if (p.cave) radios.push_back({at, cave::kSuitSignal, &p, -1});
            else if (on_far(p) && !home) radios.push_back({at, 1e6f, &p, -1, far});
            else if (!flare) p.net = 0;
            else if (p.orbit || (station::is_rocket(p.rover) && p.state.y > 700)) radios.push_back({at, 1e6f, &p, -1, orbit});
            else radios.push_back({at, outpost::kFlareSuit, &p, -1, surface});
        }
        if (flare) {  // the base and antennas still get through, from close by
            radios.push_back({{0, 0}, 80, nullptr, 0, surface});
            for (const auto& [number, part] : parts_)
                if (part.kind() == Part::antenna && !world::far_side(part.at().x, part.at().z)) radios.push_back({{part.at().x, part.at().z}, outpost::kAntennaSignal, nullptr, 0, surface});
        }
        int nets = 0;
        std::vector<std::size_t> next;
        const auto spread = [&] {
            while (!next.empty()) {
                const Radio from = radios[next.back()];
                next.pop_back();
                for (std::size_t i = 0; i < radios.size(); ++i)
                    if (radios[i].net < 0 && radios[i].realm == from.realm && cave::distance(from.at, radios[i].at) < from.reach + radios[i].reach) radios[i].net = from.net, next.push_back(i);
            }
        };
        for (std::size_t i = 0; i < radios.size(); ++i)
            if (radios[i].net == 0) next.push_back(i);
        spread();
        for (std::size_t i = 0; i < radios.size(); ++i) {
            if (radios[i].net < 0) radios[i].net = ++nets, next.push_back(i), spread();
            if (radios[i].who) radios[i].who->net = radios[i].net;
        }
        for (auto& [id, p] : players_) {
            std::pair<int, std::uint32_t> signal{p.net == 0, 0};
            for (const auto& [other_id, other] : players_)
                if (other_id != id && other.net == p.net) signal.second |= bit(other_id);
            if (signal == p.signal_sent) continue;
            p.signal_sent = signal;
            send(p, Writer(ToClient::signal).put(static_cast<std::uint8_t>(signal.first)).put(signal.second).take());
        }
    }
    void run_cave(float seconds) {
        if (ticks_ % 4 == 0) find_signals();
        bool open = false, anyone = false;
        for (const auto& [id, p] : players_) {
            anyone |= p.cave;
            for (const auto& plate : cave::kPlates) open |= p.cave && cave::distance({p.state.x, p.state.z}, plate) < cave::kPlate;
        }
        cave_empty_ = anyone ? 0 : cave_empty_ + seconds;
        const bool rested = cave_empty_ > kCaveRest && std::any_of(cave_.begin(), cave_.end(), [](auto s) { return s != 0; });
        if (rested) cave_.fill(0), hearts_.clear();
        if (std::exchange(door_open_, open) != open || rested) send_all(cave_message());
    }

    // ---- the sky: day and night, and what comes out of it ----
    // Goes on while nobody plays, and is the same after a restart.
    static float time_of_day() {
        const auto now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        return static_cast<float>(std::fmod(now, static_cast<double>(world::kDay)) / static_cast<double>(world::kDay));
    }
    std::string sky_message() const {
        return Writer(ToClient::sky).put(time_of_day()).put(event_).put(stage_).put(static_cast<std::uint16_t>(std::max(0.0f, std::ceil(stage_left_)))).put(event_x_).put(event_z_).take();
    }
    std::string finds_message() const {
        Writer out(ToClient::finds);
        out.put(static_cast<std::uint8_t>(finds_.size()));
        for (const auto& f : finds_) out.put(static_cast<std::uint8_t>(f.number)).put(f.kind).put(f.x).put(f.z);
        return out.take();
    }
    static void note(Player& p, std::string_view text) { send(p, Writer(ToClient::note).text(text).take()); }
    void lay(Find kind, float x, float z) {
        next_find_ = next_find_ % 250 + 1;
        finds_.push_back({next_find_, kind, x, z});
        if (finds_.size() > 40) finds_.erase(finds_.begin());
    }
    std::vector<const Player*> outside() const {
        std::vector<const Player*> out;
        for (const auto& [id, p] : players_)
            if (!p.orbit && !p.cave && !on_far(p) && !station::is_rocket(p.rover)) out.push_back(&p);
        return out;
    }
    void stage(outpost::Event event, Stage stage, float seconds) {
        event_ = event, stage_ = stage, stage_left_ = seconds;
        find_signals();
        send_all(sky_message());
    }
    void run_sky(float seconds) {
        using outpost::Event;
        const auto there = outside();
        const auto any = [&] { return there[static_cast<std::size_t>(random(0, static_cast<float>(there.size()) - 0.001f))]; };
        const bool quick = only_event_;
        if (stage_ == Stage::none) {
            next_event_in_ -= seconds;
            if (next_event_in_ <= 0 && !there.empty()) {
                const float pick = random(0, 3);
                const auto event = only_event_ == 'm' || (!quick && pick < 1) ? Event::meteors : only_event_ == 'f' || (!quick && pick < 2) ? Event::flare : Event::quake;
                if (event == Event::quake) {  // it opens somewhere that can be walked to
                    const auto* p = any();
                    std::tie(event_x_, event_z_) = near(p->state.x, p->state.z, 90, 260);
                    for (int tries = 0; tries < 30 && (std::hypot(event_x_, event_z_) < 120 || std::hypot(event_x_, event_z_) > world::kRadius - 50); ++tries)
                        std::tie(event_x_, event_z_) = near(p->state.x, p->state.z, 90, 320);
                    stage(event, Stage::on, 7);
                    lay(Find::rift, event_x_, event_z_);
                    for (int i = 0; i < 5; ++i) {
                        const float angle = static_cast<float>(i) * 1.2566f + random(-0.3f, 0.3f), far = random(6, 13);
                        lay(Find::geode, event_x_ + far * std::cos(angle), event_z_ + far * std::sin(angle));
                    }
                    send_all(finds_message());
                } else {
                    stage(event, Stage::warning, quick ? 1 : event == Event::meteors ? 25 : 15);
                }
            }
        } else if ((stage_left_ -= seconds) <= 0) {
            if (stage_ == Stage::warning) {
                stage(event_, Stage::on, quick ? 15 : event_ == Event::meteors ? 60 : 75);
                next_strike_in_ = 0;
            } else {
                stage(Event::none, Stage::none, 0);
                next_event_in_ = random(6, 11) * 60;
            }
        } else if (ticks_ % 75 == 0) {
            send_all(sky_message());
        }
        if (stage_ == Stage::none && ticks_ % 300 == 0) send_all(sky_message());
        if (event_ == Event::meteors && stage_ == Stage::on && !there.empty() && (next_strike_in_ -= seconds) <= 0) {
            next_strike_in_ = random(0.25f, 0.7f);
            for (int tries = 0; tries < 8; ++tries) {
                const auto* p = any();
                const float angle = random(0, 6.2832f), far = random(1, 75);
                const float x = p->state.x + far * std::cos(angle), z = p->state.z + far * std::sin(angle);
                if (std::hypot(x, z) < kSafe + 6 || !world::open(x, z)) continue;
                strikes_.push_back({x, z, outpost::kStrikeWarning});
                send_all(Writer(ToClient::strike).put(x).put(z).put(static_cast<std::uint16_t>(outpost::kStrikeWarning * 1000)).take());
                break;
            }
        }
        std::vector<Strike> down;
        std::erase_if(strikes_, [&](Strike& hit) {
            hit.left -= seconds;
            if (hit.left <= 0) down.push_back(hit);
            return hit.left <= 0;
        });
        for (const auto& hit : down) {
            const float ground = world::height(hit.x, hit.z);
            for (auto& [id, p] : players_) {
                const float far = std::hypot(p.state.x - hit.x, p.state.y - ground, p.state.z - hit.z);
                if (far > outpost::kBlast || p.orbit || p.cave || station::is_rocket(p.rover) || std::hypot(p.state.x, p.state.z) < kSafe || in_room(p.state.x, p.state.z)) continue;
                hurt(id, 45 * (1 - far / outpost::kBlast) + 8);
            }
            const auto lying = std::count_if(finds_.begin(), finds_.end(), [](const auto& f) { return f.kind == Find::meteorite; });
            if (lying < 6 && random(0, 1) < (quick ? 1 : 0.14f)) lay(Find::meteorite, hit.x, hit.z), send_all(finds_message());
        }
        const auto before = finds_.size();
        std::erase_if(finds_, [&](Lying& f) { return (f.left -= seconds) <= 0; });
        if (finds_.size() != before) send_all(finds_message());
    }
    void pick(int id, Player& p, int number) {
        const auto it = std::find_if(finds_.begin(), finds_.end(), [&](const auto& f) { return f.number == number; });
        if (it == finds_.end() || it->kind == Find::rift || p.orbit || p.cave || p.rover || p.down > 0 || distance(p.state.x, p.state.z, it->x, it->z) > outpost::kPick + 2.5f) return;
        const auto kind = it->kind;
        finds_.erase(it);
        p.moved = Clock::now();
        score(id, kPickPoints);
        count(id, Stat::finds);
        send_event(Event::picked, id, static_cast<int>(kind));
        send_all(finds_message());
        send_crew();
    }

    // ---- tools ----
    // How much faster someone repairs things and helps people up.
    float skill(int id) const {
        const auto it = players_.find(id);
        return it != players_.end() && it->second.tool == Tool::kit ? outpost::kKitFaster : 1;
    }
    void take_tool(Player& p, Tool tool) {
        const bool near = outpost::distance({p.state.x, p.state.z}, outpost::kRack) < outpost::kRackReach + 3 || in_room(p.state.x, p.state.z);
        if (static_cast<int>(tool) >= outpost::kTools || p.orbit || p.cave || p.rover || p.down > 0 || !near || p.tool == tool) return;
        p.tool = tool;
        send_crew();
    }
    void use_tool(int id, Player& p, Reader& in, Clock::time_point now) {
        const station::Spot to{in.get<float>(), in.get<float>(), in.get<float>()};
        if (!in.ok() || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z) || p.down > 0 || p.rover) return;
        const auto rested = [&](Clock::time_point& last, float seconds) {  // the page waits this long as well
            if (now - last < std::chrono::duration<float>(seconds - 0.3f)) return false;
            return last = now, true;
        };
        const auto tell = [&] { send_near(p, Writer(ToClient::tool_used).put(static_cast<std::uint8_t>(id)).put(p.tool).put(to.x).put(to.y).put(to.z).take()); };
        p.moved = now;
        if (p.tool == Tool::hook) {
            if (station::distance(to, spot(p.state)) > outpost::kHookRange + 8 || !rested(p.hooked, outpost::kHookEvery)) return;
            tell();
        } else if (p.tool == Tool::kit) {
            if (!rested(p.mended, outpost::kKitEvery)) return;
            for (auto& [other_id, other] : players_)
                if (other.down <= 0 && other.orbit == p.orbit && other.cave == p.cave && station::distance(spot(other.state), spot(p.state)) < outpost::kKitRange) other.health = std::min(100.0f, other.health + outpost::kKitHealth);
            tell();
        } else if (p.tool == Tool::scanner) {
            if (!rested(p.scanned, outpost::kScanEvery)) return;
            tell();
            scan(id, p);
        }
    }
    // What is around someone, for them and everyone in touch with them.
    void scan(int id, const Player& p) {
        using outpost::Scanned;
        struct Spot {
            Scanned what;
            float x, z;
        };
        std::vector<Spot> spots;
        const auto add = [&](Scanned what, float x, float z, float reach = outpost::kScanRange) {
            if (spots.size() < 60 && distance(x, z, p.state.x, p.state.z) < reach) spots.push_back({what, x, z});
        };
        if (p.cave) {
            for (int i = 0; i < cave::kThingCount; ++i)
                if (const auto at = cave::place(cave::kThings[i]); cave::kThings[i].kind == cave::Kind::crystal && !cave_[static_cast<std::size_t>(i)]) add(Scanned::crystal, at.x, at.z, 75);
        } else if (!p.orbit) {
            for (const auto& f : finds_)
                if (f.kind != Find::rift) add(Scanned::find, f.x, f.z);
            for (int i = 0; i < world::kLandmarkCount; ++i)
                if (!(p.profile.found >> i & 1)) add(Scanned::landmark, world::kLandmarks[i].x, world::kLandmarks[i].z, 900);
            for (const auto& t : tasks_)
                for (std::size_t i = 0; i < t.items.size(); ++i) {
                    if (t.items[i].done || t.items[i].holder) continue;
                    if (t.kind == TaskKind::samples || t.kind == TaskKind::cells) add(Scanned::item, t.items[i].x, t.items[i].z);
                    if (t.kind == TaskKind::search && i) add(Scanned::probe, t.items[i].x, t.items[i].z, outpost::kScanProbe);
                }
            for (const auto& [number, a] : aliens_)
                if (a.kind != AlienKind::mite) add(Scanned::alien, a.x, a.z);
        }
        Writer out(ToClient::scan);
        out.put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(spots.size()));
        for (const auto& s : spots) out.put(s.what).put(s.x).put(s.z);
        send_near(p, out.take());
    }

    // ---- building ----
    int free_part() const {
        int number = 1;
        while (parts_.contains(number)) ++number;
        return number;
    }
    std::string parts_message() const {
        Writer out(ToClient::parts);
        out.put(static_cast<std::uint32_t>(std::max<std::int64_t>(stock_, 0))).put(static_cast<std::uint8_t>(parts_.size()));
        for (const auto& [number, part] : parts_)
            out.put(static_cast<std::uint8_t>(number)).put(part.kind()).put(part.at().x).put(part.at().z).put(static_cast<std::uint8_t>(part.row.facing)).put(static_cast<std::uint32_t>(part.row.user_id));
        return out.take();
    }
    void send_parts(bool if_changed = false) {
        auto message = parts_message();
        if (if_changed && message == parts_sent_) return;
        parts_sent_ = message;
        send_all(std::move(message));
    }
    // Why it cannot go there, or nullptr.
    const char* in_the_way(Part what, float x, float z) const {
        if (const char* why = outpost::unfit(what, x, z)) return why;
        const float r = outpost::part(what).radius;
        for (const auto& [number, part] : parts_)
            if (outpost::distance(part.at(), {x, z}) < r + outpost::part(part.kind()).radius) return "Something already stands there.";
        for (const auto& b : built_)
            if (distance(static_cast<float>(b.x) / 100, static_cast<float>(b.z) / 100, x, z) < r + 3) return "Something already stands there.";
        for (const auto& t : tasks_) {
            if (in_orbit(t.kind)) continue;
            if (distance(t.x, t.z, x, z) < r + 8) return "That is in the way of a task.";
            for (const auto& item : t.items)
                if (distance(item.x, item.z, x, z) < r + 4) return "That is in the way of a task.";
        }
        for (const auto& gate : outpost::kGates)
            if (outpost::distance(gate, {x, z}) < r + outpost::kGateRadius) return "That is in the way of the race.";
        for (const auto& thing : outpost::kFar)
            if (outpost::distance(outpost::at(thing), {x, z}) < r + 6) return "Leave some room there.";
        if (outpost::distance({world::kFarX, world::kFarZ}, {x, z}) < r + 20 || outpost::distance({world::kFarX + outpost::kFarPad.x, world::kFarZ + outpost::kFarPad.z}, {x, z}) < r + 12) return "Leave some room there.";
        return nullptr;
    }
    void build(int id, Player& p, Reader& in, Clock::time_point now) {
        const auto what = in.get<Part>();
        const auto x = in.get<float>(), z = in.get<float>();
        const int facing = in.get<std::uint8_t>();
        if (!in.ok() || static_cast<int>(what) < 1 || static_cast<int>(what) > outpost::kPartKinds || !std::isfinite(x) || !std::isfinite(z)) return;
        if (p.orbit || p.cave || p.rover || p.down > 0 || now - p.built < 400ms || distance(p.state.x, p.state.z, x, z) > outpost::kBuildReach + 4) return;
        p.built = p.moved = now;
        const int cost = outpost::part(what).cost;
        if (static_cast<int>(parts_.size()) >= outpost::kMostParts) return note(p, "There is no more to build with. Take something down first.");
        if (stock_ < cost) return note(p, "The stock is too low for that. Every point you earn fills it.");
        if (const char* why = in_the_way(what, x, z)) return note(p, why);
        MoonPart row{0, static_cast<int>(what), std::lround(x * 100), std::lround(z * 100), facing, p.user_id};
        row.id = store_.add_moon_part(row);
        store_.add_moon_stock(-cost);
        stock_ -= cost;
        parts_[free_part()] = {row, 0};
        count(id, Stat::parts);
        send_event(Event::built, id, static_cast<int>(what));
        send_parts();
    }
    void unbuild(Player& p, int number) {
        const auto it = parts_.find(number);
        if (it == parts_.end() || p.orbit || p.cave || p.rover || p.down > 0 || outpost::distance(it->second.at(), {p.state.x, p.state.z}) > outpost::kBuildReach + 4) return;
        if (it->second.row.user_id != p.user_id) return note(p, "Only whoever built it can take it down.");
        const int back = outpost::part(it->second.kind()).cost / 2;
        store_.remove_moon_part(it->second.row.id);
        store_.add_moon_stock(back);
        stock_ += back;
        parts_.erase(it);
        send_parts();
    }
    void run_turrets(float seconds) {
        for (auto& [number, part] : parts_) {
            if (part.kind() != Part::turret || (part.wait -= seconds) > 0) continue;
            part.wait = 0;
            const auto at = part.at();
            auto best = aliens_.end();
            float near = outpost::kTurretRange;
            for (auto it = aliens_.begin(); it != aliens_.end(); ++it) {
                if (it->second.kind == AlienKind::mite || it->second.kind == AlienKind::nest) continue;
                if (const float d = distance(it->second.x, it->second.z, at.x, at.z); d < near) near = d, best = it;
            }
            if (best == aliens_.end()) continue;
            part.wait = outpost::kTurretEvery;
            Alien& a = best->second;
            send_all(Writer(ToClient::turret).put(static_cast<std::uint8_t>(number)).put(a.x).put(a.y + breed(a.kind).size * 0.5f).put(a.z).take(), true);
            if ((a.health -= outpost::kTurretHit) > 0) continue;
            for (auto& t : tasks_)
                if (t.id == a.task) ++t.killed;
            aliens_.erase(best);
        }
    }

    // ---- the far side ----
    std::string far_message() const {
        Writer out(ToClient::far_side);
        out.put(static_cast<std::uint8_t>(far_.size()));
        for (const auto state : far_) out.put(state);
        return out.take();
    }
    bool far_linked() const {
        for (int i = 0; i < outpost::kFarCount; ++i)
            if (outpost::kFar[i].kind == outpost::FarKind::dish && !far_[static_cast<std::size_t>(i)]) return false;
        return true;
    }
    void use_far(int id, Player& p, int which, Clock::time_point now) {
        using outpost::FarKind;
        if (which >= outpost::kFarCount || !on_far(p) || p.rover || p.down > 0 || now - p.used < 200ms) return;
        const auto& thing = outpost::kFar[which];
        if (outpost::distance(outpost::at(thing), {p.state.x, p.state.z}) > outpost::kFarUse + 2) return;
        p.used = p.moved = now;
        if (thing.kind == FarKind::pod) return go_home(id);
        auto& state = far_[static_cast<std::size_t>(which)];
        const bool was = far_linked();
        if (thing.kind == FarKind::power || thing.kind == FarKind::dish) {
            if (state) return;
            if (thing.kind == FarKind::dish && !far_[0]) return note(p, "It has no power. Start the reactor at the base first.");
            const bool helped = p.tool == Tool::kit || std::any_of(players_.begin(), players_.end(), [&](const auto& other) {
                return other.first != id && !other.second.rover && other.second.down <= 0 && on_far(other.second) && outpost::distance(outpost::at(thing), {other.second.state.x, other.second.state.z}) < outpost::kFarHelp; });
            if (thing.broken && !helped) return note(p, "The mount is jammed. It takes two people, or a repair kit.");
            state = 1;
            send_all(far_message());
        }
        send_near(p, Writer(ToClient::far_used).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(which)).take());
        if (was || !far_linked()) return;
        for (auto& [who, other] : players_)
            if (on_far(other)) score(who, kFarPoints), count(who, Stat::far_links);
        find_signals();
        send_event(Event::linked, id, 0);
        send_crew();
    }
    void run_far(float seconds) {
        far_empty_ = std::any_of(players_.begin(), players_.end(), [](const auto& p) { return on_far(p.second); }) ? 0 : far_empty_ + seconds;
        if (far_empty_ < kFarRest || !far_[0]) return;
        far_.fill(0);
        send_all(far_message());
    }

    // ---- races ----
    std::string race_message() const {
        Writer out(ToClient::race);
        out.put(race_).put(static_cast<std::uint16_t>(std::clamp(race_time_ * 10, 0.0f, 65000.0f))).put(static_cast<std::uint8_t>(racers_.size()));
        for (const auto& [id, r] : racers_) out.put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(r.gates)).put(r.ms);
        return out.take();
    }
    int driven_by(int id) const {
        const auto p = players_.find(id);
        if (p == players_.end() || !p->second.rover || station::is_rocket(p->second.rover)) return 0;
        return rovers_.at(p->second.rover).seats[0] == id ? p->second.rover : 0;
    }
    bool on_grid(int id) const {
        const int rover = driven_by(id);
        return rover && outpost::distance({rovers_.at(rover).state.x, rovers_.at(rover).state.z}, outpost::kGates[0]) < outpost::kGrid;
    }
    void call_race(int id, Player& p) {
        if (race_ != Stage::none || !on_grid(id)) return;
        p.moved = Clock::now();
        race_ = Stage::warning, race_time_ = outpost::kRaceCountdown;
        racers_.clear();
        send_all(race_message());
    }
    void pass_gate(int id, float x, float z) {
        const auto it = racers_.find(id);
        if (race_ != Stage::on || it == racers_.end() || it->second.ms) return;
        Racer& r = it->second;
        if (outpost::distance({x, z}, outpost::kGates[r.gates]) > outpost::kGateRadius + 1.5f) return;
        if (++r.gates == outpost::kGateCount) {
            const bool first = std::none_of(racers_.begin(), racers_.end(), [](const auto& other) { return other.second.ms > 0; });
            r.ms = static_cast<std::uint32_t>(race_time_ * 1000);
            score(id, kRacePoints);
            count(id, Stat::races);
            if (store_.add_moon_race(players_[id].user_id, r.ms)) note(players_[id], "Your best time yet!");
            if (first && contest_) score(id, kWinPoints), count(id, Stat::race_wins);
            if (first) send_event(Event::race_won, id, 0);
            send_crew();
        }
        send_all(race_message());
    }
    void run_race(float seconds) {
        if (race_ == Stage::none) return;
        if (race_ == Stage::warning) {
            race_time_ -= seconds;
            if (race_time_ <= 0) {
                for (const auto& [id, p] : players_)
                    if (on_grid(id)) racers_[id] = {};
                contest_ = racers_.size() > 1;
                race_ = racers_.empty() ? Stage::none : Stage::on, race_time_ = 0;
                send_all(race_message());
            }
        } else {
            race_time_ += seconds;
            bool going = false;
            float last = 0;
            std::erase_if(racers_, [&](auto& r) {
                r.second.out = driven_by(r.first) ? 0 : r.second.out + seconds;
                return !r.second.ms && r.second.out > kRaceOut;
            });
            for (const auto& [id, r] : racers_) going |= !r.ms, last = std::max(last, static_cast<float>(r.ms) / 1000);
            if (racers_.empty() || race_time_ > outpost::kRaceTime || (!going && race_time_ > last + kRaceShown)) {
                race_ = Stage::none, race_time_ = 0;
                racers_.clear();
                send_all(race_message());
            }
        }
        if (race_ != Stage::none && ticks_ % 15 == 0) send_all(race_message());
    }

    // ---- matches in the ball court ----
    static bool in_court(const Player& p) { return p.orbit && station::room_at(body(p)) == station::kCourt; }
    std::string match_message() const {
        std::array<std::uint32_t, 2> teams{};
        for (const auto& [id, p] : players_)
            if (p.team) teams[static_cast<std::size_t>(p.team - 1)] |= bit(id);
        return Writer(ToClient::match).put(match_).put(static_cast<std::uint16_t>(std::max(0.0f, std::ceil(match_left_)))).put(goals_[0]).put(goals_[1]).put(teams[0]).put(teams[1]).take();
    }
    int team_size(int team) const { return static_cast<int>(std::count_if(players_.begin(), players_.end(), [&](const auto& p) { return p.second.team == team; })); }
    // Whoever is in the court plays, for the half they are in.
    void call_match(int) {
        if (match_ != Stage::none) return;
        for (auto& [id, p] : players_) p.team = !in_court(p) ? 0 : p.state.x < station::at(station::kRooms[station::kCourt].middle).x ? 1 : 2;
        for (auto& [id, p] : players_)
            if (p.team && std::abs(team_size(1) - team_size(2)) > 1 && team_size(p.team) > team_size(3 - p.team)) p.team = 3 - p.team;
        goals_ = {};
        match_ = Stage::warning, match_left_ = outpost::kMatchCountdown, match_empty_ = 0;
        send_all(match_message());
    }
    void run_match(float seconds) {
        if (match_ == Stage::none) return;
        bool anyone = false, joined = false;
        for (auto& [id, p] : players_) {
            if (!in_court(p)) continue;
            anyone = true;
            if (!p.team) p.team = team_size(1) <= team_size(2) ? 1 : 2, joined = true;
        }
        match_empty_ = anyone ? 0 : match_empty_ + seconds;
        match_left_ -= seconds;
        if (match_ == Stage::warning) {  // the ball waits in the middle
            ball_ = station::at(station::kRooms[station::kCourt].middle), ball_speed_ = {}, ball_by_ = 0;
            if (ticks_ % 5 == 0) send_all(ball_message());
            if (match_left_ <= 0) match_ = Stage::on, match_left_ = outpost::kMatchTime, joined = true;
        } else if (match_left_ <= 0 || match_empty_ > 10 || std::max(goals_[0], goals_[1]) >= outpost::kMatchGoals) {
            const int winner = goals_[0] == goals_[1] ? 0 : goals_[0] > goals_[1] ? 1 : 2;
            if (match_empty_ <= 10) {
                int one = 0;
                const bool both = team_size(1) && team_size(2);
                for (auto& [id, p] : players_) {
                    if (!winner || p.team != winner) continue;
                    one = id;
                    if (both) score(id, kWinPoints), count(id, Stat::match_wins);
                }
                send_event(Event::match_won, one, winner);
                send_crew();
            }
            match_ = Stage::none, match_left_ = 0;
            for (auto& [id, p] : players_) p.team = 0;
            return send_all(match_message());
        }
        if (joined || ticks_ % 15 == 0) send_all(match_message());
    }

    // ---- aliens and lasers ----
    Alien* add_alien(AlienKind kind, float x, float y, float z, int task = 0) {
        if (aliens_.size() >= kMostAliens) return nullptr;
        do {
            next_alien_ = next_alien_ % 250 + 1;
        } while (aliens_.contains(next_alien_));
        Alien& a = aliens_[next_alien_];
        a.id = next_alien_, a.kind = kind, a.x = x, a.y = y, a.z = z, a.task = task;
        a.health = a.most = breed(kind).health;
        a.wait = 1;
        return &a;
    }
    // On the ground, out of sight of nobody but not on top of anyone either.
    void add_near(AlienKind kind, float x, float z, float from, float to, int task = 0) {
        for (int tries = 0; tries < 12; ++tries) {
            const float angle = random(0, 6.2832f), far = random(from, to), px = x + far * std::cos(angle), pz = z + far * std::sin(angle);
            if (std::hypot(px, pz) < kAlienHome + 20 || std::hypot(px, pz) > world::kRadius) continue;
            add_alien(kind, px, world::height(px, pz), pz, task);
            return;
        }
    }
    int aliens_near(float x, float z, float within) const {
        return static_cast<int>(std::count_if(aliens_.begin(), aliens_.end(), [&](const auto& a) {
            return a.second.kind != AlienKind::nest && a.second.kind != AlienKind::mite && distance(a.second.x, a.second.z, x, z) < within; }));
    }
    // Now and then a single one, after someone who is out there. Tasks bring their own.
    void wander_in(float seconds) {
        next_alien_in_ -= seconds;
        if (next_alien_in_ > 0) return;
        const auto now = Clock::now();
        std::vector<const Player*> outside;
        for (const auto& [id, p] : players_)
            if (!p.orbit && !p.cave && !on_far(p) && !station::is_rocket(p.rover) && p.down <= 0 && now - p.joined > 40s && now - p.moved < kAway && std::hypot(p.state.x, p.state.z) > 130) outside.push_back(&p);
        if (outside.empty()) return;  // it comes once someone is
        const State& near = outside[static_cast<std::size_t>(random(0, static_cast<float>(outside.size()) - 0.001f))]->state;
        add_near(random(0, 1) < 0.14f ? AlienKind::brute : AlienKind::stalker, near.x, near.z, 65, 105);
        next_alien_in_ = kAlienEvery * (time_of_day() < world::kDaylight ? 1 : kNightAliens);
    }
    void hurt(int id, float much) {
        Player& p = players_[id];
        if (p.down > 0) return;
        const auto now = Clock::now();
        if (p.rover) much *= 0.5f;
        p.health -= much;
        p.hurt = now;
        send(p, Writer(ToClient::event).put(Event::hurt).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(much)).take());
        if (p.health > 0) return;
        step_out(id, true);
        drop(p);
        p.health = 0, p.down = kDownTime, p.revived = 0;
        send_event(Event::down, id, 0);
    }
    void move_aliens(float seconds) {
        for (auto it = aliens_.begin(); it != aliens_.end();) {
            Alien& a = it->second;
            const Breed& b = breed(a.kind);
            const bool space = a.kind == AlienKind::mite;
            a.biting = std::max(0.0f, a.biting - seconds);
            a.wait = std::max(0.0f, a.wait - seconds);
            if (a.kind == AlienKind::nest) {
                ++it;
                continue;
            }
            // Always after whoever is nearest.
            int target = 0;
            float nearest = space ? 200 : 170, crowd = 1e9f;
            for (const auto& [id, p] : players_) {
                if (p.cave || (p.orbit != space && !(p.rover && !space))) continue;
                const float d = space ? station::distance(a.spot(), spot(p.state)) : distance(a.x, a.z, p.state.x, p.state.z);
                crowd = std::min(crowd, d);
                if (exposed(p) && d < nearest) nearest = d, target = id;
            }
            a.alone = crowd > 260 ? a.alone + seconds : 0;
            if (a.alone > 15 && !a.task) {
                it = aliens_.erase(it);
                continue;
            }
            ++it;
            if (!target) continue;
            const Player& p = players_.at(target);
            const float dx = p.state.x - a.x, dy = p.state.y + 0.5f - a.y, dz = p.state.z - a.z, d = std::max(0.01f, std::hypot(dx, dy, dz));
            a.yaw = std::atan2(-dx, -dz);
            const bool close = d < b.reach;
            if (close && a.wait <= 0) {
                a.wait = b.every, a.biting = 0.45f;
                hurt(target, b.bite);
                continue;
            }
            if (nearest < b.reach * 0.75f) continue;
            const float step = std::min(b.speed * seconds, nearest);
            if (space) {
                a.x += dx / d * step, a.y += dy / d * step, a.z += dz / d * step;
            } else {
                const float flat = std::max(0.01f, std::hypot(dx, dz));
                a.x += dx / flat * step, a.z += dz / flat * step;
            }
            for (const auto& [other_id, other] : aliens_) {  // not all in one spot
                if (other_id == a.id || other.kind == AlienKind::nest) continue;
                const float ox = a.x - other.x, oy = space ? a.y - other.y : 0, oz = a.z - other.z, o = std::hypot(ox, oy, oz), room = (b.size + breed(other.kind).size) * 0.8f;
                if (o > room || o < 0.001f) continue;
                const float push = std::min(1.0f, seconds * 4) * (room - o) / o;
                a.x += ox * push, a.y += oy * push, a.z += oz * push;
            }
            if (space) continue;
            if (const float home = std::hypot(a.x, a.z); home < kAlienHome) a.x *= kAlienHome / std::max(home, 0.1f), a.z *= kAlienHome / std::max(home, 0.1f);
            a.y = world::height(a.x, a.z);
        }
    }
    void shoot(int id, Player& p, Reader& in, Clock::time_point now) {
        const int which = in.get<std::uint8_t>();
        const station::Spot end{in.get<float>(), in.get<float>(), in.get<float>()};
        if (!in.ok() || !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)) return;
        p.shots = std::min(14.0f, p.shots + std::chrono::duration<float>(now - p.shot).count() * 5);
        p.shot = now;
        const auto ride = rovers_.find(p.rover);
        const bool busy = ride != rovers_.end() && (station::is_rocket(p.rover) || ride->second.seats[0] == id);
        if (p.shots < 1 || p.down > 0 || busy || p.carries_task || station::distance(end, spot(p.state)) > kLaserRange + 15) return;
        --p.shots;
        p.moved = now;
        const auto it = aliens_.find(which);
        const bool hit = it != aliens_.end() && can_hit(p, it->second);
        send_all(Writer(ToClient::shot).put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(hit)).put(end.x).put(end.y).put(end.z).take(), true);
        if (!hit) return;
        Alien& a = it->second;
        a.hit_by.insert(id);
        Task* task = nullptr;
        for (auto& t : tasks_)
            if (t.id == a.task) task = &t;
        if (a.kind == AlienKind::nest && (!task || task->items[0].until <= 0)) return;  // the shield
        a.health -= 25;
        if (a.health > 0) return;
        const AlienKind kind = a.kind;
        for (const int who : a.hit_by) {
            if (!players_.contains(who)) continue;
            if (breed(kind).points) score(who, breed(kind).points);
            count(who, kind == AlienKind::nest ? Stat::nests : Stat::kills);
            if (kind == AlienKind::brute) count(who, Stat::brutes);
        }
        if (task) {
            ++task->killed;
            task->crew.insert(a.hit_by.begin(), a.hit_by.end());
        }
        aliens_.erase(it);
        send_event(Event::killed, id, static_cast<int>(kind));
        send_crew();
    }
    // Whether a laser gets there: near enough, and no hill in between.
    static bool can_hit(const Player& p, const Alien& a) {
        const auto from = spot(p.state);
        if (station::distance(from, a.spot()) > kLaserRange + 10) return false;
        if (p.cave || p.orbit != (a.kind == AlienKind::mite)) return false;
        for (int i = 1; i < 12 && !p.orbit; ++i) {
            const float t = static_cast<float>(i) / 12, x = from.x + (a.x - from.x) * t, z = from.z + (a.z - from.z) * t;
            if (world::height(x, z) > from.y + 1.4f + (a.y + breed(a.kind).size - from.y - 1.4f) * t + 1.5f) return false;
        }
        return true;
    }
    void heal(float seconds) {
        const auto now = Clock::now();
        std::vector<int> dead;
        for (auto& [id, p] : players_) {
            if (p.down <= 0) {
                const bool sheltered = p.orbit ? station::room_at(spot(p.state)) >= 0 : std::hypot(p.state.x, p.state.z) < kSafe || in_room(p.state.x, p.state.z);
                if (sheltered || std::chrono::duration<float>(now - p.hurt).count() > kHealthTime) p.health = std::min(100.0f, p.health + seconds * (sheltered ? 15 : 5));
                continue;
            }
            int helper = 0;
            for (const auto& [other_id, other] : players_)
                if (other_id != id && !other.rover && other.down <= 0 && (other.state.flags & State::working) && other.state.task == kReviving && other.state.item == id &&
                    station::distance(spot(other.state), spot(p.state)) < kReach + 1.5f)
                    helper = other_id;
            if (helper) {  // the clock stands still meanwhile
                p.revived += seconds * skill(helper);
                if (p.revived < kReviveTime) continue;
                p.down = 0, p.health = 50, p.hurt = p.moved = now;
                score(helper, kRevivePoints);
                count(helper, Stat::revives);
                send_event(Event::revived, id, helper);
                send_crew();
                continue;
            }
            p.revived = 0;
            p.down -= seconds;
            if (p.down <= 0) dead.push_back(id);
        }
        for (const int id : dead) {
            send_event(Event::died, id, 0);
            go_home(id);
        }
    }

    // ---- tasks ----
    int awake(bool orbit = false) const {  // people there that tasks can count on
        const auto now = Clock::now();
        return static_cast<int>(std::count_if(players_.begin(), players_.end(), [&](const auto& p) {
            const bool up = p.second.orbit || station::is_rocket(p.second.rover);
            return up == orbit && !p.second.cave && !on_far(p.second) && now - p.second.moved < kAway; }));
    }
    bool level_ground(float x, float z) const {
        for (const int lift : {0, 1})  // leave these alone
            if (cave::distance({x, z}, cave::place(cave::kThings[lift])) < 30) return false;
        for (const auto& [number, part] : parts_)
            if (outpost::distance(part.at(), {x, z}) < 16) return false;
        const float h = world::height(x, z);
        for (const auto& [dx, dz] : {std::pair{4.0f, 0.0f}, {-4.0f, 0.0f}, {0.0f, 4.0f}, {0.0f, -4.0f}})
            if (std::abs(world::height(x + dx, z + dz) - h) > 1.3f) return false;
        return true;
    }
    std::pair<float, float> near(float x, float z, float from, float to) {
        for (int tries = 0;; ++tries) {
            const float angle = random(0, 6.2832f), far = random(from, to);
            const float px = x + far * std::cos(angle), pz = z + far * std::sin(angle);
            if (level_ground(px, pz) || tries > 40) return {px, pz};
        }
    }
    void add_item(Task& t, std::pair<float, float> at) {
        Item item;
        item.x = at.first, item.y = world::height(at.first, at.second), item.z = at.second;
        t.items.push_back(item);
    }
    static void add_item(Task& t, station::Spot at) {
        Item item;
        item.x = at.x, item.y = at.y, item.z = at.z;
        t.items.push_back(item);
    }
    int free_task_id() {
        do {
            next_task_ = next_task_ % 250 + 1;
        } while (std::any_of(tasks_.begin(), tasks_.end(), [&](const auto& other) { return other.id == next_task_; }));
        return next_task_;
    }
    std::vector<std::uint8_t> new_code() {
        std::vector<std::uint8_t> code{1, 2, 3, 4};
        std::shuffle(code.begin(), code.end(), random_);
        return code;
    }
    void fill_tasks() {
        if (std::none_of(tasks_.begin(), tasks_.end(), [](const auto& t) { return in_orbit(t.kind); })) tasks_.push_back(orbit_task());
        fill_apart();
        while (std::count_if(tasks_.begin(), tasks_.end(), [](const auto& t) { return !in_orbit(t.kind) && !apart(t.kind); }) < kTasks) {
            Task t;
            t.id = free_task_id();
            // One of a kind that is not open yet, and not the one just done, if there is a choice.
            std::vector<TaskKind> choice;
            for (const bool strict : {true, false})
                for (const auto kind : kinds_)
                    if (choice.empty() || strict)
                        if ((!strict || kind != last_kind_) && std::none_of(tasks_.begin(), tasks_.end(), [&](const auto& other) { return other.kind == kind; })) choice.push_back(kind);
            if (choice.empty()) choice = kinds_;
            t.kind = choice[static_cast<std::size_t>(random(0, static_cast<float>(choice.size()) - 0.001f))];
            const float farthest = std::min(420.0f + 180.0f * static_cast<float>(level), 2500.0f);
            for (int tries = 0; tries < 60; ++tries) {
                std::tie(t.x, t.z) = near(0, 0, 170, farthest);
                if (level_ground(t.x, t.z) && std::none_of(tasks_.begin(), tasks_.end(), [&](const auto& other) {
                        return !in_orbit(other.kind) && distance(other.x, other.z, t.x, t.z) < 220; }) &&
                    std::none_of(built_.begin(), built_.end(), [&](const auto& b) { return distance(static_cast<float>(b.x) / 100, static_cast<float>(b.z) / 100, t.x, t.z) < 60; }))
                    break;
            }
            t.y = world::height(t.x, t.z);
            const int people = std::clamp(awake(), 1, 4);
            const auto round = [&](int n, float far, float turned) {
                for (int i = 0; i < n; ++i) {
                    const float angle = 6.2832f * static_cast<float>(i) / static_cast<float>(n) + turned;
                    add_item(t, std::pair{t.x + far * std::cos(angle), t.z + far * std::sin(angle)});
                }
            };
            switch (t.kind) {
                case TaskKind::samples:
                    for (int i = 0; i < 3 + 2 * people; ++i) add_item(t, near(t.x, t.z, 6, 40));
                    break;
                case TaskKind::align: round(4, 13, 0.6f); break;  // more may come while it is open
                case TaskKind::repair:
                    add_item(t, std::pair{t.x, t.z});
                    add_item(t, near(t.x, t.z, 24, 36));  // its generator
                    break;
                case TaskKind::code:
                    add_item(t, std::pair{t.x, t.z});
                    round(4, random(26, 34), random(0, 6));
                    t.code = new_code();
                    break;
                case TaskKind::nest: {
                    add_item(t, near(t.x, t.z, 22, 30));  // the generator of its shield
                    if (Alien* nest = add_alien(AlienKind::nest, t.x, t.y, t.z, t.id)) nest->health = nest->most = 400 + 200 * static_cast<float>(people);
                    break;
                }
                case TaskKind::cells:
                    for (int i = 0; i < std::min(2 + people, 6); ++i) add_item(t, near(t.x, t.z, 35, 75));
                    break;
                default: add_item(t, std::pair{t.x, t.z});
            }
            t.needed = static_cast<int>(t.items.size());
            tasks_.push_back(std::move(t));
        }
    }
    // One mission for each two people, up to two.
    void fill_apart() {
        const auto open = [&] { return std::count_if(tasks_.begin(), tasks_.end(), [](const auto& t) { return apart(t.kind); }); };
        while (!apart_kinds_.empty() && open() < std::min(awake() / 2, 2)) {
            std::vector<TaskKind> choice;
            for (const auto kind : apart_kinds_)
                if (kind != last_apart_ && std::none_of(tasks_.begin(), tasks_.end(), [&](const auto& t) { return t.kind == kind; })) choice.push_back(kind);
            if (choice.empty()) choice = apart_kinds_;
            tasks_.push_back(apart_task(choice[static_cast<std::size_t>(random(0, static_cast<float>(choice.size()) - 0.001f))]));
        }
    }
    Task apart_task(TaskKind kind) {
        Task t;
        t.id = free_task_id();
        t.kind = last_apart_ = kind;
        t.needed = 2;
        const auto good = [&](float x, float z) {
            return level_ground(x, z) && std::hypot(x, z) > 170 && std::hypot(x, z) < world::kRadius - 200 &&
                   std::none_of(tasks_.begin(), tasks_.end(), [&](const auto& other) {
                       return !in_orbit(other.kind) && (distance(other.x, other.z, x, z) < 120 || (apart(other.kind) && distance(other.bx, other.bz, x, z) < 120)); });
        };
        for (int tries = 0; tries < 80; ++tries) {
            std::tie(t.x, t.z) = near(0, 0, 200, 420);
            std::tie(t.bx, t.bz) = near(t.x, t.z, 260, 380);  // too far to see, a minute on foot
            if (good(t.x, t.z) && good(t.bx, t.bz)) break;
        }
        t.y = world::height(t.x, t.z);
        const auto round = [&](float x, float z, int n, float far, float turned) {
            for (int i = 0; i < n; ++i) {
                const float angle = 6.2832f * static_cast<float>(i) / static_cast<float>(n) + turned;
                add_item(t, std::pair{x + far * std::cos(angle), z + far * std::sin(angle)});
            }
        };
        if (kind == TaskKind::search) {
            add_item(t, std::pair{t.x, t.z});
            for (int i = 0; i < 3; ++i) {
                std::pair<float, float> at;
                for (int tries = 0; tries < 40; ++tries) {
                    at = near(t.x, t.z, 110, 240);
                    if (std::hypot(at.first, at.second) > 80 && std::none_of(t.items.begin() + 1, t.items.end(), [&](const Item& other) { return distance(other.x, other.z, at.first, at.second) < 90; })) break;
                }
                add_item(t, at);
            }
        } else if (kind == TaskKind::crane) {
            round(t.x, t.z, 4, 3.6f, -1.5708f);  // north, east, south, west: north is -z
            add_item(t, std::pair{t.bx, t.bz});
            add_item(t, crane_target(t));
        } else {
            add_item(t, std::pair{t.x, t.z});
            add_item(t, std::pair{t.bx, t.bz});
            if (kind == TaskKind::relays) {
                round(t.x, t.z, kRelayPylons, 9, random(0, 6));
                round(t.bx, t.bz, kRelayPylons, 9, random(0, 6));
                t.code = relay_code();
            }
        }
        return t;
    }
    // Somewhere else on the crane's yard than where its load is now.
    std::pair<float, float> crane_target(const Task& t) {
        const Item& load = t.items[4];
        for (int tries = 0;; ++tries) {
            const float angle = random(0, 6.2832f), far = random(0, 20), x = t.bx + far * std::cos(angle), z = t.bz + far * std::sin(angle);
            const float way = distance(x, z, load.x, load.z);
            if ((way > 11 && way < 24) || tries > 60) return {x, z};
        }
    }
    // The items to press, turn by turn: one at A, one at B, and so on.
    std::vector<std::uint8_t> relay_code() {
        std::array<std::uint8_t, kRelayPylons> a, b;
        for (int i = 0; i < kRelayPylons; ++i) a[i] = static_cast<std::uint8_t>(2 + i), b[i] = static_cast<std::uint8_t>(2 + kRelayPylons + i);
        std::shuffle(a.begin(), a.end(), random_), std::shuffle(b.begin(), b.end(), random_);
        std::vector<std::uint8_t> code;
        for (int i = 0; i < kRelayPylons; ++i) code.push_back(a[i]), code.push_back(b[i]);
        return code;
    }
    std::vector<int> around(float x, float z, float within) const {
        std::vector<int> out;
        for (const auto& [id, p] : players_)
            if (!p.orbit && !p.cave && !station::is_rocket(p.rover) && p.down <= 0 && distance(p.state.x, p.state.z, x, z) < within) out.push_back(id);
        return out;
    }

    Task orbit_task() {
        Task t;
        t.id = free_task_id();
        do {
            t.kind = orbit_kinds_[static_cast<std::size_t>(random(0, static_cast<float>(orbit_kinds_.size()) - 0.001f))];
        } while (t.kind == last_orbit_ && orbit_kinds_.size() > 1);
        last_orbit_ = t.kind;
        const auto& middle = station::kMiddle;
        t.x = middle.x, t.y = middle.y, t.z = middle.z;
        const int people = std::clamp(awake(true), 1, 4);
        if (t.kind == TaskKind::salvage) {
            for (int i = 0; i < 2 + people; ++i) {
                const float angle = random(0, 6.2832f), far = random(55, 100), up = random(-0.7f, 0.7f);
                add_item(t, station::at({far * std::cos(up) * std::cos(angle), far * std::sin(up), std::abs(far * std::cos(up) * std::sin(angle)) + 14}));
            }
        } else if (t.kind == TaskKind::breakers) {
            for (const auto& at : station::kBreakers) add_item(t, station::at(at));
        }
        t.needed = static_cast<int>(t.items.size());
        return t;
    }

    // Who has their hands on this item right now.
    std::vector<int> hands(const Task& t, std::size_t item) const {
        std::vector<int> out;
        for (const auto& [id, p] : players_)
            if (!p.rover && p.down <= 0 && p.orbit == in_orbit(t.kind) && (p.state.flags & State::working) && p.state.task == t.id && p.state.item == item &&
                station::distance(spot(p.state), {t.items[item].x, t.items[item].y, t.items[item].z}) < kReach + 2.5f)
                out.push_back(id);
        return out;
    }
    // Puts down what they carry, where they are.
    void drop(Player& p) {
        for (auto& t : tasks_)
            if (t.id == p.carries_task) {
                Item& item = t.items[static_cast<std::size_t>(p.carries_item)];
                item.x = p.state.x, item.y = p.orbit ? p.state.y : world::height(p.state.x, p.state.z), item.z = p.state.z;
                item.holder = 0, item.progress = 0;
            }
        p.carries_task = p.carries_item = 0;
    }

    // True once it is done.
    bool advance(Task& t, float seconds) {
        t.workers = 0;
        switch (t.kind) {
            case TaskKind::samples: return advance_samples(t, seconds);
            case TaskKind::repair: {
                const auto fixing = hands(t, 0), power = hands(t, 1);
                t.needed = awake() >= 2 ? 2 : 1;
                t.items[1].done = t.needed == 1 || !power.empty();
                t.workers = static_cast<int>(fixing.size() + power.size());
                t.crew.insert(fixing.begin(), fixing.end());
                t.crew.insert(power.begin(), power.end());
                float n = 0;
                for (const int who : fixing) n += skill(who);
                if (t.items[1].done && n > 0) t.progress += seconds / kRepairTime * (t.needed == 2 ? 1.8f : 1) * (1 + 0.5f * (n - 1));
                return t.progress >= 1;
            }
            case TaskKind::align: return advance_align(t, seconds);
            case TaskKind::haul: return advance_haul(t, seconds);
            case TaskKind::drill: {
                const auto who = hands(t, 0);
                t.workers = static_cast<int>(who.size());
                if (who.empty()) return false;
                for (const auto& [id, p] : players_)  // those who guard it count as well
                    if (!p.orbit && !p.cave && distance(p.state.x, p.state.z, t.x, t.z) < 45) t.crew.insert(id);
                t.progress += seconds / kDrillTime;
                t.wave -= seconds;
                if (t.wave <= 0) {
                    t.wave = 18;
                    if (aliens_near(t.x, t.z, 90) < 3) add_near(random(0, 1) < 0.12f ? AlienKind::brute : AlienKind::stalker, t.x, t.z, 50, 75);
                }
                return t.progress >= 1;
            }
            case TaskKind::code: return advance_code(t, seconds);
            case TaskKind::nest: {
                const auto who = hands(t, 0);
                Item& generator = t.items[0];
                t.workers = static_cast<int>(who.size());
                t.crew.insert(who.begin(), who.end());
                generator.until = who.empty() ? generator.until - seconds : 6;
                generator.done = generator.until > 0;
                const auto nest = std::find_if(aliens_.begin(), aliens_.end(), [&](const auto& a) { return a.second.kind == AlienKind::nest && a.second.task == t.id; });
                if (nest == aliens_.end()) return true;
                t.progress = 1 - nest->second.health / nest->second.most;
                t.wave -= seconds;
                if (t.wave <= 0 && std::any_of(players_.begin(), players_.end(), [&](const auto& p) { return exposed(p.second) && !p.second.orbit && distance(p.second.state.x, p.second.state.z, t.x, t.z) < 70; })) {
                    t.wave = 20;
                    if (aliens_near(t.x, t.z, 90) < 2) add_alien(AlienKind::stalker, t.x + random(-5, 5), t.y, t.z + random(-5, 5));
                }
                return false;
            }
            case TaskKind::relays: return advance_relays(t, seconds);
            case TaskKind::keys: return advance_keys(t, seconds);
            case TaskKind::crane: return advance_crane(t, seconds);
            case TaskKind::search: return advance_search(t, seconds);
            case TaskKind::cells:
            case TaskKind::salvage: return advance_cargo(t, seconds);
            case TaskKind::breakers: {
                const int people = std::max(1, awake(true));
                t.needed = std::min(static_cast<int>(t.items.size()), 1 + people);
                for (std::size_t i = 0; i < t.items.size(); ++i) {
                    Item& item = t.items[i];
                    const auto who = hands(t, i);
                    item.until = std::max(0.0f, item.until - seconds);
                    item.progress = who.empty() ? 0 : item.progress + seconds;
                    if (item.progress >= kSwitchTime) {
                        item.until = people > 1 ? 14 : 35;  // alone, it takes a while to get across
                        t.crew.insert(who.begin(), who.end());
                    }
                    item.done = item.until > 0;
                    t.workers += item.done;
                }
                t.progress = static_cast<float>(t.workers) / static_cast<float>(t.needed);
                return t.workers >= t.needed;
            }
            case TaskKind::purge: {
                const int people = awake(true);
                if (!t.needed && people) t.needed = 2 + std::min(people, 4);
                if (!t.needed) return false;
                t.workers = t.killed;
                t.progress = static_cast<float>(t.killed) / static_cast<float>(t.needed);
                t.wave -= seconds;
                if (people && t.wave <= 0 && t.spawned < t.needed && t.spawned - t.killed < 1 + people) {
                    t.wave = 5;
                    const float angle = random(0, 6.2832f);
                    const auto at = station::at({92 * std::cos(angle), random(-25, 35), 92 * std::sin(angle)});
                    if (add_alien(AlienKind::mite, at.x, at.y, at.z, t.id)) ++t.spawned;
                }
                return t.killed >= t.needed;
            }
        }
        return false;
    }
    bool advance_samples(Task& t, float seconds) {
        int done = 0;
        for (std::size_t i = 0; i < t.items.size(); ++i) {
            Item& item = t.items[i];
            if (!item.done) {
                const auto who = hands(t, i);
                t.workers += static_cast<int>(who.size());
                item.progress = who.empty() ? 0 : item.progress + seconds;
                if (item.progress >= kSampleTime) {
                    item.done = true;
                    t.crew.insert(who.begin(), who.end());
                    score(who[0], kSamplePoints);
                    count(who[0], Stat::samples);
                    send_event(Event::sample, who[0], t.id);
                }
            }
            done += item.done;
        }
        t.progress = static_cast<float>(done) / static_cast<float>(t.items.size());
        return done == static_cast<int>(t.items.size());
    }
    bool advance_align(Task& t, float seconds) {
        std::set<int> standing;
        for (auto& item : t.items) {
            item.done = false;
            for (const auto& [id, p] : players_) {
                if (p.rover || p.orbit || p.cave || p.down > 0 || distance(p.state.x, p.state.z, item.x, item.z) > kPadRadius) continue;
                item.done = true;
                standing.insert(id);
                break;
            }
            t.workers += item.done;
        }
        t.needed = std::min(static_cast<int>(t.items.size()), std::max(1, awake()));
        if (t.workers >= t.needed) {
            t.crew = standing;
            t.progress += seconds / kAlignTime;
        } else {
            t.progress = std::max(0.0f, t.progress - seconds / kAlignTime);
        }
        return t.progress >= 1;
    }
    bool advance_haul(Task& t, float seconds) {
        if (!t.carrier) {
            const auto who = hands(t, 0);
            t.workers = static_cast<int>(who.size());
            const auto rover = std::find_if(rovers_.begin(), rovers_.end(), [&](const auto& r) {
                return !station::is_rocket(r.first) && !r.second.cargo && distance(r.second.state.x, r.second.state.z, t.x, t.z) < kLoadDistance; });
            if (who.empty() || rover == rovers_.end()) {
                t.progress = 0;
                return false;
            }
            t.progress += seconds / kLoadTime * static_cast<float>(who.size());
            if (t.progress < 1) return false;
            t.crew.insert(who.begin(), who.end());
            t.progress = 0;
            t.items[0].done = true;
            t.carrier = rover->first;
            rover->second.cargo = t.id;
            rover->second.used = Clock::now();
            send_event(Event::loaded, who[0], t.id);
            return false;
        }
        Rover& r = rovers_[t.carrier];
        for (const auto seat : r.seats)
            if (seat) t.crew.insert(seat);
        if (std::hypot(r.state.x, r.state.z) > kDropDistance) return false;
        r.cargo = 0;
        return true;
    }
    bool advance_code(Task& t, float seconds) {
        // Only those at the terminal see the order. They have to tell the others.
        if (ticks_ % 8 == 0)
            for (auto& [id, p] : players_) {
                if (p.orbit || p.cave || p.rover || distance(p.state.x, p.state.z, t.x, t.z) > kReach + 1) continue;
                Writer out(ToClient::code);
                out.put(static_cast<std::uint8_t>(t.id)).put(static_cast<std::uint8_t>(t.code.size()));
                for (const auto part : t.code) out.put(part);
                send(p, out.take());
            }
        for (std::size_t i = 1; i < t.items.size(); ++i) {
            Item& item = t.items[i];
            const auto who = hands(t, i);
            t.workers += static_cast<int>(who.size());
            if (who.empty()) {
                item.progress = 0, item.touched = false;
                continue;
            }
            item.progress += seconds;
            if (item.touched || item.done || item.progress < kPressTime) continue;
            item.touched = true;
            t.crew.insert(who.begin(), who.end());
            if (t.code[t.step] == i) {
                item.done = true;
                ++t.step;
                for (const auto& [id, p] : players_)  // whoever reads it out has a share in it
                    if (!p.orbit && !p.cave && distance(p.state.x, p.state.z, t.x, t.z) < kReach + 1) t.crew.insert(id);
            } else {
                t.step = 0;
                t.code = new_code();
                for (auto& other : t.items) other.done = false;
                send_event(Event::code_wrong, who[0], t.id);
            }
        }
        t.progress = static_cast<float>(t.step) / static_cast<float>(t.code.size());
        return t.step == t.code.size();
    }
    // Whether there is someone at both sites. Whoever is there has a share in the task.
    bool both_there(Task& t, const std::vector<int>& here, const std::vector<int>& there) {
        t.workers = !here.empty() + !there.empty();
        if (t.workers < 2) return false;
        t.crew.insert(here.begin(), here.end());
        t.crew.insert(there.begin(), there.end());
        return true;
    }
    bool advance_relays(Task& t, float seconds) {
        const std::vector<int> there[] = {around(t.x, t.z, kSiteRadius), around(t.bx, t.bz, kSiteRadius)};
        const bool both = both_there(t, there[0], there[1]);
        if (ticks_ % 8 == 0)
            for (const std::size_t site : {0, 1}) {
                Writer out(ToClient::code);  // the other site's order, as pylons from 1
                out.put(static_cast<std::uint8_t>(t.id)).put(static_cast<std::uint8_t>(kRelayPylons));
                for (std::size_t i = 1 - site; i < t.code.size(); i += 2) out.put(static_cast<std::uint8_t>((t.code[i] - 2) % kRelayPylons + 1));
                const auto message = out.take();
                for (const int id : there[site]) send(players_[id], message);
            }
        for (std::size_t i = 2; i < t.items.size(); ++i) {
            Item& item = t.items[i];
            const auto who = hands(t, i);
            if (who.empty() || !both) {
                item.progress = 0, item.touched = !who.empty() && item.touched;
                continue;
            }
            item.progress += seconds;
            if (item.touched || item.done || item.progress < kPressTime) continue;
            item.touched = true;
            if (t.code[t.step] == i) {
                item.done = true;
                if (++t.step == t.code.size()) break;
            } else {
                t.step = 0;
                t.code = relay_code();
                for (auto& other : t.items) other.done = false;
                send_event(Event::code_wrong, who[0], t.id);
            }
        }
        t.progress = static_cast<float>(t.step) / static_cast<float>(t.code.size());
        return t.step == t.code.size();
    }
    // Each key counts from the moment it is turned, and has to be let go in between.
    bool advance_keys(Task& t, float seconds) {
        const bool both = both_there(t, around(t.x, t.z, kSiteRadius), around(t.bx, t.bz, kSiteRadius));
        t.wave = std::max(0.0f, t.wave - seconds);
        bool late = false;
        for (std::size_t i = 0; i < 2; ++i) {
            Item& item = t.items[i];
            const bool turned = !hands(t, i).empty();
            if (item.until > 0) late |= (item.until -= seconds) <= 0;
            if (turned && !item.touched && both && t.wave <= 0) item.until = kTogether;
            item.touched = turned;
        }
        if (t.items[0].until > 0 && t.items[1].until > 0) {
            ++t.step;
            t.wave = kKeyRest;
            send_event(Event::placed, 0, t.id);
        } else if (late) {  // back to the start, or trying often enough would do
            t.step = 0;
            t.wave = kKeyRest;
            send_event(Event::missed, 0, t.id);
        }
        if (t.wave > 0) t.items[0].until = t.items[1].until = 0;
        for (auto& item : t.items) item.done = item.until > 0;
        t.progress = static_cast<float>(t.step) / kKeyRounds;
        return t.step == kKeyRounds;
    }
    bool advance_crane(Task& t, float seconds) {
        const bool both = both_there(t, around(t.x, t.z, kSiteRadius), around(t.bx, t.bz, kSpotterRadius));
        Item& load = t.items[4];
        const Item& target = t.items[5];
        bool moving = false;
        for (std::size_t i = 0; i < 4; ++i) {
            t.items[i].done = both && !hands(t, i).empty();
            if (!t.items[i].done) continue;
            moving = true;
            constexpr float way[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
            const float x = load.x + way[i][0] * kCraneSpeed * seconds, z = load.z + way[i][1] * kCraneSpeed * seconds;
            if (distance(x, z, t.bx, t.bz) > 26) continue;
            load.x = x, load.z = z, load.y = world::height(x, z);
        }
        const bool there = !moving && both && distance(load.x, load.z, target.x, target.z) < kLoadRadius;
        load.progress = there ? load.progress + seconds : 0;
        load.done = there;
        if (load.progress >= kSettleTime) {
            load.progress = 0, load.done = false;
            ++t.step;
            send_event(Event::placed, 0, t.id);
            if (t.step < kLoads) {
                const auto [x, z] = crane_target(t);
                t.items[5].x = x, t.items[5].z = z, t.items[5].y = world::height(x, z);
            }
        }
        t.progress = static_cast<float>(t.step) / kLoads;
        return t.step == kLoads;
    }
    bool advance_search(Task& t, float seconds) {
        const auto guides = around(t.x, t.z, kReach + 2);
        std::vector<std::tuple<float, int, std::uint8_t>> walkers;  // how far, who, which way
        for (const auto& [id, p] : players_) {
            if (p.orbit || p.cave || station::is_rocket(p.rover) || p.down > 0 || std::find(guides.begin(), guides.end(), id) != guides.end()) continue;
            const Item* nearest = nullptr;
            for (std::size_t i = 1; i < t.items.size(); ++i)
                if (!t.items[i].done && (!nearest || distance(p.state.x, p.state.z, t.items[i].x, t.items[i].z) < distance(p.state.x, p.state.z, nearest->x, nearest->z))) nearest = &t.items[i];
            if (!nearest) continue;
            const float dx = nearest->x - p.state.x, dz = nearest->z - p.state.z;
            walkers.emplace_back(std::hypot(dx, dz), id, static_cast<std::uint8_t>(static_cast<int>(std::lround(std::atan2(dx, -dz) / 0.785398f) + 8) % 8));
        }
        std::sort(walkers.begin(), walkers.end());
        if (walkers.size() > 4) walkers.resize(4);
        if (ticks_ % 8 == 0 && !guides.empty()) {
            Writer out(ToClient::bearings);
            out.put(static_cast<std::uint8_t>(t.id)).put(static_cast<std::uint8_t>(walkers.size()));
            for (const auto& [far, id, way] : walkers) out.put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint16_t>(std::min(far, 65000.0f))).put(way);
            const auto message = out.take();
            for (const int id : guides) send(players_[id], message);
        }
        t.items[0].done = !guides.empty();
        t.workers = !guides.empty();
        int done = 0;
        for (std::size_t i = 1; i < t.items.size(); ++i) {
            Item& item = t.items[i];
            const auto who = item.done ? std::vector<int>{} : hands(t, i);
            t.workers = std::max(t.workers, who.empty() ? 0 : 1 + !guides.empty());
            item.progress = who.empty() || guides.empty() ? 0 : item.progress + seconds;
            if (item.progress >= kDigTime) {
                item.done = true;
                t.crew.insert(who.begin(), who.end());
                t.crew.insert(guides.begin(), guides.end());
                send_event(Event::placed, who[0], t.id);
            }
            done += item.done;
        }
        t.progress = static_cast<float>(done) / static_cast<float>(t.items.size() - 1);
        return done == static_cast<int>(t.items.size()) - 1;
    }
    bool advance_cargo(Task& t, float seconds) {
        const bool space = in_orbit(t.kind);
        int done = 0;
        for (std::size_t i = 0; i < t.items.size(); ++i) {
            Item& item = t.items[i];
            if (item.done) {
                ++done;
            } else if (!item.holder) {
                const auto who = hands(t, i);
                item.progress = who.empty() ? 0 : item.progress + seconds;
                if (item.progress < kGrabTime) continue;
                const auto free = std::find_if(who.begin(), who.end(), [&](int id) { return !players_[id].carries_task; });
                if (free == who.end()) continue;
                item.holder = *free;
                players_[*free].carries_task = t.id, players_[*free].carries_item = static_cast<int>(i);
            } else {
                Player& p = players_[item.holder];
                ++t.workers;
                const float left = space ? station::distance(spot(p.state), station::kMiddle) : distance(p.state.x, p.state.z, t.x, t.z);
                if (left > (space ? station::kHubSize : 5)) continue;
                const int who = item.holder;
                t.crew.insert(who);
                drop(p);
                item.done = true;
                score(who, kSamplePoints);
                count(who, Stat::samples);
                send_event(Event::sample, who, t.id);
            }
        }
        t.progress = static_cast<float>(done) / static_cast<float>(t.items.size());
        return done == static_cast<int>(t.items.size());
    }

    void finish(const Task& t) {
        store_.add_moon_task_done();
        ++total_;
        if (!in_orbit(t.kind) && !apart(t.kind)) last_kind_ = t.kind;
        for (auto& [id, p] : players_)
            if (p.carries_task == t.id) p.carries_task = p.carries_item = 0;
        for (const int id : t.crew) {
            score(id, apart(t.kind) ? kApartPoints : kTaskPoints);
            count(id, Stat::tasks);
            if (in_orbit(t.kind)) count(id, Stat::orbit_tasks);
            if (apart(t.kind)) count(id, Stat::apart_tasks);
        }
        send_event(Event::task_done, t.crew.empty() ? 0 : *t.crew.begin(), static_cast<int>(t.kind));
        if (t.kind == TaskKind::repair || t.kind == TaskKind::align || t.kind == TaskKind::drill || t.kind == TaskKind::cells) {  // these stay
            built_.push_back({static_cast<int>(t.kind), std::lround(t.x * 100), std::lround(t.z * 100)});
            if (built_.size() > 40) built_.erase(built_.begin());
            store_.add_moon_built(built_.back());
            send_all(built_message());
        }
        const int now = progress(total_).level;
        if (now != level) {
            level = now;
            add_rovers();
            send_event(Event::level_up, 0, now);
        }
        ++shift_done_;
        if (shift_done_ == shift_goal_) {
            for (const auto& [id, p] : players_) score(id, kShiftPoints), count(id, Stat::shifts);
            send_event(Event::shift_won, 0, shift_done_);
        }
        send_shift();
        send_crew();
    }

    // ---- time ----
    // Everyone works against the same clock. It runs only while someone plays.
    void start_shift() {
        shift_left_ = kShiftTime;
        shift_done_ = 0;
        shift_goal_ = 3 + std::clamp(awake(), 1, 5);
    }
    void wait() {
        timer_.expires_after(kTick);
        timer_.async_wait([self = shared_from_this()](boost::system::error_code error) {
            if (error) return;
            try {
                self->tick();
            } catch (const std::exception& e) {
                api::alert(std::string("error: ") + e.what());
            }
            if (self->players_.empty()) self->running_ = false;
            else self->wait();
        });
    }

    void tick() {
        const auto now = Clock::now();
        const float seconds = std::min(0.5f, std::chrono::duration<float>(now - last_tick_).count());
        last_tick_ = now;
        ++ticks_;

        for (auto it = players_.begin(); it != players_.end();) {
            const int id = it->first;
            Player& p = it->second;
            ++it;  // the call to end() below takes them out
            if (now - p.heard > kGone) {
                end(id, "You were away for a while. Reload the page to come back.");
            } else if (now - p.checked > 30s) {
                p.checked = now;
                const auto user = accounts_.signed_in_user(p.header);
                if (!user || user->id != p.user_id) end(id, "You are signed out.");
            } else if (p.rover && rovers_[p.rover].seats[0] == id && now - p.heard > 20s) {
                // Nobody should have to wait in a rover for someone who is gone.
                if (station::is_rocket(p.rover) && flying(rovers_[p.rover])) go_home(id);
                else step_out(id);
            }
        }
        for (auto& [id, r] : rovers_) {
            if (!r.empty()) continue;
            if (station::is_rocket(id)) {  // back to its pad by itself, but not from under someone at the station
                const auto& pad = station::kPads[id - station::kFirstRocket];
                const bool there = !r.docked && distance(r.state.x, r.state.z, pad.x, pad.z) < 12;
                // Nobody should be stuck on the far side either.
                if (!r.docked && world::far_side(r.state.x, r.state.z) && std::any_of(players_.begin(), players_.end(), [](const auto& p) { return on_far(p.second); })) {
                    r.used = now;
                    continue;
                }
                if (there || now - r.used < (flying(r) ? 0s : 60s) || (r.docked && awake(true))) continue;
            } else {
                if (now - r.used < kRoverRecall || std::hypot(r.state.x, r.state.z) < 80) continue;
                if (std::any_of(players_.begin(), players_.end(), [&](const auto& p) {
                        return distance(p.second.state.x, p.second.state.z, r.state.x, r.state.z) < 150; }))
                    continue;
                for (auto& t : tasks_)
                    if (t.carrier == id) t.carrier = 0, t.items[0].done = false;
                r.cargo = 0;
            }
            r.docked = 0;
            r.state = parked(id);
        }

        wander_in(seconds);
        move_aliens(seconds);
        heal(seconds);
        move_things(seconds);
        run_cave(seconds);
        run_sky(seconds);
        run_turrets(seconds);
        run_race(seconds);
        run_match(seconds);
        run_far(seconds);
        if (ticks_ % 10 == 0) send_parts(true);

        std::vector<Task> done;
        for (auto it = tasks_.begin(); it != tasks_.end();) {
            if (advance(*it, seconds)) {
                done.push_back(std::move(*it));
                it = tasks_.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& t : done) finish(t);
        alone_ = awake() >= 2 ? 0 : alone_ + seconds;
        if (alone_ > kAloneTime) std::erase_if(tasks_, [](const auto& t) { return apart(t.kind); });
        fill_tasks();
        if (!done.empty() || ticks_ % 3 == 0) send_tasks(true);

        shift_left_ -= seconds;
        if (shift_left_ <= 0) {
            send_event(Event::shift_over, 0, shift_done_);
            start_shift();
            send_shift();
            send_crew();
        } else if (ticks_ % 75 == 0) {
            send_shift();
        }
        send_positions();
    }

    void send_positions() {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started_).count();
        Writer out(ToClient::snapshot);
        out.put(static_cast<std::uint32_t>(ms)).put(static_cast<std::uint8_t>(players_.size()));
        for (const auto& [id, p] : players_) {
            State s = p.state;
            s.flags |= (p.down > 0 ? State::down : 0) | (p.orbit ? State::orbit : 0);
            out.put(static_cast<std::uint8_t>(id)).state(s).put(static_cast<std::uint8_t>(std::clamp(std::ceil(p.health), 0.0f, 100.0f)));
        }
        out.put(static_cast<std::uint8_t>(rovers_.size()));
        for (const auto& [id, r] : rovers_) {
            out.put(static_cast<std::uint8_t>(id)).rover(r.state).put(static_cast<std::uint8_t>(station::is_rocket(id) ? r.docked : r.cargo));
            for (const auto seat : r.seats) out.put(seat);
        }
        out.put(static_cast<std::uint8_t>(aliens_.size()));
        const auto tenths = [](float v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -3200.0f, 3200.0f) * 10)); };
        for (const auto& [id, a] : aliens_) {
            AlienState s;
            s.id = static_cast<std::uint8_t>(id), s.kind = a.kind;
            s.x = tenths(a.x), s.y = tenths(a.y), s.z = tenths(a.z);
            s.yaw = static_cast<std::uint8_t>(static_cast<int>(std::lround(a.yaw / 6.2832f * 256)) & 255);
            s.health = static_cast<std::uint8_t>(std::clamp(a.health / a.most, 0.0f, 1.0f) * 255);
            s.biting = a.biting > 0;
            out.alien(s);
        }
        send_all(out.take(), true);
    }

    AccountsApi& accounts_;
    Store& store_;
    asio::steady_timer timer_;
    std::mt19937 random_;
    const std::vector<TaskKind> kinds_, orbit_kinds_, apart_kinds_;
    std::map<int, Player> players_;
    std::map<int, Rover> rovers_;
    std::map<int, Alien> aliens_;
    std::vector<Task> tasks_;
    std::vector<MoonBuilt> built_;
    std::array<std::uint8_t, station::kThingCount> things_{};
    station::Spot ball_ = station::at(station::kRooms[station::kCourt].middle), ball_speed_{};
    int ball_by_ = 0;   // who touched it last
    float alarm_ = 0;   // seconds left
    std::array<std::uint8_t, cave::kThingCount> cave_{};
    std::set<std::int64_t> hearts_;  // the accounts that have touched it since the tunnels were last at rest
    bool door_open_ = false;
    float cave_empty_ = 0;
    std::string tasks_sent_, parts_sent_;
    // What is going on in the sky, and for how long still.
    outpost::Event event_{};
    Stage stage_{};
    char only_event_ = 0;
    float stage_left_ = 0, next_event_in_ = 6 * 60, next_strike_in_ = 0, event_x_ = 0, event_z_ = 0;
    std::vector<Strike> strikes_;
    std::vector<Lying> finds_;
    int next_find_ = 0;
    std::map<int, Standing> parts_;
    std::int64_t stock_ = 0;
    std::array<std::uint8_t, outpost::kFarCount> far_{};
    float far_empty_ = 0;
    Stage race_{}, match_{};
    std::map<int, Racer> racers_;
    float race_time_ = 0, match_left_ = 0, match_empty_ = 0;  // race_time_: until the start, then since it
    bool contest_ = false;  // more than one of them started
    std::array<std::uint8_t, 2> goals_{};
    std::int64_t total_ = 0;
    int next_task_ = 0, next_alien_ = 0;
    TaskKind last_kind_{}, last_orbit_{}, last_apart_{};
    float alone_ = 0, shift_left_ = kShiftTime, next_alien_in_ = kAlienEvery;
    int shift_done_ = 0, shift_goal_ = 4;
    unsigned ticks_ = 0;
    bool running_ = false;
    const Clock::time_point started_ = Clock::now();
    Clock::time_point last_tick_;
};

Moon::Moon(asio::io_context& io, AccountsApi& accounts, Store& store)
    : accounts_(accounts), store_(store), world_(std::make_shared<World>(io, accounts, store)) {}
Moon::~Moon() = default;

Response Moon::handle(const Request& req) {
    const auto user = accounts_.signed_in_user(req);
    if (req.method() == http::verb::post) {
        if (req["X-Site"] != "1") return api::error(http::status::forbidden, "Missing X-Site header.");
        if (!user) return api::error(http::status::unauthorized, "Sign in first.");
        boost::system::error_code failed;
        const auto body = json::parse(req.body(), failed);
        const auto* fields = failed ? nullptr : body.if_object();
        const auto* name = fields ? fields->if_contains("name") : nullptr;
        const auto* colour = fields ? fields->if_contains("colour") : nullptr;
        if (!name || !name->is_string() || !colour || !colour->is_int64() || colour->as_int64() < 0 || colour->as_int64() >= kColours)
            return api::error(http::status::bad_request, "Expected a name and a colour.");
        const std::string text(name->as_string());
        if (const auto problem = name_problem(text); !problem.empty()) return api::error(http::status::bad_request, problem);
        if (!store_.name_moon_player(user->id, text, static_cast<int>(colour->as_int64())))
            return api::error(http::status::conflict, "Someone else has that callsign. Pick another.");
    } else if (req.method() != http::verb::get) {
        return api::error(http::status::method_not_allowed, "Use GET or POST.");
    }
    json::object out{{"online", world_->online.load()}, {"places", kMaxPlayers}, {"level", world_->level.load()}, {"signedIn", user.has_value()}};
    if (user) {
        const auto player = store_.moon_player(user->id);
        out["player"] = {{"name", player ? player->name : default_name(user->id)},
                         {"colour", player ? player->colour : static_cast<int>(user->id % kColours)},
                         {"score", player ? player->score : 0},
                         {"found", player ? __builtin_popcount(player->found) : 0},
                         {"landmarks", world::kLandmarkCount}};
    }
    return api::reply(http::status::ok, out);
}

int Moon::online() const { return world_->online; }

Response Moon::board(const Request& req) {
    const auto user = accounts_.signed_in_user(req);
    if (!user) return api::error(http::status::unauthorized, "Sign in first.");
    if (req.method() != http::verb::get) return api::error(http::status::method_not_allowed, "Use GET.");
    json::array leaders, achievements;
    const MoonLeader* mine = nullptr;
    const auto all = store_.moon_leaders(10, user->id);
    for (const auto& leader : all) {
        if (leader.user_id == user->id) mine = &leader;
        const auto earned = std::count_if(moon_stats::kAchievements.begin(), moon_stats::kAchievements.end(),
                                          [&](const auto& a) { return moon_stats::count(leader.player, leader.stats, a.stat) >= a.goal; });
        leaders.push_back({{"rank", leader.rank}, {"name", leader.player.name}, {"colour", leader.player.colour}, {"score", leader.player.score},
                           {"tasks", moon_stats::count(leader.player, leader.stats, Stat::tasks)},
                           {"found", __builtin_popcount(leader.player.found)}, {"achievements", static_cast<std::int64_t>(earned)}, {"you", leader.user_id == user->id}});
    }
    for (const auto& a : moon_stats::kAchievements)
        achievements.push_back({{"name", a.name}, {"how", a.how}, {"goal", a.goal},
                                {"count", mine ? std::min(a.goal, moon_stats::count(mine->player, mine->stats, a.stat)) : 0}});
    json::array races;
    for (const auto& r : store_.moon_races(5, user->id)) races.push_back({{"name", r.name}, {"colour", r.colour}, {"ms", r.ms}, {"you", r.user_id == user->id}});
    return api::reply(http::status::ok, {{"leaders", std::move(leaders)}, {"achievements", std::move(achievements)}, {"landmarks", world::kLandmarkCount}, {"races", std::move(races)}});
}

std::variant<Response, SocketEvents> Moon::join(const RequestHeader& req) {
    if (!from_this_site(req)) {
        api::alert("game connection refused: from another site, by " + api::visitor(req));
        return api::error(http::status::forbidden, "Open the game on this site.");
    }
    const auto user = accounts_.signed_in_user(req);
    if (!user) return api::error(http::status::unauthorized, "Sign in first.");
    const auto player = store_.moon_player(user->id);
    if (!player) return api::error(http::status::conflict, "Pick a callsign first.");

    static std::atomic<std::uint64_t> next{1};
    const auto key = next++;
    const auto world = world_;
    const auto later = [world](auto work) {
        asio::post(world->strand, [work = std::move(work)] {
            try {
                work();
            } catch (const std::exception& e) {
                api::alert(std::string("error: ") + e.what());
            }
        });
    };
    SocketEvents events;
    events.opened = [=, user = *user, player = *player, header = req](std::shared_ptr<Socket> socket) {
        later([=] { world->opened(user, player, header, socket, key); });
    };
    events.message = [=](std::string bytes) {
        later([=, bytes = std::move(bytes)] { world->message(key, bytes); });
    };
    events.closed = [=] { later([=] { world->closed(key); }); };
    return events;
}
