#include "files_api.h"

#include "api.h"
#include "crypto.h"
#include "sending.h"

#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;
namespace http = boost::beast::http;
namespace json = boost::json;
using api::error;
using api::percent_decode;
using api::percent_encode;
using api::reply;

namespace {

constexpr std::uintmax_t kKeepFree = 2ull << 30;  // the rest of the machine needs some disk too
constexpr std::string_view kPartial = ".uploading-";
constexpr std::size_t kMostFound = 200;
constexpr int kMostSearched = 200'000;     // files and folders, in one search
constexpr std::size_t kMostZipped = 50'000;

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

// Capital letters of plain ASCII count as small ones.
std::string small(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return text;
}

// What a list says about a file or folder. Nothing for anything else, such as a link.
std::optional<json::object> describe(const fs::path& path) {
    const auto name = path.filename().string();
    struct stat info{};
    if (!allowed_name(name) || lstat(path.c_str(), &info) != 0) return std::nullopt;
    if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) return std::nullopt;
    json::object out{{"name", name},
                     {"folder", S_ISDIR(info.st_mode)},
                     {"size", static_cast<std::int64_t>(info.st_size)},
                     {"modified", static_cast<std::int64_t>(info.st_mtime)}};
    if (const auto look = sending::look(name); S_ISREG(info.st_mode) && !look.kind.empty()) out["kind"] = look.kind;
    return out;
}

Response not_found() { return error(http::status::not_found, "That file or folder does not exist."); }
Response sign_in(const RequestHeader& req) {
    // Opening the page signed out only reads. Trying to change something takes more than that.
    if (req.method() != http::verb::get && req.method() != http::verb::head)
        api::alert("file change refused: not signed in, from " + api::visitor(req));
    return error(http::status::unauthorized, "Sign in first.");
}
Response missing_header() { return error(http::status::forbidden, "Missing X-Site header."); }
Response no_room() { return error(http::status::insufficient_storage, "There is not enough free space on the server."); }
Response taken() { return error(http::status::conflict, "There is already something with that name."); }
Response bad_name() {
    return error(http::status::bad_request, "That name cannot be used, or the folder is gone. Names cannot start with a dot or contain a slash.");
}
Response not_allowed() { return error(http::status::forbidden, "The server is not allowed to change that."); }

}  // namespace

FilesApi::FilesApi(AccountsApi& accounts, Store& store, fs::path root, std::string origin)
    : accounts_(accounts), store_(store), root_(std::move(root)), origin_(std::move(origin)) {
    fs::create_directories(root_);
    // Left behind if the server was stopped during an upload.
    for (const auto& entry : fs::directory_iterator(root_))
        if (entry.path().filename().string().starts_with(kPartial)) fs::remove(entry.path());
}

Reply FilesApi::handle(const Request& req, std::string_view path) {
    const auto user = accounts_.signed_in_user(req);
    if (!user) return sign_in(req);
    const bool wants_folder = path.empty() || path.ends_with('/');
    const auto place = resolve(path);

    if (req.method() == http::verb::get) {
        if (!place) return not_found();
        if (!wants_folder) return send(req, *place);
        if (api::has_query(req.target(), "zip")) return zip(*place, *user);
        if (const auto words = api::query_field(req.target(), "search"); !words.empty()) return search(*place, words);
        return list(*place);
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
    if (!user) return sign_in(req);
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

std::string FilesApi::inside(const fs::path& file) const { return file.lexically_relative(root_).string(); }
std::string FilesApi::shown(const fs::path& file) const { return json::serialize(json::value(inside(file))); }

Response FilesApi::list(const fs::path& folder) const {
    if (!is_folder(folder)) return not_found();
    std::error_code ec;
    json::array entries;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (auto entry = describe(it->path())) entries.push_back(std::move(*entry));
    }
    if (ec) return error(http::status::forbidden, "The server is not allowed to read that folder.");
    return reply(http::status::ok, {{"entries", std::move(entries)}});
}

Response FilesApi::search(const fs::path& folder, std::string_view text) const {
    if (!is_folder(folder)) return not_found();
    std::vector<std::string> words;
    std::istringstream all(small(std::string(text.substr(0, 200))));
    for (std::string word; all >> word;) words.push_back(word);
    if (words.empty()) return error(http::status::bad_request, "Type what to search for.");
    json::array found;
    int looked = 0;
    std::error_code ec;
    // Does not follow links. Folders it may not read are left out.
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (++looked > kMostSearched) break;
        if (!allowed_name(name)) {
            it.disable_recursion_pending();
            continue;
        }
        const auto plain = small(name);
        if (!std::all_of(words.begin(), words.end(), [&](const auto& word) { return plain.find(word) != std::string::npos; })) continue;
        auto entry = describe(it->path());
        if (!entry) continue;
        if (found.size() == kMostFound) break;
        (*entry)["path"] = inside(it->path());
        found.push_back(std::move(*entry));
    }
    return reply(http::status::ok, {{"entries", std::move(found)}, {"more", it != end}});
}

Reply FilesApi::zip(const fs::path& folder, const User& user) const {
    if (!is_folder(folder)) return not_found();
    const auto top = folder == root_ ? std::string("All files") : folder.filename().string();
    std::vector<sending::Zipped> files{{top + '/', folder, 0, std::time(nullptr)}};
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        struct stat info{};
        const bool known = allowed_name(it->path().filename().string()) && lstat(it->path().c_str(), &info) == 0;
        if (!known || !S_ISDIR(info.st_mode)) it.disable_recursion_pending();
        if (!known || (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode))) continue;
        const bool inner = S_ISDIR(info.st_mode);
        files.push_back({top + '/' + it->path().lexically_relative(folder).string() + (inner ? "/" : ""), it->path(),
                         inner ? 0 : static_cast<std::uint64_t>(info.st_size), static_cast<std::int64_t>(info.st_mtime)});
        if (files.size() > kMostZipped) return error(http::status::bad_request, "That folder has too many files for one download. Download the folders inside it one by one.");
    }
    if (ec) return error(http::status::forbidden, "The server is not allowed to read all of that folder.");
    api::log("folder downloaded: " + shown(folder) + " with " + std::to_string(files.size() - 1) + " items by " + user.email);
    return sending::zip(std::move(files), top + ".zip");
}

Reply FilesApi::send(const Request& req, const fs::path& file) const {
    const auto look = sending::look(file.filename().string());
    const bool view = api::has_query(req.target(), "view");
    if (view && look.kind.empty()) return error(http::status::bad_request, "That kind of file can only be downloaded.");
    // Saved, unless it is of a kind that cannot run anything: an uploaded web page must not run
    // as part of this site.
    sending::How how;
    if (view) how.type = look.type;
    else how.save_as = file.filename().string();
    auto res = sending::file(req, file, how);
    const auto* failed = std::get_if<Response>(&res);
    return failed && failed->result() == http::status::not_found ? not_found() : std::move(res);
}

Response FilesApi::shares(const Request& req, std::string_view path) {
    const bool changing = req.method() == http::verb::post;
    if (changing && req["X-Site"] != "1") return missing_header();
    const auto user = accounts_.signed_in_user(req);
    if (!user) return sign_in(req);
    if (path.empty() && changing) return share(req, *user);
    if (path.empty() && req.method() == http::verb::get) {
        json::array links;
        for (const auto& link : store_.shares())
            links.push_back({{"id", link.id}, {"path", link.path}, {"mine", link.user_id == user->id},
                             {"createdAt", link.created_at}, {"expiresAt", link.expires_at}});
        return reply(http::status::ok, {{"links", std::move(links)}});
    }
    if (path == "/end" && changing) {
        boost::system::error_code not_json;
        const auto body = json::parse(req.body(), not_json);
        const auto* id = not_json || !body.is_object() ? nullptr : body.get_object().if_contains("id");
        if (!id || !id->is_string()) return error(http::status::bad_request, "Missing field: id");
        if (!store_.delete_share(std::string(id->get_string()))) return error(http::status::not_found, "That link has already ended.");
        api::log("link to a file ended by " + user->email);
        return reply(http::status::ok, {{"ok", true}});
    }
    return error(http::status::not_found, "No such endpoint.");
}

Response FilesApi::share(const Request& req, const User& user) {
    boost::system::error_code not_json;
    const auto body = json::parse(req.body(), not_json);
    const auto* fields = not_json ? nullptr : body.if_object();
    const auto* path = fields ? fields->if_contains("path") : nullptr;
    const auto* days = fields ? fields->if_contains("days") : nullptr;
    if (!path || !path->is_string() || !days || !days->is_int64()) return error(http::status::bad_request, "Missing field: path or days");
    if (days->get_int64() < 1 || days->get_int64() > 30) return error(http::status::bad_request, "A link can last 1 to 30 days.");
    const auto file = resolve(path->get_string());
    const auto mark = file ? sending::mark(*file) : std::string();
    if (mark.empty()) return not_found();
    const auto token = crypto::random_hex(16);
    const std::int64_t until = std::time(nullptr) + days->get_int64() * 24 * 3600;
    if (!store_.add_share(crypto::sha256_hex(token), {{}, inside(*file), mark, user.id, 0, until}))
        return error(http::status::conflict, "There are too many links already. End some of them first.");
    api::log("file shared for " + std::to_string(days->get_int64()) + " days: " + shown(*file) + " by " + user.email);
    return reply(http::status::created, {{"token", token}, {"origin", origin_}, {"expiresAt", until}});
}

Reply FilesApi::shared(const Request& req, std::string_view path) {
    if (req.method() != http::verb::get && req.method() != http::verb::head) return error(http::status::not_found, "No such endpoint.");
    const auto slash = path.find('/');
    const auto token = path.substr(0, slash), rest = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    const auto gone = [] { return error(http::status::not_found, "This link does not work. It may have expired, or the file was removed."); };
    const auto link = token.size() == 32 ? store_.share(crypto::sha256_hex(std::string(token))) : std::nullopt;
    if (!link) return gone();
    // Checked again on the way, as the path could lead through something that has since become a link.
    std::string encoded;
    for (std::string_view left = link->path; !left.empty();) {
        const auto end = left.find('/');
        encoded += (encoded.empty() ? "" : "/") + api::percent_encode(left.substr(0, end));
        left = end == std::string_view::npos ? std::string_view{} : left.substr(end + 1);
    }
    const auto file = resolve(encoded);
    if (!file || sending::mark(*file) != link->mark) return gone();
    if (rest == "file") {
        if (sending::from_the_start(req) && !api::has_query(req.target(), "view")) api::log("shared file downloaded: " + shown(*file) + " from " + api::visitor(req));
        return send(req, *file);
    }
    if (!rest.empty()) return gone();
    auto about = describe(*file);
    if (!about) return gone();
    (*about)["expiresAt"] = link->expires_at;
    return reply(http::status::ok, *about);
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
    store_.move_shares(inside(from), inside(*to));
    api::log("moved: " + shown(from) + " to " + shown(*to) + " by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}

Response FilesApi::remove(const fs::path& file, const User& user) const {
    if (!is_file(file)) return not_found();
    std::error_code ec;
    if (!fs::remove(file, ec) && !ec) return not_found();
    if (ec) return not_allowed();
    store_.delete_shares(inside(file));
    api::log("file deleted: " + shown(file) + " by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}

Response FilesApi::remove_folder(const fs::path& folder, const User& user) const {
    if (!is_folder(folder)) return not_found();
    std::error_code ec;
    const auto removed = fs::remove_all(folder, ec);  // removes links inside, never what they point to
    store_.delete_shares(inside(folder));
    if (ec) {
        api::log("folder partly deleted: " + shown(folder) + " by " + user.email);
        return error(http::status::forbidden, "Some of that folder could not be deleted.");
    }
    api::log("folder deleted: " + shown(folder) + " with " + std::to_string(removed - 1) + " items by " + user.email);
    return reply(http::status::ok, {{"ok", true}});
}
