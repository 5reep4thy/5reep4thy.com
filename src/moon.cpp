#include "moon.h"

#include "api.h"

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
using Clock = std::chrono::steady_clock;

namespace {

constexpr auto kTick = 66ms;
constexpr float kFastest = 45, kFastestRocket = 170;  // m/s, with room to spare over a rover downhill
constexpr std::size_t kSkipWhenWaiting = 16 * 1024;  // someone this far behind gets no more positions for now
constexpr int kTasks = 3;                     // open at the same time, and one more at the station
constexpr int kTaskPoints = 10, kSamplePoints = 2, kFindPoints = 5;
constexpr int kRevivePoints = 5, kShiftPoints = 20;
constexpr float kRepairTime = 28, kAlignTime = 8, kDrillTime = 40, kPressTime = 0.5f, kGrabTime = 0.8f, kSwitchTime = 1.2f;  // seconds
constexpr float kShiftTime = 15 * 60;
constexpr float kAlienEvery = 5 * 60;         // a stray one, in the whole world
constexpr std::size_t kMostAliens = 40;
constexpr float kAlienHome = 78;              // aliens keep this far from the base
constexpr float kHealthTime = 7;              // unhurt for this many seconds, people recover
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
std::vector<TaskKind> kinds(bool orbit) {
    std::vector<TaskKind> all, some;
    const char* only = std::getenv("SITE_MOON_TASKS");
    for (int k = 1; k <= kKinds; ++k) {
        const auto kind = static_cast<TaskKind>(k);
        if (in_orbit(kind) != orbit) continue;
        all.push_back(kind);
        if (only && std::strchr(only, 'a' + k - 1)) some.push_back(kind);
    }
    return some.empty() ? all : some;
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
          kinds_(kinds(false)), orbit_kinds_(kinds(true)), built_(store.moon_built()) {
        total_ = store_.moon_tasks_done();
        level = progress(total_).level;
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
        p.header = header;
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
                if (!in.ok() || !std::isfinite(x) || !std::isfinite(z) || now - p.pinged < 700ms) return;
                p.pinged = now;
                return send_all(Writer(ToClient::ping).put(static_cast<std::uint8_t>(id)).put(x).put(z).take());
            }
            case ToServer::shoot: return shoot(id, p, in, now);
            case ToServer::sos:
                if (now - p.called < 8s) return;
                p.called = p.moved = now;
                return send_all(Writer(ToClient::sos).put(static_cast<std::uint8_t>(id)).take());
            case ToServer::home:
                if (now - p.went_home < 2s) return;
                p.went_home = now;
                return go_home(id);
            case ToServer::undock: {
                const auto r = rovers_.find(p.rover);
                if (r == rovers_.end() || !r->second.docked || r->second.seats[0] != id) return;
                r->second.docked = 0;
                r->second.undocked = r->second.used = now;
                r->second.state.z += 2.5f;
                p.heard = now;
                send_event(Event::undocked, id, 0);
                return send_positions();
            }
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
        int rover = 0;       // or a rocket; 0 is on foot
        int messages = 0;
        float chats = 5;     // how many more can be sent right now
        float shots = 14;    // the same
        float health = 100, down = 0, revived = 0;  // down: seconds left to be helped, or 0 if up
        int carries_task = 0, carries_item = 0;
        Clock::time_point heard, moved, checked, second, pinged, chatted, placed, joined, hurt, called, went_home, shot;
    };
    struct Rover {
        RoverState state;
        std::array<std::uint8_t, kSeats> seats{};  // the first drives
        int cargo = 0;                             // a task
        int docked = 0;                            // rockets: a port, from 1
        Clock::time_point used = Clock::now(), undocked;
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

    int find(std::uint64_t key) const {
        for (const auto& [id, p] : players_)
            if (p.key == key) return id;
        return 0;
    }
    float random(float from, float to) { return std::uniform_real_distribution<float>(from, to)(random_); }

    static bool flying(const Rover& r) {
        return !r.docked && r.state.y - world::height(r.state.x, r.state.z) > station::kTail + 3;
    }
    static station::Spot spot(const State& s) { return {s.x, s.y, s.z}; }
    // Whether aliens can get at them.
    bool exposed(const Player& p) const {
        if (p.down > 0 || station::is_rocket(p.rover)) return false;
        return p.orbit || std::hypot(p.state.x, p.state.z) > kSafe;
    }

    // ---- sending ----
    static void send(Player& p, std::string message) { p.socket->send(std::make_shared<const std::string>(std::move(message))); }
    void send_all(std::string message, bool can_skip = false) {
        const auto shared = std::make_shared<const std::string>(std::move(message));
        for (auto& [id, p] : players_)
            if (!can_skip || p.socket->waiting() < kSkipWhenWaiting) p.socket->send(shared);
    }
    void send_event(Event event, int player, int which) {
        send_all(Writer(ToClient::event).put(event).put(static_cast<std::uint8_t>(player)).put(static_cast<std::uint8_t>(which)).take());
    }
    void send_crew() {
        Writer out(ToClient::crew);
        out.put(static_cast<std::uint8_t>(players_.size()));
        for (const auto& [id, p] : players_)
            out.put(static_cast<std::uint8_t>(id)).put(static_cast<std::uint8_t>(p.profile.colour))
               .put(static_cast<std::uint32_t>(p.profile.score)).text(p.profile.name);
        send_all(out.take());
    }
    static void send_place(Player& p) {
        send(p, Writer(ToClient::place).put(p.state.x).put(p.state.y).put(p.state.z).put(static_cast<std::uint8_t>(p.orbit)).take());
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
        players_.erase(id);
        for (auto& task : tasks_) task.crew.erase(id);  // the number is free for the next person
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
    }

    void go_home(int id) {
        step_out(id, true);
        Player& p = players_[id];
        drop(p);
        p.orbit = false;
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
        const auto too_far = [&](float x, float z, float from_x, float from_z, float fastest) {
            return std::hypot(x, z) > world::kRadius + 60 || distance(x, z, from_x, from_z) > fastest * seconds + 6;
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
                const bool finite = std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.z);
                if (!finite || (rocket && std::abs(r.y - rover.state.y) > kFastestRocket * seconds + 6) || too_far(r.x, r.z, rover.state.x, rover.state.z, rocket ? kFastestRocket : kFastest) || too_high(r.x, r.y, r.z, rocket ? 2400 : 160)) return;
                if (distance(r.x, r.z, rover.state.x, rover.state.z) > 0.02f || std::abs(r.y - rover.state.y) > 0.02f) p.moved = now;
                rover.state = r;
                rover.used = now;
                if (rocket) dock(id, rover, now);
                // Passengers come along, whether or not their browser has anything to say.
                for (const int seat : rover.seats)
                    if (seat) players_[seat].state.x = r.x, players_[seat].state.y = r.y, players_[seat].state.z = r.z;
            }
            s.x = rover.state.x, s.y = rover.state.y, s.z = rover.state.z;
        } else if (p.orbit) {
            if (station::distance(spot(s), station::kMiddle) > station::kRange + 15 || station::distance(spot(s), spot(p.state)) > 25 * seconds + 6) return back();
        } else if (too_far(s.x, s.z, p.state.x, p.state.z, kFastest) || too_high(s.x, s.y, s.z, 160)) {
            return back();
        }
        if (distance(s.x, s.z, p.state.x, p.state.z) > 0.02f || s.yaw != p.state.yaw || (s.flags & State::working)) p.moved = now;
        s.flags &= p.down > 0 ? State::grounded : State::down - 1;
        p.state = s;
        if (p.orbit || station::is_rocket(p.rover)) return;
        for (int i = 0; i < world::kLandmarkCount; ++i) {
            const auto& mark = world::kLandmarks[i];
            if ((p.profile.found >> i & 1) || distance(s.x, s.z, mark.x, mark.z) > kFindDistance) continue;
            score(id, kFindPoints, 1u << i);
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
        send_all(Writer(ToClient::chat).put(static_cast<std::uint8_t>(id)).text(clean).take());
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
        if (p.rover || p.down > 0 || it == rovers_.end()) return;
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
        p.heard = r.used = Clock::now();
        send_positions();
    }
    // Nobody gets out of a rocket in flight, unless `anyhow`.
    void step_out(int id, bool anyhow = false) {
        Player& p = players_[id];
        const auto it = rovers_.find(p.rover);
        if (it == rovers_.end()) return;
        Rover& r = it->second;
        const bool rocket = station::is_rocket(p.rover);
        if (rocket && flying(r) && !anyhow) return;
        const bool drove = r.seats[0] == id;
        std::replace(r.seats.begin(), r.seats.end(), static_cast<std::uint8_t>(id), std::uint8_t{0});
        p.rover = 0;
        if (drove) {
            r.state.speed = 0, r.state.steer = 0;
            const float ground = world::height(r.state.x, r.state.z) + 0.6f;
            if (!rocket && r.state.y - ground > 0.6f) r.state.y = ground;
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
            return;
        }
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
            if (!p.orbit && !station::is_rocket(p.rover) && p.down <= 0 && now - p.joined > 40s && now - p.moved < kAway && std::hypot(p.state.x, p.state.z) > 130) outside.push_back(&p);
        if (outside.empty()) return;  // it comes once someone is
        const State& near = outside[static_cast<std::size_t>(random(0, static_cast<float>(outside.size()) - 0.001f))]->state;
        add_near(random(0, 1) < 0.14f ? AlienKind::brute : AlienKind::stalker, near.x, near.z, 65, 105);
        next_alien_in_ = kAlienEvery;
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
                if (p.orbit != space && !(p.rover && !space)) continue;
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
        for (const int who : a.hit_by)
            if (players_.contains(who) && breed(kind).points) score(who, breed(kind).points);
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
        if (p.orbit != (a.kind == AlienKind::mite)) return false;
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
                const bool sheltered = p.orbit ? station::distance(spot(p.state), station::kMiddle) < station::kHubSize : std::hypot(p.state.x, p.state.z) < kSafe;
                if (sheltered || std::chrono::duration<float>(now - p.hurt).count() > kHealthTime) p.health = std::min(100.0f, p.health + seconds * (sheltered ? 15 : 5));
                continue;
            }
            int helper = 0;
            for (const auto& [other_id, other] : players_)
                if (other_id != id && !other.rover && other.down <= 0 && (other.state.flags & State::working) && other.state.task == kReviving && other.state.item == id &&
                    station::distance(spot(other.state), spot(p.state)) < kReach + 1.5f)
                    helper = other_id;
            if (helper) {  // the clock stands still meanwhile
                p.revived += seconds;
                if (p.revived < kReviveTime) continue;
                p.down = 0, p.health = 50, p.hurt = p.moved = now;
                score(helper, kRevivePoints);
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
            return up == orbit && now - p.second.moved < kAway; }));
    }
    bool level_ground(float x, float z) const {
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
        while (static_cast<int>(tasks_.size()) < kTasks + 1) {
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
                const auto n = static_cast<float>(fixing.size());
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
                    if (!p.orbit && distance(p.state.x, p.state.z, t.x, t.z) < 45) t.crew.insert(id);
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
                    const auto at = station::at({75 * std::cos(angle), random(-25, 35), 75 * std::sin(angle)});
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
                if (p.rover || p.orbit || p.down > 0 || distance(p.state.x, p.state.z, item.x, item.z) > kPadRadius) continue;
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
                if (p.orbit || p.rover || distance(p.state.x, p.state.z, t.x, t.z) > kReach + 1) continue;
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
                    if (!p.orbit && distance(p.state.x, p.state.z, t.x, t.z) < kReach + 1) t.crew.insert(id);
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
                send_event(Event::sample, who, t.id);
            }
        }
        t.progress = static_cast<float>(done) / static_cast<float>(t.items.size());
        return done == static_cast<int>(t.items.size());
    }

    void finish(const Task& t) {
        store_.add_moon_task_done();
        ++total_;
        last_kind_ = in_orbit(t.kind) ? last_kind_ : t.kind;
        for (auto& [id, p] : players_)
            if (p.carries_task == t.id) p.carries_task = p.carries_item = 0;
        for (const int id : t.crew) score(id, kTaskPoints);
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
            for (const auto& [id, p] : players_) score(id, kShiftPoints);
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
    const std::vector<TaskKind> kinds_, orbit_kinds_;
    std::map<int, Player> players_;
    std::map<int, Rover> rovers_;
    std::map<int, Alien> aliens_;
    std::vector<Task> tasks_;
    std::vector<MoonBuilt> built_;
    std::string tasks_sent_;
    std::int64_t total_ = 0;
    int next_task_ = 0, next_alien_ = 0;
    TaskKind last_kind_{}, last_orbit_{};
    float shift_left_ = kShiftTime, next_alien_in_ = kAlienEvery;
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
