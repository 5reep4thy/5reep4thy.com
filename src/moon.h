#pragma once

#include "accounts_api.h"
#include "server.h"
#include "store.h"

#include <boost/asio/io_context.hpp>

#include <atomic>
#include <memory>
#include <variant>

// The server's side of the Moon game: who is where, the rovers, the tasks and the messages.
// Everything is drawn, and all movement worked out, in the players' browsers. This checks
// what they send and passes it on. It does nothing while nobody plays.
//   GET  /api/moon       how many are playing, and the visitor's own player if signed in
//   POST /api/moon       {"name", "colour"} creates or changes the visitor's player
//   GET  /api/moon/board the highest scores, and the visitor's own achievements; signed in only
//   GET  /api/moon/play  the WebSocket; see game/shared/protocol.h
class Moon {
public:
    Moon(boost::asio::io_context& io, AccountsApi& accounts, Store& store);
    ~Moon();

    Response handle(const Request& req);
    Response board(const Request& req);
    int online() const;
    std::variant<Response, SocketEvents> join(const RequestHeader& req);

private:
    class World;
    AccountsApi& accounts_;
    Store& store_;
    std::shared_ptr<World> world_;
};
