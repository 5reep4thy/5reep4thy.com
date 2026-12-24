#pragma once

#include "server.h"

#include <boost/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// Published builds, which anyone can download. The server only reads this folder;
// deploy/release.mjs adds to it, and a new release shows up without a restart:
//   gip/app.json          {"name", "summary", "source"}
//   gip/1.0/release.json  {"code", "date", "requires", "notes", "file", "sha256"}
//   gip/1.0/gip-1.0.apk   the "file" above; nothing else in the folder is served
class Releases {
public:
    explicit Releases(std::filesystem::path root);

    Response list(const Request& req) const;  // every app, each with its newest release first
    // `path` is app/version/file.
    Reply download(const Request& req, std::string_view path) const;

private:
    std::optional<boost::json::object> release(const std::string& app, const std::string& version) const;

    const std::filesystem::path root_;
};
