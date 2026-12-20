#include "files_api.h"

#include "api.h"
#include "crypto.h"

#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>

namespace fs = std::filesystem;
namespace http = boost::beast::http;
namespace json = boost::json;
using api::error;
using api::reply;

namespace {

constexpr std::uintmax_t kKeepFree = 2ull << 30;  // the rest of the machine needs some disk too
constexpr std::string_view kPartial = ".uploading-";

std::optional<std::string> percent_decode(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out.push_back(text[i]);
            continue;
        }
        unsigned value = 0;
        if (i + 2 >= text.size()) return std::nullopt;
        const auto [end, failed] = std::from_chars(&text[i + 1], &text[i + 1] + 2, value, 16);
        if (failed != std::errc{} || end != &text[i + 1] + 2) return std::nullopt;
        out.push_back(static_cast<char>(value));
        i += 2;
    }
    return out;
}

std::string percent_encode(std::string_view text) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out += {'%', digits[c >> 4], digits[c & 15]};
        }
    }
    return out;
}

// Also rules out "." and "..".
bool allowed_name(const std::string& name) {
    if (name.empty() || name.size() > 255 || name.starts_with('.')) return false;
    if (std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < ' ' || c == 127 || c == '/'; }))
        return false;
    boost::system::error_code not_utf8;  // the JSON parser checks it
    json::parse(json::serialize(json::value(name)), not_utf8);
    return !not_utf8;
}

bool is_folder(const fs::path& path) {
    std::error_code ignored;
    return fs::symlink_status(path, ignored).type() == fs::file_type::directory;
}

bool is_file(const fs::path& path) {
    std::error_code ignored;
    return fs::symlink_status(path, ignored).type() == fs::file_type::regular;
}

// Fails if the new name is taken, unlike an ordinary rename, which replaces.
std::error_code rename_to_free_name(const fs::path& from, const fs::path& to) {
#ifdef __APPLE__
    const int result = renamex_np(from.c_str(), to.c_str(), RENAME_EXCL);
#else
    const int result = renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE);
#endif
    return result == 0 ? std::error_code{} : std::error_code(errno, std::generic_category());
}

Response not_found() { return error(http::status::not_found, "That file or folder does not exist."); }
Response sign_in() { return error(http::status::unauthorized, "Sign in first."); }
Response missing_header() { return error(http::status::forbidden, "Missing X-Site header."); }
Response no_room() { return error(http::status::insufficient_storage, "There is not enough free space on the server."); }
Response taken() { return error(http::status::conflict, "There is already something with that name."); }
Response bad_name() {
    return error(http::status::bad_request, "That name cannot be used, or the folder is gone. Names cannot start with a dot or contain a slash.");
}
Response not_allowed() { return error(http::status::forbidden, "The server is not allowed to change that."); }

}  // namespace

FilesApi::FilesApi(AccountsApi& accounts, fs::path root) : accounts_(accounts), root_(std::move(root)) {
    fs::create_directories(root_);
    // Left behind if the server was stopped during an upload.
    for (const auto& entry : fs::directory_iterator(root_))
        if (entry.path().filename().string().starts_with(kPartial)) fs::remove(entry.path());
}

Reply FilesApi::handle(const Request& req, std::string_view path) {
    const auto user = accounts_.signed_in_user(req);
    if (!user) return sign_in();
    const bool wants_folder = path.empty() || path.ends_with('/');
    const auto place = resolve(path);

    if (req.method() == http::verb::get) {
        if (!place) return not_found();
        if (wants_folder) return list(*place);
        return download(*place);
    }
    const bool deleting = req.method() == http::verb::delete_;
    if (!deleting && req.method() != http::verb::post) return error(http::status::not_found, "No such endpoint.");
    if (req["X-Site"] != "1") return missing_header();
    if (!place) return deleting ? not_found() : bad_name();
    if (*place == root_) return error(http::status::bad_request, "The top folder cannot be changed.");
    if (deleting) return wants_folder ? remove_folder(*place, *user) : remove(*place, *user);
    return wants_folder ? create_folder(*place, *user) : move(*place, req, *user);
}

std::variant<Response, Upload> FilesApi::upload(const RequestHeader& req, std::string_view path) {
    if (req["X-Site"] != "1") return missing_header();
    const auto user = accounts_.signed_in_user(req);
    if (!user) return sign_in();
    const auto target = path.ends_with('/') ? std::nullopt : resolve(path);
    if (!target || *target == root_) return bad_name();
    std::error_code ec;
    if (fs::symlink_status(*target, ec).type() != fs::file_type::not_found) return taken();

    std::uintmax_t size = 0;
    const std::string_view length = req[http::field::content_length];
    std::from_chars(length.data(), length.data() + length.size(), size);
    if (!room_for(size)) return no_room();

    // Written under a hidden name, which goes away whatever happens, and linked to its
    // real name once complete. Nobody ever sees half a file.
    const std::shared_ptr<const fs::path> partial(
        new fs::path(root_ / (std::string(kPartial) + crypto::random_hex(16))), [](const fs::path* file) {
            std::error_code ignored;
            fs::remove(*file, ignored);
            delete file;
        });
    return Upload{*partial, [this] { return room_for(0); }, [this, partial, target = *target, email = user->email] {
        std::error_code failed;
        fs::permissions(*partial, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::group_write);
        const auto bytes = fs::file_size(*partial);
        fs::create_hard_link(*partial, target, failed);  // unlike a rename, never replaces
        if (failed == std::errc::file_exists) return taken();
        if (failed == std::errc::no_such_file_or_directory) return not_found();
        if (failed) throw fs::filesystem_error("upload", target, failed);
        api::log("file uploaded: " + shown(target) + " (" + std::to_string(bytes) + " bytes) by " + email);
        return reply(http::status::created, {{"size", bytes}});
    }};
}

std::optional<fs::path> FilesApi::resolve(std::string_view path) const {
    fs::path place = root_;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto name = percent_decode(path.substr(0, slash));
        if (!name || !allowed_name(*name) || !is_folder(place)) return std::nullopt;
        place /= *name;
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return place;
}

bool FilesApi::room_for(std::uintmax_t bytes) const {
    std::error_code ec;
    const auto space = fs::space(root_, ec);
    return !ec && space.available > kKeepFree && space.available - kKeepFree >= bytes;
}

std::string FilesApi::shown(const fs::path& file) const {
    return json::serialize(json::value(file.lexically_relative(root_).string()));
}

Response FilesApi::list(const fs::path& folder) const {
    if (!is_folder(folder)) return not_found();
    std::error_code ec;
    json::array entries;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        struct stat info{};
        if (!allowed_name(name) || lstat(it->path().c_str(), &info) != 0) continue;
        if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) continue;
        entries.push_back({{"name", name},
                           {"folder", S_ISDIR(info.st_mode)},
                           {"size", static_cast<std::int64_t>(info.st_size)},
                           {"modified", static_cast<std::int64_t>(info.st_mtime)}});
    }
    if (ec) return error(http::status::forbidden, "The server is not allowed to read that folder.");
    return reply(http::status::ok, {{"entries", std::move(entries)}});
}

Reply FilesApi::download(const fs::path& file) const {
    if (!is_file(file)) return not_found();
    FileResponse res{http::status::ok, 11};
    boost::beast::error_code ec;
    res.body().open(file.c_str(), boost::beast::file_mode::scan, ec);
    if (ec) return error(http::status::forbidden, "The server is not allowed to read that file.");
    // Always saved, never shown: an uploaded web page must not run as part of this site.
    res.set(http::field::content_type, "application/octet-stream");
    res.set(http::field::content_disposition, "attachment; filename*=UTF-8''" + percent_encode(file.filename().string()));
    res.set(http::field::cache_control, "no-store");
    res.content_length(res.body().size());
    return res;
}

Response FilesApi::create_folder(const fs::path& folder, const User& user) const {
    std::error_code ec;
    if (!fs::create_directory(folder, ec)) {
        if (!ec || ec == std::errc::file_exists) return taken();
        if (ec == std::errc::no_such_file_or_directory) return bad_name();
        return not_allowed();
    }
    api::log("folder created: " + shown(folder) + " by " + user.email);
    return reply(http::status::created, {{"ok", true}});
}

Response FilesApi::move(const fs::path& from, const Request& req, const User& user) const {
    boost::system::error_code not_json;
    const auto body = json::parse(req.body(), not_json);
    const auto* to_text = !not_json && body.is_object() ? body.get_object().if_contains("to") : nullptr;
    if (!to_text || !to_text->is_string()) return error(http::status::bad_request, "Missing field: to");
    const auto to = resolve(to_text->get_string());
    if (!to || *to == root_) return bad_name();
    if (!is_file(from) && !is_folder(from)) return not_found();

    if (const auto ec = rename_to_free_name(from, *to)) {
        if (ec == std::errc::file_exists || ec == std::errc::directory_not_empty) return taken();
        if (ec == std::errc::invalid_argument)
            return error(http::status::bad_request, "A folder cannot be moved into itself.");
        if (ec == std::errc::no_such_file_or_directory) return not_found();
        if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) return not_allowed();
        throw fs::filesystem_error("move", from, *to, ec);
    }
    api::log("moved: " + shown(from) + " to " + shown(*to) + " by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}

Response FilesApi::remove(const fs::path& file, const User& user) const {
    if (!is_file(file)) return not_found();
    std::error_code ec;
    if (!fs::remove(file, ec) && !ec) return not_found();
    if (ec) return not_allowed();
    api::log("file deleted: " + shown(file) + " by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}

Response FilesApi::remove_folder(const fs::path& folder, const User& user) const {
    if (!is_folder(folder)) return not_found();
    std::error_code ec;
    const auto removed = fs::remove_all(folder, ec);  // removes links inside, never what they point to
    if (ec) {
        api::log("folder partly deleted: " + shown(folder) + " by " + user.email);
        return error(http::status::forbidden, "Some of that folder could not be deleted.");
    }
    api::log("folder deleted: " + shown(folder) + " with " + std::to_string(removed - 1) + " items by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}
