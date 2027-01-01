#pragma once

#include "server.h"

#include <boost/json.hpp>

#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What the parts of the JSON API have in common.
namespace api {

Response reply(boost::beast::http::status status, const boost::json::value& body);
Response error(boost::beast::http::status status, std::string_view message);

Response redirect(const std::string& address);

std::string cookie(const RequestHeader& req, std::string_view name);  // empty if there is none

std::optional<std::string> percent_decode(std::string_view text);
std::string percent_encode(std::string_view text);
std::string query_field(std::string_view target, std::string_view name);  // decoded; empty if there is none
bool has_query(std::string_view target, std::string_view name);  // such as ?name

// One line in the service's log, which adds the time. Never pass a password or a token,
// nor text from a visitor that could contain a line break.
void log(const std::string& line);

// The same for something the owner should know about, such as a refused sign-in. The log
// marks it as a warning, and alerts.cpp emails those.
void alert(const std::string& line);

// The last lines of both since the server started, oldest first, for the admin page.
struct Line {
    std::time_t time = 0;
    bool alert = false;
    std::string text;
};
std::vector<Line> recent();

// The address a request came from, for the log.
std::string visitor(const RequestHeader& req);

}  // namespace api
