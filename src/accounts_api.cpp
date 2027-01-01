#include "accounts_api.h"

#include "accounts.h"
#include "api.h"
#include "crypto.h"

#include <algorithm>
#include <initializer_list>
#include <stdexcept>
#include <utility>

namespace http = boost::beast::http;
namespace json = boost::json;
using namespace std::chrono_literals;
using api::alert;
using api::error;
using api::log;
using api::reply;

namespace {

constexpr int kFreeFailures = 5;         // wrong passwords for one email before lockouts begin
constexpr int kFailuresPerMinute = 60;   // over all emails
constexpr int kSignupsPerHour = 20;
constexpr std::int64_t kMaxUsers = 10'000;
constexpr std::string_view kCookie = "site_session";
constexpr std::string_view kInviteCookie = "site_invite";  // while someone with an invite is at Google
constexpr std::string_view kWrongCurrent = "That is not your current password.";

struct BadRequest : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Response busy() {
    return error(http::status::service_unavailable, "The server is busy. Try again in a moment.");
}

json::object parse_body(const Request& req) {
    boost::system::error_code ec;
    auto value = json::parse(req.body(), ec);
    if (ec || !value.is_object()) throw BadRequest("Expected a JSON object.");
    return std::move(value.as_object());
}

std::string text_field(const json::object& body, std::string_view name) {
    const auto* value = body.if_contains(name);
    if (!value || !value->is_string()) throw BadRequest("Missing field: " + std::string(name));
    return std::string(value->as_string());
}

std::string email_field(const json::object& body) {
    auto email = accounts::normalize_email(text_field(body, "email"));
    if (!email) throw BadRequest("Enter a valid email address.");
    return *email;
}

std::string new_password_field(const json::object& body, std::string_view name, const std::string& email) {
    auto password = text_field(body, name);
    if (const auto problem = accounts::password_problem(password, email); !problem.empty())
        throw BadRequest(problem);
    return password;
}

std::string cookie_header(const RequestHeader& req, const std::string& token) {
    std::string cookie = std::string(kCookie) + "=" + token + "; Path=/api; HttpOnly; SameSite=Lax";
    cookie += token.empty() ? "; Max-Age=0" : "; Max-Age=2592000";
    // Browsers drop Secure cookies on plain HTTP; Safari does even on localhost.
    if (!is_local_request(req)) cookie += "; Secure";
    return cookie;
}

// Only for the way to Google and back. Lax, so that it comes along when Google sends the browser back.
std::string invite_cookie(const RequestHeader& req, const std::string& token) {
    return std::string(kInviteCookie) + '=' + token + "; Path=/api/google; HttpOnly; SameSite=Lax; Max-Age=" + (token.empty() ? "0" : "600") +
           (is_local_request(req) ? "" : "; Secure");
}

// What to call a browser, from its user agent. Only words from here, never the visitor's own text.
std::string device_name(std::string_view agent) {
    const auto pick = [&](std::initializer_list<std::pair<std::string_view, const char*>> names) -> std::string {
        for (const auto& [mark, name] : names)
            if (agent.find(mark) != std::string_view::npos) return name;
        return {};
    };
    // In this order, as most of them claim to be some of those after them.
    const auto browser = pick({{"Edg", "Edge"}, {"OPR/", "Opera"}, {"SamsungBrowser/", "Samsung Internet"}, {"Firefox/", "Firefox"},
                               {"FxiOS/", "Firefox"}, {"CriOS/", "Chrome"}, {"Chrome/", "Chrome"}, {"Safari/", "Safari"}});
    const auto system = pick({{"iPhone", "iPhone"}, {"iPad", "iPad"}, {"Android", "Android"}, {"Windows", "Windows"},
                              {"CrOS", "ChromeOS"}, {"Mac OS X", "Mac"}, {"Linux", "Linux"}});
    if (browser.empty()) return system;
    return system.empty() ? browser : browser + " on " + system;
}

struct Release {
    std::counting_semaphore<2>& semaphore;
    ~Release() { semaphore.release(); }
};

}  // namespace

long GuessLimiter::begin(const std::string& email) {
    const auto now = Clock::now();
    const auto seconds_until = [&](Clock::time_point when) {
        return std::max<long>(0, static_cast<long>(std::chrono::ceil<std::chrono::seconds>(when - now).count()));
    };
    std::lock_guard lock(mutex_);
    if (now - minute_ >= 1min) {
        minute_ = now;
        failures_this_minute_ = 0;
        limit_logged_ = false;
        std::erase_if(entries_, [&](const auto& e) { return now - e.second.last > 1h; });
    }
    if (failures_this_minute_ >= kFailuresPerMinute) {
        const long wait = std::max(1L, seconds_until(minute_ + 1min));
        if (!std::exchange(limit_logged_, true))
            alert("too many wrong passwords overall: all sign-ins paused for " + std::to_string(wait) + " s");
        return wait;
    }

    auto& entry = entries_[email];
    if (const long wait = seconds_until(entry.locked_until)) return wait;
    ++failures_this_minute_;
    entry.last = now;
    if (++entry.failures >= kFreeFailures)  // 30 s, 60 s, 2 min ... capped at 16 min
        entry.locked_until = now + std::chrono::seconds(30L << std::min(entry.failures - kFreeFailures, 5));
    return 0;
}

void GuessLimiter::succeeded(const std::string& email) {
    std::lock_guard lock(mutex_);
    entries_.erase(email);
    if (failures_this_minute_ > 0) --failures_this_minute_;
}

long GuessLimiter::pause(const std::string& email) {
    std::lock_guard lock(mutex_);
    const auto entry = entries_.find(email);
    if (entry == entries_.end()) return 0;
    const auto left = std::chrono::ceil<std::chrono::seconds>(entry->second.locked_until - Clock::now());
    return std::max<long>(0, static_cast<long>(left.count()));
}

AccountsApi::AccountsApi(Store& store, bool signup_open, bool passwords, std::optional<GoogleSignIn::Settings> google, std::string root, std::string origin)
    : store_(store), signup_open_(signup_open && passwords), passwords_(passwords), root_(std::move(root)), origin_(std::move(origin)),
      decoy_hash_(crypto::hash_password(crypto::random_hex(16))) {
    if (google) google_.emplace(std::move(*google));
}

Response AccountsApi::handle(const Request& req, std::string_view path) {
    try {
        if (req.method() == http::verb::get && path == "session") return session(req);
        if (req.method() == http::verb::get && path == "devices") {
            const auto user = signed_in_user(req);
            return user ? devices(req, *user) : error(http::status::unauthorized, "Sign in first.");
        }
        if (req.method() == http::verb::get && google_ && google_->available(req)) {
            if (path == "google") return google_->start(req);
            if (path == "google/callback") return finish_google(req);
        }
        if (req.method() != http::verb::post) return error(http::status::not_found, "No such endpoint.");

        // Other sites cannot send a custom header here without a CORS preflight, which is
        // never granted. Together with the SameSite cookie this stops cross-site requests.
        if (req["X-Site"] != "1") return error(http::status::forbidden, "Missing X-Site header.");

        if (path == "invite" || path.starts_with("invite/")) return invite(req, path.substr(6));

        if (!passwords_ && (path == "signup" || path == "login" || path == "password" || path == "email" ||
                            path == "delete-account")) {
            alert("password request refused: " + std::string(path) + " while passwords are off, from " + api::visitor(req));
            return error(http::status::forbidden, "Passwords are turned off on this site. Use Google to sign in.");
        }

        if (path == "signup") return signup(req);
        if (path == "login") return login(req);
        if (path == "logout") return logout(req);

        const auto user = signed_in_user(req);
        if (!user) return error(http::status::unauthorized, "Sign in first.");
        if (path == "devices") return end_devices(req, *user);
        if (path == "password") return change_password(req, *user);
        if (path == "email") return change_email(req, *user);
        if (path == "delete-account") return delete_account(req, *user);
    } catch (const BadRequest& e) {
        return error(http::status::bad_request, e.what());
    }
    return error(http::status::not_found, "No such endpoint.");
}

Response AccountsApi::session(const Request& req) {
    if (const auto user = signed_in_user(req))
        return reply(http::status::ok,
                     {{"signedIn", true}, {"email", user->email}, {"createdAt", user->created_at},
                      {"google", google_ && google_->available(req)}, {"passwords", passwords_},
                      {"root", is_root(*user)}});
    return reply(http::status::ok, {{"signedIn", false}, {"signupOpen", signup_open_},
                                    {"google", google_ && google_->available(req)}, {"passwords", passwords_}});
}

Response AccountsApi::signup(const Request& req) {
    if (!signup_open_) return error(http::status::forbidden, "New accounts are closed on this site.");
    const auto body = parse_body(req);
    const auto email = email_field(body);
    const auto password = new_password_field(body, "password", email);

    const auto taken = [] {
        return error(http::status::conflict, "That email already has an account. Sign in instead.");
    };
    if (!hashing_.try_acquire()) return busy();
    Release release{hashing_};
    {
        std::lock_guard lock(signup_mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (now - signup_hour_ >= 1h) {
            signup_hour_ = now;
            signups_this_hour_ = 0;
        }
        // Attempts count too, or this would be a fast way to test which emails have accounts.
        if (++signups_this_hour_ > kSignupsPerHour || store_.user_count() >= kMaxUsers)
            return error(http::status::too_many_requests, "Too many new accounts right now. Try again later.");
    }
    if (store_.user_by_email(email) || email == root_) return taken();  // only the owner can add the root admin
    if (!store_.create_user(email, crypto::hash_password(password), false)) return taken();
    const auto user = store_.user_by_email(email);
    if (!user) return busy();
    alert("account created: " + email + " from " + api::visitor(req));
    return start_session(req, *user, reply(http::status::created, {{"email", email}}));
}

Response AccountsApi::login(const Request& req) {
    const auto body = parse_body(req);
    const auto email = email_field(body);
    const auto user = store_.user_by_email(email);
    return with_password(req, "sign-in", user, email, text_field(body, "password"), "Wrong email or password.", [&] {
        auto res = start_session(req, *user, reply(http::status::ok, {{"email", email}}));
        if (res.result() == http::status::ok) log("signed in: " + email);
        return res;
    });
}

Response AccountsApi::finish_google(const Request& req) {
    auto [identity, problem] = google_->finish(req);
    auto user = identity ? store_.user_by_google(identity->id, identity->email) : std::nullopt;
    const bool invited = !api::cookie(req, kInviteCookie).empty();
    if (identity && !user && invited) user = accept_with_google(req, *identity, problem);
    if (identity && !user && problem.empty()) {
        problem = "not-added";
        alert("Google sign-in refused: " + identity->email + " (not added, or tied to another Google account) from " +
              api::visitor(req));
    }
    auto res = api::redirect(user ? "/account/" : "/account/?google=" + problem);
    if (user) {
        res = start_session(req, *user, std::move(res));
        if (res.result() == http::status::found) log("signed in with Google: " + user->email);
    }
    res.insert(http::field::set_cookie, google_->forget_cookie(req));
    if (invited) res.insert(http::field::set_cookie, invite_cookie(req, ""));
    return res;
}

// An invite works once. The page has its token from the part of the link after the #, which
// browsers send to nobody.
//   {"token"}  says whether it still works
//   /google {"token"}  the same, and keeps it for when the visitor comes back from Google
//   /accept {"token", "email", "password"}  makes the account and signs in
Response AccountsApi::invite(const Request& req, std::string_view path) {
    const auto body = parse_body(req);
    const auto token = text_field(body, "token");
    const auto hash = crypto::sha256_hex(token);
    const auto gone = [] { return error(http::status::not_found, "This invite does not work. It may have expired or been used already. Ask for a new one."); };
    if (token.size() != 32 || !store_.has_invite(hash)) return gone();
    if (path.empty()) return reply(http::status::ok, {{"passwords", passwords_}, {"google", google_ && google_->available(req)}});
    if (path == "/google" && google_ && google_->available(req)) {
        auto res = reply(http::status::ok, {{"ok", true}});
        res.set(http::field::set_cookie, invite_cookie(req, token));
        return res;
    }
    if (path != "/accept") return error(http::status::not_found, "No such endpoint.");
    if (!passwords_) return error(http::status::forbidden, "Passwords are turned off on this site. Use Google to join.");
    const auto email = email_field(body);
    const auto password = new_password_field(body, "password", email);
    if (!hashing_.try_acquire()) return busy();
    Release release{hashing_};
    const auto taken = [] { return error(http::status::conflict, "That email already has an account. Sign in instead."); };
    if (email == root_) return taken();  // only the owner can add the root admin
    const auto result = store_.accept_invite(hash, email, crypto::hash_password(password), {});
    if (result != Accepted::yes) return result == Accepted::taken ? taken() : gone();
    const auto user = store_.user_by_email(email);
    if (!user) return busy();
    alert("account created with an invite: " + email + " from " + api::visitor(req));
    return start_session(req, *user, reply(http::status::created, {{"email", email}}));
}

std::optional<User> AccountsApi::accept_with_google(const Request& req, const GoogleSignIn::Identity& identity, std::string& problem) {
    if (!hashing_.try_acquire()) {
        problem = "failed";
        return std::nullopt;
    }
    Release release{hashing_};
    // Nobody knows this password. The admin page can give them one.
    const auto result = identity.email == root_ ? Accepted::taken
        : store_.accept_invite(crypto::sha256_hex(api::cookie(req, kInviteCookie)), identity.email, crypto::hash_password(crypto::random_hex(32)), identity.id);
    if (result == Accepted::yes) {
        alert("account created with an invite and Google: " + identity.email + " from " + api::visitor(req));
        return store_.user_by_google(identity.id, identity.email);
    }
    problem = result == Accepted::taken ? "taken" : "invite";
    alert("invite refused: " + identity.email + (result == Accepted::taken ? " already has an account" : " came with one that expired or was used") + ", from " + api::visitor(req));
    return std::nullopt;
}

Response AccountsApi::logout(const Request& req) {
    store_.delete_session(crypto::sha256_hex(api::cookie(req, kCookie)));
    auto res = reply(http::status::ok, {{"ok", true}});
    res.set(http::field::set_cookie, cookie_header(req, ""));
    return res;
}

Response AccountsApi::change_password(const Request& req, const User& user) {
    const auto body = parse_body(req);
    const auto password = new_password_field(body, "newPassword", user.email);
    return with_password(req, "password change", user, user.email, text_field(body, "password"), kWrongCurrent, [&] {
        User updated = user;
        updated.password_hash = crypto::hash_password(password);
        if (!store_.set_password(user, updated.password_hash))
            return error(http::status::conflict, "Your password was just changed elsewhere. Sign in again.");
        alert("password changed: " + user.email + " from " + api::visitor(req));
        return start_session(req, updated, reply(http::status::ok, {{"ok", true}}));
    });
}

Response AccountsApi::change_email(const Request& req, const User& user) {
    const auto body = parse_body(req);
    const auto email = email_field(body);
    return with_password(req, "email change", user, user.email, text_field(body, "password"), kWrongCurrent, [&] {
        if (is_root(user))
            return error(http::status::forbidden, "The root admin's email is part of the server's settings, so it cannot be changed here.");
        if (email == root_ || !store_.set_email(user.id, email))
            return error(http::status::conflict, "That email already has an account.");
        alert("email changed: " + user.email + " is now " + email + " from " + api::visitor(req));
        return reply(http::status::ok, {{"email", email}});
    });
}

Response AccountsApi::delete_account(const Request& req, const User& user) {
    const auto password = text_field(parse_body(req), "password");
    return with_password(req, "account deletion", user, user.email, password, kWrongCurrent, [&] {
        if (is_root(user)) return error(http::status::forbidden, "The root admin's account can only be deleted on the server itself.");
        store_.delete_user(user.id);
        alert("account deleted: " + user.email + " from " + api::visitor(req));
        auto res = reply(http::status::ok, {{"ok", true}});
        res.set(http::field::set_cookie, cookie_header(req, ""));
        return res;
    });
}

Response AccountsApi::devices(const Request& req, const User& user) {
    const auto current = Store::device_id(crypto::sha256_hex(api::cookie(req, kCookie)));
    json::array list;
    for (const auto& device : store_.devices(user.id))
        list.push_back({{"id", device.id}, {"name", device.name.empty() ? "Unknown device" : device.name},
                        {"createdAt", device.created_at}, {"lastUsed", device.last_used}, {"current", device.id == current}});
    return reply(http::status::ok, {{"devices", std::move(list)}});
}

// {"id": one of them} or {"others": true}
Response AccountsApi::end_devices(const Request& req, const User& user) {
    const auto body = parse_body(req);
    const auto current = Store::device_id(crypto::sha256_hex(api::cookie(req, kCookie)));
    if (const auto* others = body.if_contains("others"); others && others->is_bool() && others->get_bool()) {
        const auto ended = store_.delete_devices(user.id, current);
        log("signed out on " + std::to_string(ended) + " other devices: " + user.email + " from " + api::visitor(req));
        return devices(req, user);
    }
    const auto id = text_field(body, "id");
    if (id == current) return error(http::status::bad_request, "Use Sign out for the device you are on.");
    if (!store_.delete_device(user.id, id)) return error(http::status::not_found, "That device is already signed out.");
    log("signed out on another device: " + user.email + " from " + api::visitor(req));
    return devices(req, user);
}

bool AccountsApi::is_root(const User& user) {
    return !root_.empty() && user.email == root_ && store_.has_owners_email(user.id);
}

std::optional<User> AccountsApi::signed_in_user(const RequestHeader& req) {
    const auto token = api::cookie(req, kCookie);
    return token.empty() ? std::nullopt : store_.user_by_session(crypto::sha256_hex(token));
}

Response AccountsApi::start_session(const Request& req, const User& user, Response res) {
    const auto token = crypto::random_hex(32);
    if (!store_.create_session(user, crypto::sha256_hex(token), device_name(req[http::field::user_agent])))
        return error(http::status::conflict, "Your password was just changed elsewhere. Sign in again.");
    res.set(http::field::set_cookie, cookie_header(req, token));
    return res;
}

Response AccountsApi::with_password(const Request& req, std::string_view action, const std::optional<User>& user,
                                    const std::string& email, const std::string& password,
                                    std::string_view if_wrong,
                                    const std::function<Response()>& then) {
    if (password.size() > 1024) throw BadRequest("That password is too long.");
    if (!hashing_.try_acquire()) return busy();
    Release release{hashing_};
    if (const long wait = guesses_.begin(email)) {
        auto res = error(http::status::too_many_requests,
                         "Too many wrong passwords. Try again in " + std::to_string(wait) + " seconds.");
        res.set(http::field::retry_after, std::to_string(wait));
        return res;
    }
    const bool correct = crypto::verify_password(password, user ? user->password_hash : decoy_hash_);
    if (!user || !correct) {
        auto line = std::string(action) + " failed: " + email + (user ? " (wrong password)" : " (no such account)");
        line += " from " + api::visitor(req);
        if (const long pause = guesses_.pause(email)) line += ", paused for " + std::to_string(pause) + " s";
        alert(line);
        return error(http::status::forbidden, if_wrong);
    }
    guesses_.succeeded(email);
    return then();
}
