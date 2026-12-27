#include "google.h"

#include "accounts.h"
#include "api.h"
#include "crypto.h"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/json.hpp>

#include <chrono>
#include <ctime>
#include <iostream>
#include <stdexcept>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace json = boost::json;
using namespace std::chrono_literals;

namespace {

constexpr std::string_view kCookie = "site_google";
constexpr int kMinutes = 10;  // to choose an account at Google
constexpr auto kPatience = 10s;  // with Google's server
constexpr const char* kTokenHost = "oauth2.googleapis.com";

struct Problem : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The cookie holds one random secret. Everything else that must match when the browser
// comes back is derived from it, so the server has nothing to remember.
std::string derive(std::string_view purpose, const std::string& secret) {
    return crypto::sha256_hex(std::string(purpose) + ':' + secret);
}

std::string query_field(std::string_view target, std::string_view name) {
    const auto start = target.find('?');
    auto query = start == std::string_view::npos ? std::string_view{} : target.substr(start + 1);
    while (!query.empty()) {
        const auto end = query.find('&');
        const auto pair = query.substr(0, end);
        query = end == std::string_view::npos ? std::string_view{} : query.substr(end + 1);
        if (pair.size() > name.size() && pair.starts_with(name) && pair[name.size()] == '=')
            return api::percent_decode(pair.substr(name.size() + 1)).value_or("");
    }
    return {};
}

std::string form(std::initializer_list<std::pair<std::string_view, std::string_view>> fields) {
    std::string out;
    for (const auto& [name, value] : fields) {
        if (!out.empty()) out += '&';
        out += std::string(name) + '=' + api::percent_encode(value);
    }
    return out;
}

std::string text(const json::object& object, std::string_view name) {
    const auto* value = object.if_contains(name);
    return value && value->is_string() ? std::string(value->get_string()) : std::string();
}

json::object parse(const std::string& body, const char* what) {
    boost::system::error_code failed;
    auto value = json::parse(body, failed);
    if (failed || !value.is_object()) throw Problem(std::string("unreadable ") + what);
    return std::move(value.get_object());
}

// Reads the ID token. It came straight from Google over a verified connection, in which
// case OpenID Connect (3.1.3.7) does not require checking its signature as well.
GoogleSignIn::Identity read_token(const std::string& token, const std::string& client_id, const std::string& nonce) {
    const auto first = token.find('.'), second = token.find('.', first + 1);
    if (first == std::string::npos || second == std::string::npos) throw Problem("no ID token");
    const auto claims = parse(crypto::base64url_decode(token.substr(first + 1, second - first - 1)), "ID token");

    const auto issuer = text(claims, "iss");
    if (issuer != "https://accounts.google.com" && issuer != "accounts.google.com") throw Problem("wrong issuer");
    if (text(claims, "aud") != client_id) throw Problem("token is for another site");
    if (text(claims, "nonce") != nonce) throw Problem("token is for another sign-in");
    const auto* expires = claims.if_contains("exp");
    if (!expires || !expires->is_int64() || expires->get_int64() <= std::time(nullptr)) throw Problem("token has expired");
    const auto* verified = claims.if_contains("email_verified");
    if (!verified || !verified->is_bool() || !verified->get_bool()) throw Problem("email is not verified");
    const auto id = text(claims, "sub");
    const auto email = accounts::normalize_email(text(claims, "email"));
    if (id.empty() || id.size() > 255 || !email) throw Problem("no usable email");
    return {id, *email};
}

template <class Stream>
asio::awaitable<std::string> post(Stream& stream, const char* host, const std::string& body) {
    http::request<http::string_body> req{http::verb::post, "/token", 11};
    req.set(http::field::host, host);
    req.set(http::field::content_type, "application/x-www-form-urlencoded");
    req.set(http::field::accept, "application/json");
    req.set(http::field::connection, "close");
    req.body() = body;
    req.prepare_payload();
    co_await http::async_write(stream, req, asio::use_awaitable);
    beast::flat_buffer buffer;
    http::response_parser<http::string_body> parser;
    parser.body_limit(64 * 1024);
    co_await http::async_read(stream, buffer, parser, asio::use_awaitable);
    const auto& res = parser.get();
    if (res.result() != http::status::ok) {
        // Such as invalid_client. Google's error names hold no secrets; the rest is not logged.
        boost::system::error_code not_json;
        const auto reason = json::parse(res.body(), not_json);
        const auto name = !not_json && reason.is_object() ? text(reason.get_object(), "error") : std::string();
        throw Problem("Google answered " + std::to_string(res.result_int()) + ' ' + json::serialize(json::value(name)));
    }
    co_return res.body();
}

asio::awaitable<std::string> ask_google(const std::string& body, unsigned short test_port) {
    const auto executor = co_await asio::this_coro::executor;
    if (test_port) {
        beast::tcp_stream stream(executor);
        co_await stream.async_connect(asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), test_port), asio::use_awaitable);
        co_return co_await post(stream, "localhost", body);
    }
    asio::ssl::context tls(asio::ssl::context::tls_client);
    tls.set_default_verify_paths();
    tls.set_verify_mode(asio::ssl::verify_peer);
    asio::ssl::stream<beast::tcp_stream> stream(executor, tls);
    stream.set_verify_callback(asio::ssl::host_name_verification(kTokenHost));
    if (!SSL_set_tlsext_host_name(stream.native_handle(), kTokenHost)) throw Problem("cannot set up TLS");
    asio::ip::tcp::resolver resolver(executor);
    const auto addresses = co_await resolver.async_resolve(kTokenHost, "443", asio::use_awaitable);
    co_await beast::get_lowest_layer(stream).async_connect(addresses, asio::use_awaitable);
    co_await stream.async_handshake(asio::ssl::stream_base::client, asio::use_awaitable);
    co_return co_await post(stream, kTokenHost, body);
}

}  // namespace

GoogleSignIn::GoogleSignIn(Settings settings) : settings_(std::move(settings)) {
    const auto& origin = settings_.origin;
    if (!(origin.starts_with("https://") || origin.starts_with("http://localhost")) || origin.ends_with('/'))
        throw std::runtime_error("SITE_ORIGIN must be the site's public address, such as https://example.com");
}

bool GoogleSignIn::available(const RequestHeader& req) const {
    const std::string_view origin = settings_.origin, host = req[http::field::host];
    return !host.empty() && origin.substr(origin.find("://") + 3) == host;
}

std::string GoogleSignIn::cookie(const RequestHeader& req, const std::string& value, int seconds) const {
    // Lax, not Strict: it must come along when Google sends the browser back.
    return std::string(kCookie) + '=' + value + "; Path=/api/google; HttpOnly; SameSite=Lax; Max-Age=" +
           std::to_string(seconds) + (is_local_request(req) ? "" : "; Secure");
}

std::string GoogleSignIn::forget_cookie(const RequestHeader& req) const { return cookie(req, "", 0); }

Response GoogleSignIn::start(const RequestHeader& req) const {
    const auto secret = crypto::random_hex(32);
    const auto page = settings_.test_port ? "http://127.0.0.1:" + std::to_string(settings_.test_port) + "/auth"
                                          : std::string("https://accounts.google.com/o/oauth2/v2/auth");
    auto res = api::redirect(page + '?' + form({
        {"client_id", settings_.client_id},
        {"redirect_uri", settings_.origin + "/api/google/callback"},
        {"response_type", "code"},
        {"scope", "openid email"},
        {"state", derive("state", secret)},
        {"nonce", derive("nonce", secret)},
        {"code_challenge", crypto::sha256_base64url(derive("verifier", secret))},
        {"code_challenge_method", "S256"},
        {"prompt", "select_account"},
    }));
    res.set(http::field::set_cookie, cookie(req, secret, kMinutes * 60));
    return res;
}

GoogleSignIn::Result GoogleSignIn::finish(const RequestHeader& req) {
    const std::string_view target = req.target();
    const auto secret = api::cookie(req, kCookie);
    // Without this check, another site could sign a visitor in to someone else's account.
    if (secret.empty() || query_field(target, "state") != derive("state", secret)) return {{}, "failed"};
    if (query_field(target, "error") == "access_denied") return {{}, "cancelled"};
    const auto code = query_field(target, "code");
    if (code.empty() || !asking_.try_acquire()) return {{}, "failed"};
    struct Release {
        std::counting_semaphore<2>& semaphore;
        ~Release() { semaphore.release(); }
    } release{asking_};
    try {
        const auto answer = parse(exchange(form({
            {"grant_type", "authorization_code"},
            {"code", code},
            {"client_id", settings_.client_id},
            {"client_secret", settings_.client_secret},
            {"redirect_uri", settings_.origin + "/api/google/callback"},
            {"code_verifier", derive("verifier", secret)},
        })), "answer");
        return {read_token(text(answer, "id_token"), settings_.client_id, derive("nonce", secret)), ""};
    } catch (const std::exception& e) {
        api::alert(std::string("Google sign-in failed: ") + e.what() + ", from " + api::visitor(req));
        return {{}, "failed"};
    }
}

std::string GoogleSignIn::exchange(const std::string& body) const {
    asio::io_context io;
    std::optional<std::string> answer;
    std::exception_ptr failure;
    asio::co_spawn(io, ask_google(body, settings_.test_port), [&](std::exception_ptr error, std::string text) {
        failure = error;
        answer = std::move(text);
    });
    io.run_for(kPatience);
    if (failure) std::rethrow_exception(failure);
    if (!answer) throw Problem("Google did not answer in time");
    return *answer;
}
