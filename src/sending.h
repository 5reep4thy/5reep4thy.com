#pragma once

#include "server.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Files on their way to a visitor, straight from disk.
namespace sending {

// How the site can show a file inside a page, by the end of its name. Only types that cannot
// run anything: everything else, such as a web page or an SVG, is text or can only be saved.
struct Look {
    std::string_view kind;  // image, video, audio, pdf or text; empty if it cannot be shown
    std::string_view type;
};
Look look(std::string_view name);

// Changes whenever the file does. Empty if there is no such file, or it is something else.
std::string mark(const std::filesystem::path& file);

// Sends a file, or the part the browser asks for: to go on with a download that broke off, or
// to skip ahead in a video. Without a file it answers with status 404 and an empty body.
struct How {
    std::string type = "application/octet-stream";
    std::string save_as;          // if empty, the browser may show it
    std::string cache = "no-store";
};
Reply file(const RequestHeader& req, const std::filesystem::path& file, const How& how);
bool from_the_start(const RequestHeader& req);  // rather than a later part

// Sends files as one zip, made while it is sent. They are not compressed, so its size is known
// from the start and photos and videos, which do not get smaller, cost no time.
struct Zipped {
    std::string name;  // inside the zip; ends in a slash for a folder
    std::filesystem::path file;
    std::uint64_t size = 0;
    std::int64_t modified = 0;
};
Reply zip(std::vector<Zipped> files, const std::string& save_as);

}  // namespace sending
