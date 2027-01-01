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
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

namespace {

constexpr std::size_t kMaxHeader = 16 * 1024;
constexpr std::size_t kMaxBody = 16 * 1024;
constexpr int kMaxConnections = 512;
constexpr std::size_t kRoomCheckEvery = 16 * 1024 * 1024;
constexpr std::size_t kMaxMessage = 1024;           // from a visitor, over a WebSocket
constexpr std::size_t kMaxWaiting = 256 * 1024;     // a visitor this far behind is cut off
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
    constexpr auto timeout = std::is_same_v<Body, SourceBody> ? kDownloadTimeout : kTimeout;
    while (!serializer.is_done()) {
        stream.expires_after(timeout);
        auto [error, size] = co_await http::async_write_some(stream, serializer, use_tuple);
        if (error) co_return false;
    }
    co_return true;
}

class OpenSocket final : public Socket, public std::enable_shared_from_this<OpenSocket> {
public:
    explicit OpenSocket(Stream stream) : stream_(std::move(stream)) {}

    websocket::stream<Stream>& stream() { return stream_; }

    void send(std::shared_ptr<const std::string> message) override {
        waiting_ += message->size();
        asio::post(stream_.get_executor(), [self = shared_from_this(), message = std::move(message)]() mutable {
            if (self->ended_) return;
            if (self->waiting_ > kMaxWaiting) return self->drop();
            self->queue_.push_back(std::move(message));
            if (self->queue_.size() == 1) self->write();
        });
    }
    void close() override {
        asio::post(stream_.get_executor(), [self = shared_from_this()] {
            self->closing_ = true;
            if (self->queue_.empty()) self->finish();
        });
    }
    std::size_t waiting() const override { return waiting_; }

private:
    void write() {
        stream_.async_write(asio::buffer(*queue_.front()), [self = shared_from_this()](beast::error_code error, std::size_t) {
            if (error) return self->drop();
            self->waiting_ -= self->queue_.front()->size();
            self->queue_.pop_front();
            if (!self->queue_.empty()) self->write();
            else if (self->closing_) self->finish();
        });
    }
    void finish() {
        if (std::exchange(ended_, true)) return;
        stream_.async_close(websocket::close_code::normal, [self = shared_from_this()](beast::error_code) {});
    }
    void drop() {
        ended_ = true;
        beast::get_lowest_layer(stream_).cancel();  // the reader notices and ends the connection
    }

    websocket::stream<Stream> stream_;
    std::deque<std::shared_ptr<const std::string>> queue_;  // the first is being sent
    std::atomic<std::size_t> waiting_{0};
    bool closing_ = false, ended_ = false;
};

asio::awaitable<void> converse(Stream stream, const http::request<http::empty_body>& request, const SocketEvents& events) {
    stream.expires_never();  // the WebSocket has its own timeouts
    beast::error_code ignored;
    stream.socket().set_option(tcp::no_delay(true), ignored);
    const auto socket = std::make_shared<OpenSocket>(std::move(stream));
    auto& ws = socket->stream();
    ws.set_option(websocket::stream_base::timeout{kTimeout, 40s, true});  // pings, so a lost connection is noticed
    ws.read_message_max(kMaxMessage);
    ws.binary(true);
    if (auto [error] = co_await ws.async_accept(request, use_tuple); error) co_return;
    const auto safely = [](const auto& call) {
        try {
            call();
        } catch (const std::exception& e) {
            api::alert(std::string("error: ") + e.what());
        }
    };
    safely([&] { events.opened(socket); });
    beast::flat_buffer buffer;
    for (;;) {
        auto [error, size] = co_await ws.async_read(buffer, use_tuple);
        if (error) break;
        safely([&] { events.message(beast::buffers_to_string(buffer.data())); });
        buffer.consume(buffer.size());
    }
    safely([&] { events.closed(); });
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
        if (websocket::is_upgrade(header.get())) {
            auto start = guarded<std::variant<Response, SocketEvents>>([&] { return handlers.socket(request); });
            if (const auto* events = std::get_if<SocketEvents>(&start)) {
                co_await converse(std::move(stream), header.get(), *events);
                co_return;
            }
            reply = std::move(std::get<Response>(start));
            body_unread = true;
        } else if (request.method() == http::verb::put) {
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

boost::optional<std::pair<asio::const_buffer, bool>> SourceBody::writer::get(beast::error_code& error) {
    error = {};
    if (body_.left == 0) return boost::none;
    try {
        body_.source->next(piece_);
        if (piece_.empty() || piece_.size() > body_.left) throw std::runtime_error("a download is not as long as promised");
    } catch (const std::exception& e) {
        // The visitor sees the download break off, rather than a file with something missing.
        api::log(std::string("download broken off: ") + e.what());
        error = make_error_code(boost::system::errc::io_error);
        return boost::none;
    }
    body_.left -= piece_.size();
    return {{asio::const_buffer(piece_.data(), piece_.size()), body_.left > 0}};
}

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
