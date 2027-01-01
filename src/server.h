#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/beast/http.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

using RequestHeader = boost::beast::http::request_header<>;
using ResponseHeader = boost::beast::http::response_header<>;
using Request = boost::beast::http::request<boost::beast::http::string_body>;
using Response = boost::beast::http::response<boost::beast::http::string_body>;

// Content that is read or made piece by piece while it is sent.
class Source {
public:
    virtual ~Source() = default;
    virtual void next(std::string& piece) = 0;  // replaces what is in `piece`; throws if it cannot go on
};
struct SourceBody {
    struct value_type {
        std::unique_ptr<Source> source;
        std::uint64_t left = 0;  // in bytes
    };
    class writer {
    public:
        using const_buffers_type = boost::asio::const_buffer;
        template <bool isRequest, class Fields>
        writer(boost::beast::http::header<isRequest, Fields>&, value_type& body) : body_(body) {}
        void init(boost::beast::error_code& error) { error = {}; }
        boost::optional<std::pair<const_buffers_type, bool>> get(boost::beast::error_code& error);

    private:
        value_type& body_;
        std::string piece_;
    };
};
using StreamResponse = boost::beast::http::response<SourceBody>;
using Reply = std::variant<Response, StreamResponse>;

// How to store the body of a PUT request, which goes straight to disk.
struct Upload {
    std::filesystem::path file;       // created by the server
    std::function<bool()> has_room;   // asked now and then while the body arrives
    std::function<Response()> finish;  // called once the whole body is in the file
};

// One open WebSocket. Can be used from any thread, also after the visitor has gone.
class Socket {
public:
    virtual ~Socket() = default;
    virtual void send(std::shared_ptr<const std::string> message) = 0;
    virtual void close() = 0;  // once everything before it is sent
    virtual std::size_t waiting() const = 0;  // bytes not sent yet
};

// What happens on a WebSocket, called one at a time and in this order.
struct SocketEvents {
    std::function<void(std::shared_ptr<Socket>)> opened;
    std::function<void(std::string)> message;
    std::function<void()> closed;  // only if it was opened
    std::size_t max_message = 1024;  // from the visitor, in bytes
};

// All of these are called from several threads at once.
struct Handlers {
    std::function<Reply(const Request&)> handle;
    std::function<std::variant<Response, Upload>(const RequestHeader&)> upload;  // PUT requests
    std::function<std::variant<Response, SocketEvents>(const RequestHeader&)> socket;  // WebSocket requests
    std::function<void(const RequestHeader&, ResponseHeader&)> add_headers;      // to every reply
};

// The server sets this on every request to the address it came from, whatever was sent.
inline constexpr const char* kVisitor = "X-Visitor";

// True when the browser addressed this machine directly, as localhost or by IP address,
// which is plain HTTP. Any other hostname is taken to come through an HTTPS tunnel.
bool is_local_request(const RequestHeader& req);

// Starts accepting HTTP/1.1 connections on bind:port. Throws if the port cannot be bound.
void listen(boost::asio::io_context& io, const std::string& bind, std::uint16_t port, Handlers handlers);
