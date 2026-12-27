#include "net.h"

#include <emscripten.h>
#include <emscripten/websocket.h>

#include <algorithm>
#include <string_view>

EM_JS(char*, page_socket_address, (), { return stringToNewUTF8(location.origin.replace(/^http/, "ws") + "/api/moon/play"); });

void Net::connect() {
    if (stopped_) return;
    char* address = page_socket_address();
    EmscriptenWebSocketCreateAttributes attributes{address, nullptr, true};
    socket_ = emscripten_websocket_new(&attributes);
    std::free(address);
    if (socket_ <= 0) return closed();
    emscripten_websocket_set_onopen_callback(socket_, this, [](int, const EmscriptenWebSocketOpenEvent*, void* self) {
        static_cast<Net*>(self)->opened();
        return true;
    });
    emscripten_websocket_set_onmessage_callback(socket_, this, [](int, const EmscriptenWebSocketMessageEvent* event, void* self) {
        if (!event->isText) static_cast<Net*>(self)->message(event->data, event->numBytes);
        return true;
    });
    emscripten_websocket_set_onclose_callback(socket_, this, [](int, const EmscriptenWebSocketCloseEvent*, void* self) {
        static_cast<Net*>(self)->closed();
        return true;
    });
}

void Net::opened() {
    open_ = true;
    tries_ = 0;
    send(protocol::Writer(protocol::ToServer::hello).put(protocol::kVersion).take());
    changed(true);
}

void Net::message(const void* data, std::size_t size) {
    protocol::Reader in({static_cast<const char*>(data), size});
    received(in);
}

void Net::closed() {
    if (socket_ > 0) emscripten_websocket_delete(socket_);
    socket_ = 0;
    open_ = false;
    changed(false);
    if (stopped_) return;
    const int wait = std::min(1000 << std::min(tries_++, 4), 10000);
    emscripten_async_call([](void* self) { static_cast<Net*>(self)->connect(); }, this, wait);
}

void Net::send(std::string message) {
    if (open_) emscripten_websocket_send_binary(socket_, message.data(), static_cast<std::uint32_t>(message.size()));
}
