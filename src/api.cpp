#include "api.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>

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

Response redirect(const std::string& address) {
    Response res{http::status::found, 11};
    res.set(http::field::location, address);
    res.set(http::field::cache_control, "no-store");
    return res;
}

std::string cookie(const RequestHeader& req, std::string_view name) {
    std::string_view cookies = req[http::field::cookie];
    while (!cookies.empty()) {
        const auto end = cookies.find(';');
        auto pair = cookies.substr(0, end);
        cookies = end == std::string_view::npos ? std::string_view{} : cookies.substr(end + 1);
        while (pair.starts_with(' ')) pair.remove_prefix(1);
        if (pair.size() > name.size() && pair.starts_with(name) && pair[name.size()] == '=')
            return std::string(pair.substr(name.size() + 1));
    }
    return {};
}

std::optional<std::string> percent_decode(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out.push_back(text[i]);
            continue;
        }
        unsigned value = 0;
        if (i + 2 >= text.size()) return std::nullopt;
        const auto [end, failed] = std::from_chars(&text[i + 1], &text[i + 1] + 2, value, 16);
        if (failed != std::errc{} || end != &text[i + 1] + 2) return std::nullopt;
        out.push_back(static_cast<char>(value));
        i += 2;
    }
    return out;
}

std::string percent_encode(std::string_view text) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out += {'%', digits[c >> 4], digits[c & 15]};
        }
    }
    return out;
}

std::string query_field(std::string_view target, std::string_view name) {
    const auto start = target.find('?');
    auto query = start == std::string_view::npos ? std::string_view{} : target.substr(start + 1);
    while (!query.empty()) {
        const auto end = query.find('&');
        const auto pair = query.substr(0, end);
        query = end == std::string_view::npos ? std::string_view{} : query.substr(end + 1);
        if (pair.size() > name.size() && pair.starts_with(name) && pair[name.size()] == '=')
            return percent_decode(pair.substr(name.size() + 1)).value_or("");
    }
    return {};
}

bool has_query(std::string_view target, std::string_view name) {
    const auto start = target.find('?');
    return start != std::string_view::npos && target.substr(start + 1) == name;
}

namespace {

constexpr std::size_t kKeptLines = 200;
std::mutex kept_mutex;
std::deque<Line> kept;

// Requests run at the same time, so lines are kept and printed one by one.
void write(const std::string& text, bool alert, const std::string& level = "") {
    std::lock_guard lock(kept_mutex);
    kept.push_back({std::time(nullptr), alert, text});
    if (kept.size() > kKeptLines) kept.pop_front();
    std::cout << level + text + '\n' << std::flush;
}

}  // namespace

void log(const std::string& line) { write(line, false); }

std::vector<Line> recent() {
    std::lock_guard lock(kept_mutex);
    return {kept.begin(), kept.end()};
}

void alert(const std::string& line) {
    // systemd reads "<4>" as the level, and leaves it out of the log.
    static const std::string level = std::getenv("JOURNAL_STREAM") ? "<4>" : "";
    auto clean = line;
    std::replace_if(clean.begin(), clean.end(), [](unsigned char c) { return c < ' ' || c == 127; }, '?');
    write(clean, true, level);
}

std::string visitor(const RequestHeader& req) { return req[kVisitor]; }

}  // namespace api
