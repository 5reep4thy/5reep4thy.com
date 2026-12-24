#include "store.h"

#include <sqlite3.h>

#include <ctime>
#include <stdexcept>

namespace {

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) fail();
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    Statement& bind(int index, const std::string& value) {
        if (sqlite3_bind_text(stmt_, index, value.data(), static_cast<int>(value.size()),
                              SQLITE_TRANSIENT) != SQLITE_OK)
            fail();
        return *this;
    }
    Statement& bind(int index, std::int64_t value) {
        if (sqlite3_bind_int64(stmt_, index, value) != SQLITE_OK) fail();
        return *this;
    }
    // True while there is a row to read.
    bool step() {
        const int rc = sqlite3_step(stmt_);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) fail();
        return false;
    }
    std::string text(int column) const {
        const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
        return data ? std::string(data, sqlite3_column_bytes(stmt_, column)) : std::string();
    }
    std::int64_t integer(int column) const { return sqlite3_column_int64(stmt_, column); }

private:
    [[noreturn]] void fail() const {
        throw std::runtime_error(std::string("sqlite: ") + sqlite3_errmsg(db_));
    }
    sqlite3* db_;
    sqlite3_stmt* stmt_ = nullptr;
};

constexpr std::int64_t kSessionIdle = 14 * 24 * 3600;
constexpr std::int64_t kSessionMax = 30 * 24 * 3600;

User read_user(const Statement& q) { return {q.integer(0), q.text(1), q.text(2), q.integer(3), {}, false}; }

}  // namespace

Store::Store(const std::filesystem::path& file) {
    if (sqlite3_open(file.c_str(), &db_) != SQLITE_OK) {
        const std::string message = sqlite3_errmsg(db_);
        sqlite3_close(db_);
        throw std::runtime_error("cannot open " + file.string() + ": " + message);
    }
    sqlite3_busy_timeout(db_, 3000);
    exec("PRAGMA secure_delete = ON");
    exec("PRAGMA foreign_keys = ON");
    exec("CREATE TABLE IF NOT EXISTS users ("
         " id INTEGER PRIMARY KEY AUTOINCREMENT, email TEXT NOT NULL UNIQUE,"
         " password_hash TEXT NOT NULL, created_at INTEGER NOT NULL)");
    exec("CREATE TABLE IF NOT EXISTS sessions ("
         " token_hash TEXT PRIMARY KEY,"
         " user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
         " created_at INTEGER NOT NULL, last_used INTEGER NOT NULL)");
    exec("CREATE INDEX IF NOT EXISTS sessions_user ON sessions(user_id)");
    // Whether the owner chose the current email, rather than the person themselves.
    add_column("email_by_owner", "INTEGER NOT NULL DEFAULT 1");
    add_column("google_id", "TEXT");
    add_column("admin", "INTEGER NOT NULL DEFAULT 0");
    exec("CREATE UNIQUE INDEX IF NOT EXISTS users_google ON users(google_id)");
}

Store::~Store() { sqlite3_close(db_); }

void Store::exec(const char* sql) {
    if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(std::string("sqlite: ") + sqlite3_errmsg(db_));
}

void Store::add_column(const std::string& name, const std::string& type) {
    Statement q(db_, "SELECT 1 FROM pragma_table_info('users') WHERE name = ?");
    if (!q.bind(1, name).step()) exec(("ALTER TABLE users ADD COLUMN " + name + " " + type).c_str());
}

std::optional<User> Store::user_by_google(const std::string& google_id, const std::string& email) {
    std::lock_guard lock(mutex_);
    // Changes nothing if either of the two is already tied to another.
    Statement tie(db_, "UPDATE OR IGNORE users SET google_id = ?"
                       " WHERE email = ? AND email_by_owner = 1 AND google_id IS NULL");
    tie.bind(1, google_id).bind(2, email).step();
    Statement q(db_, "SELECT id, email, password_hash, created_at FROM users WHERE google_id = ?");
    if (!q.bind(1, google_id).step()) return std::nullopt;
    return read_user(q);
}

std::optional<User> Store::user_by_email(const std::string& email) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT id, email, password_hash, created_at FROM users WHERE email = ?");
    if (!q.bind(1, email).step()) return std::nullopt;
    return read_user(q);
}

std::vector<User> Store::users() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT id, email, password_hash, created_at, CASE WHEN google_id IS NOT NULL THEN 'linked'"
                     " WHEN email_by_owner THEN 'allowed' ELSE 'no' END, admin FROM users ORDER BY id");
    std::vector<User> out;
    while (q.step()) {
        out.push_back(read_user(q));
        out.back().google = q.text(4);
        out.back().admin = q.integer(5) != 0;
    }
    return out;
}

std::int64_t Store::user_count() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT COUNT(*) FROM users");
    q.step();
    return q.integer(0);
}

bool Store::create_user(const std::string& email, const std::string& password_hash, bool by_owner) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "INSERT INTO users (email, password_hash, created_at, email_by_owner) VALUES (?, ?, ?, ?)"
                     " ON CONFLICT(email) DO NOTHING");
    q.bind(1, email).bind(2, password_hash).bind(3, std::int64_t{std::time(nullptr)}).bind(4, std::int64_t{by_owner}).step();
    return sqlite3_changes(db_) == 1;
}

bool Store::set_password(const User& user, const std::string& new_hash) {
    std::lock_guard lock(mutex_);
    exec("BEGIN IMMEDIATE");
    try {
        Statement update(db_, "UPDATE users SET password_hash = ? WHERE id = ? AND password_hash = ?");
        update.bind(1, new_hash).bind(2, user.id).bind(3, user.password_hash).step();
        const bool changed = sqlite3_changes(db_) == 1;
        if (changed) {
            Statement end(db_, "DELETE FROM sessions WHERE user_id = ?");
            end.bind(1, user.id).step();
        }
        exec("COMMIT");
        return changed;
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

bool Store::set_email(std::int64_t user_id, const std::string& email) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE OR IGNORE users SET email_by_owner = email_by_owner AND email = ?1, email = ?1 WHERE id = ?2");
    q.bind(1, email).bind(2, user_id).step();
    return sqlite3_changes(db_) == 1;
}

void Store::delete_user(std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM users WHERE id = ?");
    q.bind(1, user_id).step();
}

bool Store::is_admin(std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT 1 FROM users WHERE id = ? AND admin = 1");
    return q.bind(1, user_id).step();
}

void Store::set_admin(std::int64_t user_id, bool admin) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE users SET admin = ? WHERE id = ?");
    q.bind(1, std::int64_t{admin}).bind(2, user_id).step();
}

bool Store::create_session(const User& user, const std::string& token_hash) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement expired(db_, "DELETE FROM sessions WHERE last_used < ? OR created_at < ?");
    expired.bind(1, now - kSessionIdle).bind(2, now - kSessionMax).step();
    Statement q(db_, "INSERT INTO sessions SELECT ?, id, ?, ? FROM users WHERE id = ? AND password_hash = ?");
    q.bind(1, token_hash).bind(2, now).bind(3, now).bind(4, user.id).bind(5, user.password_hash).step();
    return sqlite3_changes(db_) == 1;
}

std::optional<User> Store::user_by_session(const std::string& token_hash) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT u.id, u.email, u.password_hash, u.created_at, s.last_used"
                     " FROM sessions s JOIN users u ON u.id = s.user_id"
                     " WHERE s.token_hash = ? AND s.last_used >= ? AND s.created_at >= ?");
    q.bind(1, token_hash).bind(2, now - kSessionIdle).bind(3, now - kSessionMax);
    if (!q.step()) return std::nullopt;
    auto user = read_user(q);
    if (now - q.integer(4) > 3600) {  // not on every request, to spare the disk
        Statement touch(db_, "UPDATE sessions SET last_used = ? WHERE token_hash = ?");
        touch.bind(1, now).bind(2, token_hash).step();
    }
    return user;
}

void Store::delete_session(const std::string& token_hash) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM sessions WHERE token_hash = ?");
    q.bind(1, token_hash).step();
}
