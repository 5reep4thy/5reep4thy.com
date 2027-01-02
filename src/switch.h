#pragma once

#include "accounts_api.h"
#include "server.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>

// Something that admins turn on and off on their account page. What they chose is the word
// "on" or "off" in a file; without the file it is off.
class Switch {
public:
    Switch(AccountsApi& accounts, std::filesystem::path file, std::string name);  // the name is for the log

    bool on() const;

    // GET answers with the state. POST {"on": true or false} saves it, calls `changed` and does
    // the same.
    Response handle(const Request& req, const std::function<Response()>& state, const std::function<void(bool)>& changed = {});

private:
    AccountsApi& accounts_;
    const std::filesystem::path file_;
    const std::string name_;
    std::mutex changing_;
};
