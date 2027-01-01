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
constexpr std::int64_t kMostShares = 1000;

User read_user(const Statement& q) { return {q.integer(0), q.text(1), q.text(2), q.integer(3), {}, false, 0, 0}; }

std::map<int, std::int64_t> read_moon_stats(sqlite3* db, std::int64_t user_id) {
    Statement q(db, "SELECT stat, value FROM moon_stats WHERE user_id = ?");
    q.bind(1, user_id);
    std::map<int, std::int64_t> out;
    while (q.step()) out[static_cast<int>(q.integer(0))] = q.integer(1);
    return out;
}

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
    add_column("users", "email_by_owner", "INTEGER NOT NULL DEFAULT 1");
    add_column("users", "google_id", "TEXT");
    add_column("users", "admin", "INTEGER NOT NULL DEFAULT 0");
    add_column("sessions", "device", "TEXT NOT NULL DEFAULT ''");
    exec("CREATE UNIQUE INDEX IF NOT EXISTS users_google ON users(google_id)");
    exec("CREATE TABLE IF NOT EXISTS shares ("
         " token_hash TEXT PRIMARY KEY, path TEXT NOT NULL, mark TEXT NOT NULL,"
         " user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
         " created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL)");
    exec("CREATE TABLE IF NOT EXISTS invites ("
         " token_hash TEXT PRIMARY KEY, note TEXT NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL)");
    exec("CREATE TABLE IF NOT EXISTS moon_players ("
         " user_id INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,"
         " name TEXT NOT NULL UNIQUE COLLATE NOCASE, colour INTEGER NOT NULL,"
         " score INTEGER NOT NULL DEFAULT 0, found INTEGER NOT NULL DEFAULT 0)");
    exec("CREATE TABLE IF NOT EXISTS moon_stats ("
         " user_id INTEGER NOT NULL REFERENCES moon_players(user_id) ON DELETE CASCADE,"
         " stat INTEGER NOT NULL, value INTEGER NOT NULL, PRIMARY KEY (user_id, stat)) WITHOUT ROWID");
    exec("CREATE INDEX IF NOT EXISTS moon_players_score ON moon_players(score)");
    exec("CREATE TABLE IF NOT EXISTS moon_world (id INTEGER PRIMARY KEY CHECK (id = 1), tasks_done INTEGER NOT NULL)");
    exec("INSERT OR IGNORE INTO moon_world (id, tasks_done) VALUES (1, 0)");
    exec("CREATE TABLE IF NOT EXISTS moon_built (id INTEGER PRIMARY KEY, kind INTEGER NOT NULL, x INTEGER NOT NULL, z INTEGER NOT NULL)");
    add_column("moon_world", "stock", "INTEGER NOT NULL DEFAULT 60");
    exec("CREATE TABLE IF NOT EXISTS moon_parts ("
         " id INTEGER PRIMARY KEY, kind INTEGER NOT NULL, x INTEGER NOT NULL, z INTEGER NOT NULL, facing INTEGER NOT NULL,"
         " user_id INTEGER REFERENCES users(id) ON DELETE SET NULL)");
    exec("CREATE TABLE IF NOT EXISTS moon_races ("
         " user_id INTEGER PRIMARY KEY REFERENCES moon_players(user_id) ON DELETE CASCADE, ms INTEGER NOT NULL)");
}

Store::~Store() { sqlite3_close(db_); }

void Store::exec(const char* sql) {
    if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(std::string("sqlite: ") + sqlite3_errmsg(db_));
}

void Store::add_column(const std::string& table, const std::string& name, const std::string& type) {
    Statement q(db_, "SELECT 1 FROM pragma_table_info(?) WHERE name = ?");
    if (!q.bind(1, table).bind(2, name).step()) exec(("ALTER TABLE " + table + " ADD COLUMN " + name + " " + type).c_str());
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
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT u.id, u.email, u.password_hash, u.created_at, CASE WHEN u.google_id IS NOT NULL THEN 'linked'"
                     " WHEN u.email_by_owner THEN 'allowed' ELSE 'no' END, u.admin, COUNT(s.user_id), COALESCE(MAX(s.last_used), 0)"
                     " FROM users u LEFT JOIN sessions s ON s.user_id = u.id AND s.last_used >= ? AND s.created_at >= ?"
                     " GROUP BY u.id ORDER BY u.id");
    q.bind(1, now - kSessionIdle).bind(2, now - kSessionMax);
    std::vector<User> out;
    while (q.step()) {
        out.push_back(read_user(q));
        out.back().google = q.text(4);
        out.back().admin = q.integer(5) != 0;
        out.back().devices = q.integer(6);
        out.back().last_seen = q.integer(7);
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

bool Store::has_owners_email(std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT 1 FROM users WHERE id = ? AND email_by_owner = 1");
    return q.bind(1, user_id).step();
}

void Store::set_admin(std::int64_t user_id, bool admin) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE users SET admin = ? WHERE id = ?");
    q.bind(1, std::int64_t{admin}).bind(2, user_id).step();
}

bool Store::create_session(const User& user, const std::string& token_hash, const std::string& device) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement expired(db_, "DELETE FROM sessions WHERE last_used < ? OR created_at < ?");
    expired.bind(1, now - kSessionIdle).bind(2, now - kSessionMax).step();
    Statement q(db_, "INSERT INTO sessions (token_hash, user_id, created_at, last_used, device)"
                     " SELECT ?, id, ?, ?, ? FROM users WHERE id = ? AND password_hash = ?");
    q.bind(1, token_hash).bind(2, now).bind(3, now).bind(4, device).bind(5, user.id).bind(6, user.password_hash).step();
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

std::vector<Device> Store::devices(std::int64_t user_id) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT token_hash, device, created_at, last_used FROM sessions"
                     " WHERE user_id = ? AND last_used >= ? AND created_at >= ? ORDER BY last_used DESC, created_at DESC");
    q.bind(1, user_id).bind(2, now - kSessionIdle).bind(3, now - kSessionMax);
    std::vector<Device> out;
    while (q.step()) out.push_back({device_id(q.text(0)), q.text(1), q.integer(2), q.integer(3)});
    return out;
}

bool Store::delete_device(std::int64_t user_id, const std::string& id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM sessions WHERE user_id = ? AND substr(token_hash, 1, 16) = ?");
    q.bind(1, user_id).bind(2, id).step();
    return sqlite3_changes(db_) > 0;
}

std::int64_t Store::delete_devices(std::int64_t user_id, const std::string& but) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM sessions WHERE user_id = ? AND substr(token_hash, 1, 16) <> ?");
    q.bind(1, user_id).bind(2, but).step();
    return sqlite3_changes(db_);
}

bool Store::add_share(const std::string& token_hash, const Share& share) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement expired(db_, "DELETE FROM shares WHERE expires_at <= ?");
    expired.bind(1, now).step();
    Statement q(db_, "INSERT INTO shares SELECT ?, ?, ?, ?, ?, ? WHERE (SELECT COUNT(*) FROM shares) < ?");
    q.bind(1, token_hash).bind(2, share.path).bind(3, share.mark).bind(4, share.user_id).bind(5, now).bind(6, share.expires_at).bind(7, kMostShares).step();
    return sqlite3_changes(db_) == 1;
}

std::optional<Share> Store::share(const std::string& token_hash) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT substr(token_hash, 1, 16), path, mark, user_id, created_at, expires_at FROM shares WHERE token_hash = ? AND expires_at > ?");
    if (!q.bind(1, token_hash).bind(2, std::int64_t{std::time(nullptr)}).step()) return std::nullopt;
    return Share{q.text(0), q.text(1), q.text(2), q.integer(3), q.integer(4), q.integer(5)};
}

std::vector<Share> Store::shares() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT substr(token_hash, 1, 16), path, mark, user_id, created_at, expires_at FROM shares WHERE expires_at > ? ORDER BY created_at DESC, rowid DESC");
    q.bind(1, std::int64_t{std::time(nullptr)});
    std::vector<Share> out;
    while (q.step()) out.push_back({q.text(0), q.text(1), q.text(2), q.integer(3), q.integer(4), q.integer(5)});
    return out;
}

bool Store::delete_share(const std::string& id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM shares WHERE substr(token_hash, 1, 16) = ?");
    q.bind(1, id).step();
    return sqlite3_changes(db_) > 0;
}

void Store::move_shares(const std::string& from, const std::string& to) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE shares SET path = ?2 || substr(path, length(?1) + 1) WHERE path = ?1 OR substr(path, 1, length(?1) + 1) = ?1 || '/'");
    q.bind(1, from).bind(2, to).step();
}

void Store::delete_shares(const std::string& path) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM shares WHERE path = ?1 OR substr(path, 1, length(?1) + 1) = ?1 || '/'");
    q.bind(1, path).step();
}

void Store::add_invite(const std::string& token_hash, const std::string& note, std::int64_t expires_at) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    Statement expired(db_, "DELETE FROM invites WHERE expires_at <= ?");
    expired.bind(1, now).step();
    Statement q(db_, "INSERT INTO invites VALUES (?, ?, ?, ?)");
    q.bind(1, token_hash).bind(2, note).bind(3, now).bind(4, expires_at).step();
}

bool Store::has_invite(const std::string& token_hash) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT 1 FROM invites WHERE token_hash = ? AND expires_at > ?");
    return q.bind(1, token_hash).bind(2, std::int64_t{std::time(nullptr)}).step();
}

std::vector<Invite> Store::invites() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT substr(token_hash, 1, 16), note, created_at, expires_at FROM invites WHERE expires_at > ? ORDER BY created_at DESC, rowid DESC");
    q.bind(1, std::int64_t{std::time(nullptr)});
    std::vector<Invite> out;
    while (q.step()) out.push_back({q.text(0), q.text(1), q.integer(2), q.integer(3)});
    return out;
}

bool Store::delete_invite(const std::string& id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM invites WHERE substr(token_hash, 1, 16) = ?");
    q.bind(1, id).step();
    return sqlite3_changes(db_) > 0;
}

Accepted Store::accept_invite(const std::string& token_hash, const std::string& email, const std::string& password_hash, const std::string& google_id) {
    const std::int64_t now = std::time(nullptr);
    std::lock_guard lock(mutex_);
    exec("BEGIN IMMEDIATE");
    try {
        auto result = Accepted::expired;
        {
            Statement use(db_, "DELETE FROM invites WHERE token_hash = ? AND expires_at > ?");
            use.bind(1, token_hash).bind(2, now).step();
            if (sqlite3_changes(db_) == 1) {
                Statement q(db_, "INSERT OR IGNORE INTO users (email, password_hash, created_at, email_by_owner, google_id) VALUES (?, ?, ?, ?, NULLIF(?, ''))");
                q.bind(1, email).bind(2, password_hash).bind(3, now).bind(4, std::int64_t{!google_id.empty()}).bind(5, google_id).step();
                result = sqlite3_changes(db_) == 1 ? Accepted::yes : Accepted::taken;
            }
        }
        exec(result == Accepted::yes ? "COMMIT" : "ROLLBACK");
        return result;
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

std::optional<MoonPlayer> Store::moon_player(std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT name, colour, score, found FROM moon_players WHERE user_id = ?");
    if (!q.bind(1, user_id).step()) return std::nullopt;
    return MoonPlayer{q.text(0), static_cast<int>(q.integer(1)), q.integer(2), static_cast<std::uint32_t>(q.integer(3))};
}

bool Store::name_moon_player(std::int64_t user_id, const std::string& name, int colour) {
    std::lock_guard lock(mutex_);
    Statement taken(db_, "SELECT 1 FROM moon_players WHERE name = ? AND user_id <> ?");
    if (taken.bind(1, name).bind(2, user_id).step()) return false;
    Statement q(db_, "INSERT INTO moon_players (user_id, name, colour) VALUES (?1, ?2, ?3)"
                     " ON CONFLICT(user_id) DO UPDATE SET name = ?2, colour = ?3");
    q.bind(1, user_id).bind(2, name).bind(3, std::int64_t{colour}).step();
    return true;
}

void Store::add_moon_score(std::int64_t user_id, int points, std::uint32_t found) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE moon_players SET score = score + ?, found = found | ? WHERE user_id = ?");
    q.bind(1, std::int64_t{points}).bind(2, std::int64_t{found}).bind(3, user_id).step();
}

std::map<int, std::int64_t> Store::moon_stats(std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    return read_moon_stats(db_, user_id);
}

void Store::add_moon_stat(std::int64_t user_id, int stat, std::int64_t much) {
    std::lock_guard lock(mutex_);
    // Nothing if the account was deleted while they played.
    Statement q(db_, "INSERT INTO moon_stats SELECT user_id, ?2, ?3 FROM moon_players WHERE user_id = ?1"
                     " ON CONFLICT(user_id, stat) DO UPDATE SET value = value + ?3");
    q.bind(1, user_id).bind(2, std::int64_t{stat}).bind(3, much).step();
}

std::vector<MoonLeader> Store::moon_leaders(int most, std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    std::vector<MoonLeader> out;
    Statement q(db_, "SELECT * FROM (SELECT user_id, name, colour, score, found, RANK() OVER (ORDER BY score DESC) AS place,"
                     " ROW_NUMBER() OVER (ORDER BY score DESC, user_id) AS line FROM moon_players WHERE score > 0 OR user_id = ?1)"
                     " WHERE line <= ?2 OR user_id = ?1 ORDER BY line");
    q.bind(1, user_id).bind(2, std::int64_t{most});
    while (q.step()) {
        MoonLeader leader;
        leader.user_id = q.integer(0), leader.rank = q.integer(5);
        leader.player = {q.text(1), static_cast<int>(q.integer(2)), q.integer(3), static_cast<std::uint32_t>(q.integer(4))};
        out.push_back(std::move(leader));
    }
    for (auto& leader : out) leader.stats = read_moon_stats(db_, leader.user_id);
    return out;
}

std::int64_t Store::moon_tasks_done() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT tasks_done FROM moon_world");
    return q.step() ? q.integer(0) : 0;
}

void Store::add_moon_task_done() {
    std::lock_guard lock(mutex_);
    exec("UPDATE moon_world SET tasks_done = tasks_done + 1");
}

std::vector<MoonBuilt> Store::moon_built() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT kind, x, z FROM moon_built ORDER BY id");
    std::vector<MoonBuilt> out;
    while (q.step()) out.push_back({static_cast<int>(q.integer(0)), q.integer(1), q.integer(2)});
    return out;
}

std::vector<MoonPart> Store::moon_parts() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT id, kind, x, z, facing, user_id FROM moon_parts ORDER BY id");
    std::vector<MoonPart> out;
    while (q.step()) out.push_back({q.integer(0), static_cast<int>(q.integer(1)), q.integer(2), q.integer(3), static_cast<int>(q.integer(4)), q.integer(5)});
    return out;
}

std::int64_t Store::add_moon_part(const MoonPart& part) {
    std::lock_guard lock(mutex_);
    // Nobody's, if the account was deleted while they played.
    Statement q(db_, "INSERT INTO moon_parts (kind, x, z, facing, user_id) VALUES (?, ?, ?, ?, (SELECT id FROM users WHERE id = ?))");
    q.bind(1, std::int64_t{part.kind}).bind(2, part.x).bind(3, part.z).bind(4, std::int64_t{part.facing}).bind(5, part.user_id).step();
    return sqlite3_last_insert_rowid(db_);
}

void Store::remove_moon_part(std::int64_t id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "DELETE FROM moon_parts WHERE id = ?");
    q.bind(1, id).step();
}

std::int64_t Store::moon_stock() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT stock FROM moon_world");
    return q.step() ? q.integer(0) : 0;
}

void Store::add_moon_stock(std::int64_t much) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "UPDATE moon_world SET stock = MAX(0, stock + ?)");
    q.bind(1, much).step();
}

bool Store::add_moon_race(std::int64_t user_id, std::int64_t ms) {
    std::lock_guard lock(mutex_);
    Statement before(db_, "SELECT ms FROM moon_races WHERE user_id = ?");
    if (before.bind(1, user_id).step() && before.integer(0) <= ms) return false;
    Statement q(db_, "INSERT INTO moon_races SELECT user_id, ?2 FROM moon_players WHERE user_id = ?1 ON CONFLICT(user_id) DO UPDATE SET ms = ?2");
    q.bind(1, user_id).bind(2, ms).step();
    return true;
}

std::vector<MoonRace> Store::moon_races(int most, std::int64_t user_id) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT user_id, name, colour, ms FROM (SELECT *, ROW_NUMBER() OVER (ORDER BY ms, user_id) AS line FROM moon_races JOIN moon_players USING (user_id))"
                     " WHERE line <= ?1 OR user_id = ?2 ORDER BY line");
    q.bind(1, std::int64_t{most}).bind(2, user_id);
    std::vector<MoonRace> out;
    while (q.step()) out.push_back({q.integer(0), q.text(1), static_cast<int>(q.integer(2)), q.integer(3)});
    return out;
}

void Store::add_moon_built(const MoonBuilt& built) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "INSERT INTO moon_built (kind, x, z) VALUES (?, ?, ?)");
    q.bind(1, std::int64_t{built.kind}).bind(2, built.x).bind(3, built.z).step();
    exec("DELETE FROM moon_built WHERE id <= (SELECT MAX(id) FROM moon_built) - 40");
}
