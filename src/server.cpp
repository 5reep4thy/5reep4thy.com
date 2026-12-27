#include "server.h"

#include "api.h"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

namespace {

constexpr std::size_t kMaxHeader = 16 * 1024;
constexpr std::size_t kMaxBody = 16 * 1024;
constexpr int kMaxConnections = 512;
constexpr std::size_t kRoomCheckEvery = 16 * 1024 * 1024;
constexpr auto kTimeout = 15s;
constexpr auto kDownloadTimeout = 120s;  // for each piece; mobile networks and the tunnel can stall for a while
constexpr auto use_tuple = asio::as_tuple(asio::use_awaitable);

using Stream = beast::tcp_stream;

struct Site {
    Handlers handlers;
    std::atomic<int> connections{0};
};

struct ConnectionCount {
    explicit ConnectionCount(std::shared_ptr<Site> s) : site(std::move(s)) { ++site->connections; }
    ~ConnectionCount() { --site->connections; }
    std::shared_ptr<Site> site;
};

Response plain(http::status status, const char* text) {
    Response res{status, 11};
    res.set(http::field::content_type, "text/plain; charset=utf-8");
    res.body() = text;
    return res;
}

std::string visitor_of(const Stream& stream, const RequestHeader& req) {
    beast::error_code failed;
    const auto peer = stream.socket().remote_endpoint(failed).address();
    if (failed) return "an unknown address";
    // A tunnel connects from this machine and names the visitor, last if there are several.
    // From anywhere else, that header could say anything.
    if (peer.is_loopback()) {
        std::string_view named = req["X-Forwarded-For"];
        named = named.substr(named.rfind(',') + 1);
        while (named.starts_with(' ')) named.remove_prefix(1);
        const auto address = asio::ip::make_address(std::string(named), failed);
        if (!failed) return address.to_string();
    }
    return peer.to_string();
}

// Runs a handler, turning an exception into a 500 reply.
template <class Result, class Work>
Result guarded(Work work) {
    try {
        return work();
    } catch (const std::exception& e) {
        api::alert(std::string("error: ") + e.what());
        return plain(http::status::internal_server_error, "Internal error\n");
    }
}

// Reads the body of a PUT request into a file. Empty if the connection was lost.
asio::awaitable<std::optional<Response>> receive(Stream& stream, beast::flat_buffer& buffer,
                                                 http::request_parser<http::empty_body>& header,
                                                 const Upload& upload, bool& body_unread) {
    http::request_parser<http::file_body> parser{std::move(header)};
    beast::error_code failed;
    parser.get().body().open(upload.file.c_str(), beast::file_mode::write, failed);
    if (failed) {
        api::alert("error: cannot write " + upload.file.string() + ": " + failed.message());
        body_unread = true;
        co_return plain(http::status::internal_server_error, "Internal error\n");
    }
    buffer.reserve(64 * 1024);  // read in large pieces; it starts out tiny
    std::size_t unchecked = 0;
    while (!parser.is_done()) {
        stream.expires_after(kTimeout);  // for each piece, so a large file may take hours
        auto [error, size] = co_await http::async_read_some(stream, buffer, parser, use_tuple);
        if (error) co_return std::nullopt;
        unchecked += size;
        if (unchecked >= kRoomCheckEvery) {
            unchecked = 0;
            if (!upload.has_room()) {
                body_unread = true;
                co_return plain(http::status::insufficient_storage, "The disk is full\n");
            }
        }
    }
    parser.get().body().close();
    co_return guarded<Response>(upload.finish);
}

template <class Body>
asio::awaitable<bool> send(Stream& stream, http::response<Body>& res, bool header_only) {
    http::response_serializer<Body> serializer{res};
    if (header_only) {
        serializer.split(true);
        stream.expires_after(kTimeout);
        auto [error, size] = co_await http::async_write_header(stream, serializer, use_tuple);
        co_return !error;
    }
    constexpr auto timeout = std::is_same_v<Body, http::file_body> ? kDownloadTimeout : kTimeout;
    while (!serializer.is_done()) {
        stream.expires_after(timeout);
        auto [error, size] = co_await http::async_write_some(stream, serializer, use_tuple);
        if (error) co_return false;
    }
    co_return true;
}

asio::awaitable<void> serve(tcp::socket socket, std::shared_ptr<Site> site) {
    ConnectionCount count(site);
    Stream stream(std::move(socket));
    beast::flat_buffer buffer;
    const auto& handlers = site->handlers;
    bool body_unread = false;

    for (;;) {
        // The header comes first, to decide where the body goes and how large it may be.
        http::request_parser<http::empty_body> header;
        header.header_limit(kMaxHeader);
        header.body_limit(boost::none);
        stream.expires_after(kTimeout);
        auto [header_error, header_size] = co_await http::async_read_header(stream, buffer, header, use_tuple);
        if (header_error) break;  // closed, timed out, or not HTTP
        header.get().set(kVisitor, visitor_of(stream, header.get()));
        const RequestHeader request = header.get().base();
        const bool keep_alive = header.keep_alive();

        Reply reply;
        if (request.method() == http::verb::put) {
            auto start = guarded<std::variant<Response, Upload>>([&] { return handlers.upload(request); });
            if (const auto* upload = std::get_if<Upload>(&start)) {
                auto res = co_await receive(stream, buffer, header, *upload, body_unread);
                if (!res) break;
                reply = std::move(*res);
            } else {
                reply = std::move(std::get<Response>(start));
                body_unread = true;
            }
        } else {
            const auto length = header.content_length();
            http::request_parser<http::string_body> parser{std::move(header)};
            parser.body_limit(kMaxBody);  // for bodies sent without a length
            beast::error_code error;
            if (length && *length > kMaxBody) {
                error = http::error::body_limit;
            } else {
                stream.expires_after(kTimeout);
                auto [read_error, size] = co_await http::async_read(stream, buffer, parser, use_tuple);
                error = read_error;
            }
            if (error == http::error::body_limit) {
                reply = plain(http::status::payload_too_large, "Request too large\n");
                body_unread = true;
            } else if (error) {
                break;
            } else {
                reply = guarded<Reply>([&] { return handlers.handle(parser.get()); });
            }
        }

        if (auto* res = std::get_if<Response>(&reply)) {
            if (res->result() != http::status::not_modified) res->content_length(res->body().size());
        }
        const bool again = keep_alive && !body_unread;
        const bool sent = co_await std::visit([&](auto& res) {
            handlers.add_headers(request, res);
            res.version(11);
            res.keep_alive(again);
            return send(stream, res, request.method() == http::verb::head);
        }, reply);
        if (!sent || !again) break;
    }
    beast::error_code ignored;
    stream.socket().shutdown(tcp::socket::shutdown_send, ignored);
    if (body_unread) {
        // Closing now would reset the connection, and the browser could lose the reply
        // that says what was wrong. Let it notice first.
        std::vector<char> discard(64 * 1024);
        stream.expires_after(5s);
        for (;;) {
            auto [error, size] = co_await stream.async_read_some(asio::buffer(discard), use_tuple);
            if (error) break;
        }
    }
}

asio::awaitable<void> accept(tcp::acceptor acceptor, std::shared_ptr<Site> site) {
    for (;;) {
        auto strand = asio::make_strand(acceptor.get_executor());
        auto [error, socket] = co_await acceptor.async_accept(strand, use_tuple);
        if (error) {
            // Usually out of file descriptors; give connections a moment to close.
            asio::steady_timer timer(acceptor.get_executor(), 100ms);
            co_await timer.async_wait(use_tuple);
            continue;
        }
        if (site->connections >= kMaxConnections) continue;  // drops the socket
        asio::co_spawn(strand, serve(std::move(socket), site), asio::detached);
    }
}

}  // namespace

bool is_local_request(const RequestHeader& req) {
    std::string_view host = req[http::field::host];
    if (const auto port = host.rfind(':'); port != std::string_view::npos && !host.ends_with(']'))
        host = host.substr(0, port);
    if (host.starts_with('[') && host.ends_with(']')) host = host.substr(1, host.size() - 2);
    beast::error_code not_an_address;
    asio::ip::make_address(std::string(host), not_an_address);
    return host == "localhost" || !not_an_address;
}

void listen(asio::io_context& io, const std::string& bind, std::uint16_t port, Handlers handlers) {
    auto site = std::make_shared<Site>();
    site->handlers = std::move(handlers);
    tcp::acceptor acceptor(io, tcp::endpoint(asio::ip::make_address(bind), port));
    asio::co_spawn(io, accept(std::move(acceptor), site), asio::detached);
}
