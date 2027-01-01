#pragma once

#include "accounts_api.h"
#include "server.h"
#include "store.h"

#include <filesystem>
#include <optional>
#include <string_view>

// The shared folder, under /api/files/. Everyone with an account can do everything in
// it, and nothing is ever replaced. Symbolic links and names starting with a dot do not exist here, so
// nothing outside the folder can be reached.
//   GET    folder/      list a folder
//   GET    folder/?search=words  everything in it, at any depth, with all of the words in its name
//   GET    folder/?zip  download it all as one zip
//   GET    folder/file  download, or the part of it that the browser asks for
//   GET    folder/file?view  the same, to show in a page: only pictures, videos, sound, text and PDF
//   PUT    folder/file  upload
//   POST   folder/new/  create a folder
//   POST   folder/item  move or rename a file or folder to {"to": "folder/item"}
//   DELETE folder/file  delete a file
//   DELETE folder/      delete a folder and everything in it
//
// A link shows one file to people without an account, until it expires. Everyone with an account
// can make links and end any of them, as they can delete the file too.
//   GET    /api/shares  the links that still work
//   POST   /api/shares  {"path": "folder/file", "days"} makes one, and answers with its token
//   POST   /api/shares/end  {"id"}
//   GET    /api/shared/TOKEN  what it is; TOKEN/file downloads it, and TOKEN/file?view shows it
class FilesApi {
public:
    // `origin` is the site's public address, for links, or empty if it is not known.
    FilesApi(AccountsApi& accounts, Store& store, std::filesystem::path root, std::string origin);

    // `path` is what follows /api/files/, still percent-encoded.
    Reply handle(const Request& req, std::string_view path);
    Response shares(const Request& req, std::string_view path);  // `path` is what follows /api/shares
    Reply shared(const Request& req, std::string_view path);     // and /api/shared/
    std::variant<Response, Upload> upload(const RequestHeader& req, std::string_view path);

private:
    // The place in the folder, or nothing if the path is not allowed or its parent is
    // not a folder. Whether the place itself exists is for the caller to check.
    std::optional<std::filesystem::path> resolve(std::string_view path) const;
    bool room_for(std::uintmax_t bytes) const;
    std::string inside(const std::filesystem::path& file) const;  // its path in the folder
    std::string shown(const std::filesystem::path& file) const;  // for the log

    Response list(const std::filesystem::path& folder) const;
    Response search(const std::filesystem::path& folder, std::string_view words) const;
    Reply zip(const std::filesystem::path& folder, const User& user) const;
    Reply send(const Request& req, const std::filesystem::path& file) const;
    Response share(const Request& req, const User& user);
    Response create_folder(const std::filesystem::path& folder, const User& user) const;
    Response move(const std::filesystem::path& from, const Request& req, const User& user) const;
    Response remove(const std::filesystem::path& file, const User& user) const;
    Response remove_folder(const std::filesystem::path& folder, const User& user) const;

    AccountsApi& accounts_;
    Store& store_;
    const std::filesystem::path root_;
    const std::string origin_;
};
