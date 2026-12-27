#include "photos_api.h"

#include "api.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <fstream>
#include <string_view>
#include <utility>

namespace http = boost::beast::http;
namespace json = boost::json;
using api::error;

namespace {

bool switched_on(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::string word;
    return in >> word && word == "on";
}

// Asks Immich itself: its port is already open while it is still starting.
bool answers(std::uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct Close {
        int fd;
        ~Close() { close(fd); }
    } closing{fd};
    const timeval limit{1, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) return false;
    constexpr std::string_view ask = "GET /api/server/ping HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    if (send(fd, ask.data(), ask.size(), flags) != static_cast<ssize_t>(ask.size())) return false;
    char status[12];  // "HTTP/1.1 200"
    std::size_t got = 0;
    while (got < sizeof status) {
        const auto n = recv(fd, status + got, sizeof status - got, 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return std::string_view(status, sizeof status) == "HTTP/1.1 200";
}

}  // namespace

PhotosApi::PhotosApi(AccountsApi& accounts, Store& store, std::optional<Settings> settings)
    : accounts_(accounts), store_(store), settings_(std::move(settings)) {}

Response PhotosApi::state() const {
    return api::reply(http::status::ok, {{"on", switched_on(settings_->switch_file)},
                                         {"running", answers(settings_->port)},
                                         {"url", settings_->url}});
}

Response PhotosApi::handle(const Request& req) {
    const bool changing = req.method() == http::verb::post;
    if (!settings_ || (!changing && req.method() != http::verb::get))
        return error(http::status::not_found, "No such endpoint.");
    if (changing && req["X-Site"] != "1") return error(http::status::forbidden, "Missing X-Site header.");
    const auto user = accounts_.signed_in_user(req);
    if (!user) return error(http::status::unauthorized, "Sign in first.");
    if (!store_.is_admin(user->id)) {
        if (changing) api::alert("photo server switch refused: " + user->email + " is not an admin, from " + api::visitor(req));
        return error(http::status::forbidden, "Only an admin can do that.");
    }
    if (!changing) return state();

    boost::system::error_code not_json;
    const auto body = json::parse(req.body(), not_json);
    const auto* on = !not_json && body.is_object() ? body.get_object().if_contains("on") : nullptr;
    if (!on || !on->is_bool()) return error(http::status::bad_request, "Expected {\"on\": true} or {\"on\": false}.");
    std::ofstream out(settings_->switch_file, std::ios::trunc);
    out << (on->get_bool() ? "on\n" : "off\n");
    out.close();
    if (!out) return error(http::status::internal_server_error, "The switch could not be saved.");
    api::log(std::string("photo server switched ") + (on->get_bool() ? "on" : "off") + " by " + user->email);
    return state();
}
