#pragma once

#include <cstdint>
#include <filesystem>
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
};

struct MoonBuilt {
    int kind = 0;  // of the task that left it
    std::int64_t x = 0, z = 0;  // centimetres
};
// Someone who plays the Moon game. Other players see the name, never the email.
struct MoonPlayer {
    std::string name;
    int colour = 0;
    std::int64_t score = 0;
    std::uint32_t found = 0;  // one bit per landmark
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
    void set_admin(std::int64_t user_id, bool admin);

    // Also signs the user out everywhere. False if the password was changed since
    // `user` was read.
    bool set_password(const User& user, const std::string& new_hash);

    // False if the password was changed since `user` was read, so that a sign-in with
    // the old password cannot slip in behind a password change.
    bool create_session(const User& user, const std::string& token_hash);
    std::optional<User> user_by_session(const std::string& token_hash);
    void delete_session(const std::string& token_hash);

    std::optional<MoonPlayer> moon_player(std::int64_t user_id);
    // Creates the player if needed. False if someone else has the name, in any case.
    bool name_moon_player(std::int64_t user_id, const std::string& name, int colour);
    void add_moon_score(std::int64_t user_id, int points, std::uint32_t found);
    std::int64_t moon_tasks_done();  // by everyone, ever
    void add_moon_task_done();
    // What the players have put up on the Moon, oldest first. Only the last ones are kept.
    std::vector<MoonBuilt> moon_built();
    void add_moon_built(const MoonBuilt& built);

private:
    void exec(const char* sql);
    void add_column(const std::string& name, const std::string& type);  // to users, unless it is there

    std::mutex mutex_;
    sqlite3* db_ = nullptr;
};
