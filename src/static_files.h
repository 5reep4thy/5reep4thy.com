#pragma once

#include "server.h"

#include <filesystem>
#include <string>
#include <unordered_map>

// Serves a directory from memory. Everything is read once at startup, so a request
// path is only ever a lookup key and can never reach outside the directory.
class StaticFiles {
public:
    explicit StaticFiles(const std::filesystem::path& root);

    // Handles GET and HEAD. Unknown paths get the 404 page.
    Response handle(const Request& req, std::string_view path) const;
    Response not_found() const;

private:
    struct File {
        std::string body, type, etag;
    };
    std::unordered_map<std::string, File> files_;
};
