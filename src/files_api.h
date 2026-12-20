#pragma once

#include "accounts_api.h"
#include "server.h"

#include <filesystem>
#include <optional>
#include <string_view>

// The shared folder, under /api/files/. Everyone with an account can do everything in
// it, and nothing is ever replaced. Symbolic links and names starting with a dot do not exist here, so
// nothing outside the folder can be reached.
//   GET    folder/      list a folder
//   GET    folder/file  download
//   PUT    folder/file  upload
//   POST   folder/new/  create a folder
//   POST   folder/item  move or rename a file or folder to {"to": "folder/item"}
//   DELETE folder/file  delete a file
//   DELETE folder/      delete a folder and everything in it
class FilesApi {
public:
    FilesApi(AccountsApi& accounts, std::filesystem::path root);

    // `path` is what follows /api/files/, still percent-encoded.
    Reply handle(const Request& req, std::string_view path);
    std::variant<Response, Upload> upload(const RequestHeader& req, std::string_view path);

private:
    // The place in the folder, or nothing if the path is not allowed or its parent is
    // not a folder. Whether the place itself exists is for the caller to check.
    std::optional<std::filesystem::path> resolve(std::string_view path) const;
    bool room_for(std::uintmax_t bytes) const;
    std::string shown(const std::filesystem::path& file) const;  // for the log

    Response list(const std::filesystem::path& folder) const;
    Reply download(const std::filesystem::path& file) const;
    Response create_folder(const std::filesystem::path& folder, const User& user) const;
    Response move(const std::filesystem::path& from, const Request& req, const User& user) const;
    Response remove(const std::filesystem::path& file, const User& user) const;
    Response remove_folder(const std::filesystem::path& folder, const User& user) const;

    AccountsApi& accounts_;
    const std::filesystem::path root_;
};
