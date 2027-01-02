#pragma once

#include "accounts_api.h"
#include "server.h"
#include "switch.h"

#include <filesystem>
#include <memory>
#include <string>
#include <variant>

// The relay for Guudam, the private messenger in ../Android/Guudam. It passes sealed packets
// of one fixed size between phones that are connected at the same moment. It cannot read them,
// and it never stores or logs anything: not the packets, nor who connected, from where or when.
// A packet for someone who is not connected is dropped, and the sender's phone tries again later.
//
// Phones do not sign in. They all show the same key, which only says that they may use the
// relay. An address is 32 bytes that only two phones can work out, and changes every hour.
//   GET /api/chat  the WebSocket, with the key in the header X-Chat-Key
//
// Admins turn it on and off, at /api/chat/switch. Turning it off disconnects every phone.
//   GET   {"on": whether phones can connect}
//   POST  {"on": true or false}
//
// From a phone, in binary messages:
//   1, address                    listen at it
//   2, address                    stop listening
//   3, tag (4), address, packet   pass the packet on
// To a phone:
//   3, address, packet            one that came in
//   4, tag (4), 0 or 1            whether anyone was listening
class Chat {
public:
    Chat(std::string key, AccountsApi& accounts, std::filesystem::path switch_file);  // without a key there is no relay
    std::variant<Response, SocketEvents> join(const RequestHeader& req);
    Response handle_switch(const Request& req);

private:
    class Relay;
    const std::string key_hash_;
    Switch switch_;
    std::shared_ptr<Relay> relay_;
};
