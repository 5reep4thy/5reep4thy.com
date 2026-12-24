#pragma once

#include "server.h"

#include <boost/json.hpp>

#include <optional>
#include <string>
#include <string_view>

// What the parts of the JSON API have in common.
namespace api {

Response reply(boost::beast::http::status status, const boost::json::value& body);
Response error(boost::beast::http::status status, std::string_view message);

Response redirect(const std::string& address);

std::string cookie(const RequestHeader& req, std::string_view name);  // empty if there is none

std::optional<std::string> percent_decode(std::string_view text);
std::string percent_encode(std::string_view text);

// One line in the service's log, which adds the time. Never pass a password or a token,
// nor text from a visitor that could contain a line break.
void log(const std::string& line);

}  // namespace api
