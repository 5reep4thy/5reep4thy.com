#include "switch.h"

#include "api.h"

#include <fstream>
#include <utility>

namespace http = boost::beast::http;
namespace json = boost::json;
using api::error;

Switch::Switch(AccountsApi& accounts, std::filesystem::path file, std::string name)
    : accounts_(accounts), file_(std::move(file)), name_(std::move(name)) {}

bool Switch::on() const {
    std::ifstream in(file_);
    std::string word;
    return in >> word && word == "on";
}

Response Switch::handle(const Request& req, const std::function<Response()>& state, const std::function<void(bool)>& changed) {
    const bool changing = req.method() == http::verb::post;
    if (!changing && req.method() != http::verb::get) return error(http::status::not_found, "No such endpoint.");
    if (changing && req["X-Site"] != "1") return error(http::status::forbidden, "Missing X-Site header.");
    const auto user = accounts_.signed_in_user(req);
    if (!user) return error(http::status::unauthorized, "Sign in first.");
    if (!accounts_.is_admin(*user)) {
        if (changing) api::alert(name_ + " switch refused: " + user->email + " is not an admin, from " + api::visitor(req));
        return error(http::status::forbidden, "Only an admin can do that.");
    }
    if (!changing) return state();

    boost::system::error_code not_json;
    const auto body = json::parse(req.body(), not_json);
    const auto* wanted = !not_json && body.is_object() ? body.get_object().if_contains("on") : nullptr;
    if (!wanted || !wanted->is_bool()) return error(http::status::bad_request, "Expected {\"on\": true} or {\"on\": false}.");
    const bool on = wanted->get_bool();
    {
        std::lock_guard lock(changing_);  // so that two changes at once cannot leave the file saying something else
        std::ofstream out(file_, std::ios::trunc);
        out << (on ? "on\n" : "off\n");
        out.close();
        if (!out) return error(http::status::internal_server_error, "The switch could not be saved.");
        if (changed) changed(on);
    }
    api::log(name_ + " switched " + (on ? "on" : "off") + " by " + user->email);
    return state();
}
