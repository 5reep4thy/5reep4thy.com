#pragma once

#include "accounts_api.h"
#include "server.h"
#include "store.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

// The switch for the photo server (the ormas project), under /api/photos. Admins only.
//   GET   {"on": what the switch says, "running": whether it answers, "url": its address}
//   POST  {"on": true or false}
// This server only writes "on" or "off" to a file. A separate service watches the file and
// does the starting and stopping, so nothing here needs the right to do that.
class PhotosApi {
public:
    struct Settings {
        std::filesystem::path switch_file;
        std::string url;     // where people open it
        std::uint16_t port;  // where it answers on this machine
    };
    // Without settings there is no photo server.
    PhotosApi(AccountsApi& accounts, Store& store, std::optional<Settings> settings);

    Response handle(const Request& req);

private:
    Response state() const;

    AccountsApi& accounts_;
    Store& store_;
    const std::optional<Settings> settings_;
};
