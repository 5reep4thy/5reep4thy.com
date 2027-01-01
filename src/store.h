#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

struct User {
    std::int64_t id = 0;
    std::string email;          // lower case; the username
    std::string password_hash;
    std::int64_t created_at = 0;
    std::string google;  // "linked", "allowed" or "no"; only filled in by users()
    bool admin = false;  // only filled in by users()
    std::int64_t devices = 0, last_seen = 0;  // sign-ins that still work; only filled in by users()
};

// One sign-in, on one browser.
struct Device {
    std::string id;    // names it without letting anyone use it
    std::string name;  // such as "Chrome on Mac"
    std::int64_t created_at = 0, last_used = 0;
};

// A link that shows one file to anyone who has it.
struct Share {
    std::string id;    // names it without letting anyone use it
    std::string path;  // in the shared folder
    std::string mark;  // of the file as it was then: a different one in its place is not shared
    std::int64_t user_id = 0, created_at = 0, expires_at = 0;
};
// A link that lets one person make an account.
struct Invite {
    std::string id;
    std::string note;  // whom it is for
    std::int64_t created_at = 0, expires_at = 0;
};
enum class Accepted { yes, expired, taken };

struct MoonBuilt {
    int kind = 0;  // of the task that left it
    std::int64_t x = 0, z = 0;  // centimetres
};
// Something a player built there, in the same units. `user_id` is 0 if their account is gone.
struct MoonPart {
    std::int64_t id = 0;
    int kind = 0;
    std::int64_t x = 0, z = 0;
    int facing = 0;
    std::int64_t user_id = 0;
};
struct MoonRace {
    std::int64_t user_id = 0;
    std::string name;
    int colour = 0;
    std::int64_t ms = 0;
};

// Someone who plays the Moon game. Other players see the name, never the email.
struct MoonPlayer {
    std::string name;
    int colour = 0;
    std::int64_t score = 0;
    std::uint32_t found = 0;  // one bit per landmark
};
// Someone's place among the players, and what they have done: see Stat in moon_stats.h.
struct MoonLeader {
    std::int64_t user_id = 0, rank = 0;
    MoonPlayer player;
    std::map<int, std::int64_t> stats;
};

// Thread-safe SQLite storage for accounts and sign-in sessions. Passwords are only
// ever stored as salted scrypt hashes, and session tokens as SHA-256 hashes.
class Store {
public:
    explicit Store(const std::filesystem::path& file);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    std::optional<User> user_by_email(const std::string& email);
    std::vector<User> users();
    // The account tied to this Google account. The first time, ties it to the account with
    // this email, but only if the owner of the site added that email.
    std::optional<User> user_by_google(const std::string& google_id, const std::string& email);
    std::int64_t user_count();

    bool create_user(const std::string& email, const std::string& password_hash, bool by_owner);  // false if taken
    bool set_email(std::int64_t user_id, const std::string& email);                // false if taken
    void delete_user(std::int64_t user_id);
    bool is_admin(std::int64_t user_id);
    // Whether this is still the email the owner of the site gave the account. People can change
    // theirs to any other without proving it is theirs, so only such an email says who someone is.
    bool has_owners_email(std::int64_t user_id);
    void set_admin(std::int64_t user_id, bool admin);

    // Also signs the user out everywhere. False if the password was changed since
    // `user` was read.
    bool set_password(const User& user, const std::string& new_hash);

    // False if the password was changed since `user` was read, so that a sign-in with
    // the old password cannot slip in behind a password change.
    bool create_session(const User& user, const std::string& token_hash, const std::string& device);
    std::optional<User> user_by_session(const std::string& token_hash);
    void delete_session(const std::string& token_hash);
    static std::string device_id(const std::string& token_hash) { return token_hash.substr(0, 16); }
    std::vector<Device> devices(std::int64_t user_id);  // last used first
    bool delete_device(std::int64_t user_id, const std::string& id);  // false if there is no such device
    // Signs the user out everywhere, but for the device with this id if there is one.
    std::int64_t delete_devices(std::int64_t user_id, const std::string& but = {});

    // Links. As with sessions, only the hashes of their tokens are kept.
    bool add_share(const std::string& token_hash, const Share& share);  // false if there are too many
    std::optional<Share> share(const std::string& token_hash);
    std::vector<Share> shares();  // those that still work, newest first
    bool delete_share(const std::string& id);
    void move_shares(const std::string& from, const std::string& to);  // of a file, or of everything in a folder
    void delete_shares(const std::string& path);                       // the same

    void add_invite(const std::string& token_hash, const std::string& note, std::int64_t expires_at);
    bool has_invite(const std::string& token_hash);
    std::vector<Invite> invites();
    bool delete_invite(const std::string& id);
    // Uses up the invite and creates the account, or does neither. With a Google account, the email
    // is one that Google checked, so it counts as if the owner of the site had added it.
    Accepted accept_invite(const std::string& token_hash, const std::string& email, const std::string& password_hash, const std::string& google_id);

    std::optional<MoonPlayer> moon_player(std::int64_t user_id);
    // Creates the player if needed. False if someone else has the name, in any case.
    bool name_moon_player(std::int64_t user_id, const std::string& name, int colour);
    void add_moon_score(std::int64_t user_id, int points, std::uint32_t found);
    std::map<int, std::int64_t> moon_stats(std::int64_t user_id);
    void add_moon_stat(std::int64_t user_id, int stat, std::int64_t much);
    // The highest scores, and this user wherever they stand. Equal scores share a place.
    std::vector<MoonLeader> moon_leaders(int most, std::int64_t user_id);
    std::int64_t moon_tasks_done();  // by everyone, ever
    void add_moon_task_done();
    // What the players have put up on the Moon, oldest first. Only the last ones are kept.
    std::vector<MoonBuilt> moon_built();
    void add_moon_built(const MoonBuilt& built);
    // What players build themselves, and the stock they pay from: every point anyone gets goes there too.
    std::vector<MoonPart> moon_parts();
    std::int64_t add_moon_part(const MoonPart& part);  // its id
    void remove_moon_part(std::int64_t id);
    std::int64_t moon_stock();
    void add_moon_stock(std::int64_t much);
    // Their best time. True if this is better than before.
    bool add_moon_race(std::int64_t user_id, std::int64_t ms);
    std::vector<MoonRace> moon_races(int most, std::int64_t user_id);  // the fastest, and this player's own

private:
    void exec(const char* sql);
    void add_column(const std::string& table, const std::string& name, const std::string& type);  // unless it is there

    std::mutex mutex_;
    sqlite3* db_ = nullptr;
};
