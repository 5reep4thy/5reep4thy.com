#pragma once

#include <protocol.h>

#include <functional>
#include <string>

// The connection to the server. It comes back by itself when it is lost.
class Net {
public:
    std::function<void(protocol::Reader&)> received;
    std::function<void(bool connected)> changed;

    void connect();
    void send(std::string message);
    bool connected() const { return open_; }
    void stop() { stopped_ = true; }  // after a goodbye

    // For the callbacks below only.
    void opened();
    void message(const void* data, std::size_t size);
    void closed();

private:
    int socket_ = 0;
    bool open_ = false, stopped_ = false;
    int tries_ = 0;
};
