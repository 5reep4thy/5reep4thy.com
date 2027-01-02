#pragma once

#include "accounts_api.h"
#include "server.h"
#include "store.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string_view>

// The admin page's API, under /api/admin/. Only for the root admin, whom the owner of the
// machine names in SITE_ROOT_ADMIN. The other admins can only use the switches of the photo and chat servers.
//   GET   overview  everyone with an account, how the server is doing and its last log lines
//   POST  add       {"email"} creates an account; answers with its first password
//   POST  invite    {"note", "days"} makes a link with which one person can make an account
//   POST  invite-end  {"id"}
//   POST  password  {"id"} sets a new password and signs them out; answers with the password
//   POST  sign-out  {"id"} signs them out everywhere
//   POST  admin     {"id", "on"} lets them use those switches, or not
//   POST  delete    {"id", "email"} deletes the account; the email has to match
class AdminApi {
public:
    AdminApi(AccountsApi& accounts, Store& store, std::filesystem::path files, std::function<int()> players);

    Response handle(const Request& req, std::string_view path);

private:
    Response overview();
    Response change(const Request& req, std::string_view path, const User& root);

    AccountsApi& accounts_;
    Store& store_;
    const std::filesystem::path files_;
    const std::function<int()> players_;
    const std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};
