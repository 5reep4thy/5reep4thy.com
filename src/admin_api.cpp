#include "admin_api.h"

#include "accounts.h"
#include "api.h"
#include "crypto.h"

#include <algorithm>
#include <ctime>
#include <utility>

namespace http = boost::beast::http;
namespace json = boost::json;
using api::alert;
using api::error;
using api::reply;

namespace {

// Easy to read out and type: five groups of four, about 80 bits.
std::string new_password() {
    const auto letters = crypto::random_hex(10);
    std::string out;
    for (std::size_t i = 0; i < letters.size(); i += 4) out += (i ? "-" : "") + letters.substr(i, 4);
    return out;
}

}  // namespace

AdminApi::AdminApi(AccountsApi& accounts, Store& store, std::filesystem::path files, std::function<int()> players)
    : accounts_(accounts), store_(store), files_(std::move(files)), players_(std::move(players)) {}

Response AdminApi::handle(const Request& req, std::string_view path) {
    const bool changing = req.method() == http::verb::post;
    if (changing && req["X-Site"] != "1") return error(http::status::forbidden, "Missing X-Site header.");
    const auto user = accounts_.signed_in_user(req);
    if (!user) return error(http::status::unauthorized, "Sign in first.");
    if (!accounts_.is_root(*user)) {
        if (changing) alert("admin change refused: " + user->email + " is not the root admin, from " + api::visitor(req));
        return error(http::status::forbidden, "Only the root admin can use this page.");
    }
    if (changing) return change(req, path, *user);
    if (req.method() == http::verb::get && path == "overview") return overview();
    return error(http::status::not_found, "No such endpoint.");
}

Response AdminApi::overview() {
    json::array people, lines, invites;
    for (const auto& invite : store_.invites())
        invites.push_back({{"id", invite.id}, {"note", invite.note}, {"createdAt", invite.created_at}, {"expiresAt", invite.expires_at}});
    for (const auto& user : store_.users()) {
        const auto player = store_.moon_player(user.id);
        people.push_back({{"id", user.id}, {"email", user.email}, {"createdAt", user.created_at}, {"google", user.google},
                          {"root", accounts_.is_root(user)}, {"admin", user.admin}, {"devices", user.devices}, {"lastSeen", user.last_seen},
                          {"callsign", player ? json::value(player->name) : json::value(nullptr)}});
    }
    const auto recent = api::recent();
    for (auto line = recent.rbegin(); line != recent.rend(); ++line)
        lines.push_back({{"time", static_cast<std::int64_t>(line->time)}, {"alert", line->alert}, {"text", line->text}});
    std::error_code failed;
    const auto disk = std::filesystem::space(files_, failed);
    const auto up = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started_).count();
    return reply(http::status::ok, {{"people", std::move(people)}, {"invites", std::move(invites)}, {"events", std::move(lines)},
                                    {"server", {{"seconds", static_cast<std::int64_t>(up)}, {"players", players_()},
                                                {"diskFree", failed ? 0 : static_cast<std::int64_t>(disk.available)},
                                                {"diskSize", failed ? 0 : static_cast<std::int64_t>(disk.capacity)},
                                                {"signupOpen", accounts_.signup_open()}, {"passwords", accounts_.passwords()},
                                                {"google", accounts_.google()}}}});
}

Response AdminApi::change(const Request& req, std::string_view path, const User& root) {
    boost::system::error_code failed;
    const auto body = json::parse(req.body(), failed);
    const auto* fields = failed ? nullptr : body.if_object();
    if (!fields) return error(http::status::bad_request, "Expected a JSON object.");
    const auto field = [&](std::string_view name) { return fields->if_contains(name); };
    const auto by = " by " + root.email + " from " + api::visitor(req);

    if (path == "add") {
        const auto* text = field("email");
        const auto email = text && text->is_string() ? accounts::normalize_email(std::string_view(text->get_string())) : std::nullopt;
        if (!email) return error(http::status::bad_request, "Enter a valid email address.");
        const auto password = new_password();
        if (store_.user_by_email(*email) || !store_.create_user(*email, crypto::hash_password(password), true))
            return error(http::status::conflict, "That email already has an account.");
        alert("account added: " + *email + by);
        return reply(http::status::created, {{"email", *email}, {"password", password}});
    }

    if (path == "invite") {
        const auto *note = field("note"), *days = field("days");
        if (!note || !note->is_string() || !days || !days->is_int64()) return error(http::status::bad_request, "Missing field: note or days");
        const std::string whom(note->get_string());
        if (whom.size() > 100) return error(http::status::bad_request, "That note is too long.");
        if (days->get_int64() < 1 || days->get_int64() > 30) return error(http::status::bad_request, "An invite can last 1 to 30 days.");
        const auto token = crypto::random_hex(16);
        const std::int64_t until = std::time(nullptr) + days->get_int64() * 24 * 3600;
        store_.add_invite(crypto::sha256_hex(token), whom, until);
        alert("invite made" + (whom.empty() ? "" : " for " + json::serialize(json::value(whom))) + by);
        return reply(http::status::created, {{"token", token}, {"origin", accounts_.origin()}, {"expiresAt", until}});
    }
    if (path == "invite-end") {
        const auto* id = field("id");
        if (!id || !id->is_string()) return error(http::status::bad_request, "Missing field: id");
        if (!store_.delete_invite(std::string(id->get_string()))) return error(http::status::not_found, "That invite was used or has ended.");
        alert("invite ended" + by);
        return reply(http::status::ok, {{"ok", true}});
    }

    const auto* id = field("id");
    if (!id || !id->is_int64()) return error(http::status::bad_request, "Missing field: id");
    const auto users = store_.users();
    const auto found = std::find_if(users.begin(), users.end(), [&](const User& user) { return user.id == id->get_int64(); });
    if (found == users.end()) return error(http::status::not_found, "That account no longer exists.");
    const User& user = *found;
    const auto done = [] { return reply(http::status::ok, {{"ok", true}}); };
    if (path == "sign-out") {
        store_.delete_devices(user.id);
        alert("signed out everywhere: " + user.email + by);
        return done();
    }
    if (user.id == root.id) return error(http::status::bad_request, "Your own account is looked after on the account page and on the server itself.");
    if (path == "password") {
        const auto password = new_password();
        if (!store_.set_password(user, crypto::hash_password(password)))
            return error(http::status::conflict, "The password was changed by someone else just now. Try again.");
        alert("password reset: " + user.email + by);
        return reply(http::status::ok, {{"email", user.email}, {"password", password}});
    }
    if (path == "admin") {
        const auto* on = field("on");
        if (!on || !on->is_bool()) return error(http::status::bad_request, "Missing field: on");
        store_.set_admin(user.id, on->get_bool());
        alert((on->get_bool() ? "made an admin: " : "no longer an admin: ") + user.email + by);
        return done();
    }
    if (path == "delete") {
        const auto* email = field("email");  // what the page showed, in case it is out of date
        if (!email || !email->is_string() || std::string_view(email->get_string()) != user.email)
            return error(http::status::conflict, "The account's email has changed. Reload the page.");
        store_.delete_user(user.id);
        alert("account deleted: " + user.email + by);
        return done();
    }
    return error(http::status::not_found, "No such endpoint.");
}
