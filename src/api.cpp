#include "api.h"

#include <iostream>

namespace api {

namespace http = boost::beast::http;

Response reply(http::status status, const boost::json::value& body) {
    Response res{status, 11};
    res.set(http::field::content_type, "application/json");
    res.set(http::field::cache_control, "no-store");
    res.body() = boost::json::serialize(body);
    return res;
}

Response error(http::status status, std::string_view message) {
    return reply(status, {{"error", message}});
}

void log(const std::string& line) {
    std::cout << line + '\n' << std::flush;
}

}  // namespace api
