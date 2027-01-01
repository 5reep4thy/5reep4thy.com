#pragma once

#include "google.h"
#include "server.h"
#include "store.h"

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <string_view>
#include <unordered_map>

// Slows down password guessing. Every attempt counts as a failure until it succeeds,
// so parallel guesses cannot get past the limits.
class GuessLimiter {
public:
    // Seconds to wait before this email may be tried, or 0 to go ahead.
    long begin(const std::string& email);
    void succeeded(const std::string& email);
    // Seconds this email is paused for after a wrong password, or 0.
    long pause(const std::string& email);

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        int failures = 0;
        Clock::time_point locked_until{}, last{};
    };
    std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
    Clock::time_point minute_{};  // start of the current one-minute window, over all emails
    int failures_this_minute_ = 0;
    bool limit_logged_ = false;
};

// The JSON API under /api/.
class AccountsApi {
public:
    // Without settings for Google there is no "Continue with Google". Without passwords it is
    // the only way in, and everything that asks for a password is refused.
    // `root` is the email of the one root admin, or empty for none.
    // `origin` is the site's public address, for links, or empty if it is not known.
    AccountsApi(Store& store, bool signup_open, bool passwords, std::optional<GoogleSignIn::Settings> google, std::string root, std::string origin);

    Response handle(const Request& req, std::string_view path);
    std::optional<User> signed_in_user(const RequestHeader& req);
    // The root admin runs the admin page. The account counts only while it has the email the owner
    // of the site gave it: anyone can change their own email to any other.
    bool is_root(const User& user);
    bool is_admin(const User& user) { return is_root(user) || store_.is_admin(user.id); }
    bool passwords() const { return passwords_; }
    bool signup_open() const { return signup_open_; }
    bool google() const { return google_.has_value(); }
    const std::string& origin() const { return origin_; }

private:
    Response session(const Request& req);
    Response signup(const Request& req);
    Response login(const Request& req);
    Response logout(const Request& req);
    Response finish_google(const Request& req);
    Response invite(const Request& req, std::string_view path);
    std::optional<User> accept_with_google(const Request& req, const GoogleSignIn::Identity& identity, std::string& problem);
    Response devices(const Request& req, const User& user);
    Response end_devices(const Request& req, const User& user);
    Response change_password(const Request& req, const User& user);
    Response change_email(const Request& req, const User& user);
    Response delete_account(const Request& req, const User& user);

    Response start_session(const Request& req, const User& user, Response res);
    // Runs `then` if the password is right; otherwise logs that `action` failed and
    // answers with `if_wrong`.
    Response with_password(const Request& req, std::string_view action, const std::optional<User>& user,
                           const std::string& email, const std::string& password, std::string_view if_wrong,
                           const std::function<Response()>& then);

    Store& store_;
    const bool signup_open_;
    const bool passwords_;
    const std::string root_;
    const std::string origin_;
    const std::string decoy_hash_;  // checked for unknown emails, so both take equally long
    std::optional<GoogleSignIn> google_;
    GuessLimiter guesses_;
    std::counting_semaphore<2> hashing_{2};  // each hash takes 64 MiB

    std::mutex signup_mutex_;
    std::chrono::steady_clock::time_point signup_hour_{};
    int signups_this_hour_ = 0;
};
