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
    std::int64_t user_count();

    bool create_user(const std::string& email, const std::string& password_hash);  // false if taken
    bool set_email(std::int64_t user_id, const std::string& email);                // false if taken
    void delete_user(std::int64_t user_id);

    // Also signs the user out everywhere. False if the password was changed since
    // `user` was read.
    bool set_password(const User& user, const std::string& new_hash);

    // False if the password was changed since `user` was read, so that a sign-in with
    // the old password cannot slip in behind a password change.
    bool create_session(const User& user, const std::string& token_hash);
    std::optional<User> user_by_session(const std::string& token_hash);
    void delete_session(const std::string& token_hash);

private:
    void exec(const char* sql);

    std::mutex mutex_;
    sqlite3* db_ = nullptr;
};
