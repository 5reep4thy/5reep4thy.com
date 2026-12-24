#include "releases.h"

#include "api.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

namespace fs = std::filesystem;
namespace http = boost::beast::http;
namespace json = boost::json;

namespace {

// These names go into addresses as they are. Also rules out "." and "..".
bool plain_name(std::string_view name) {
    return !name.empty() && name.size() <= 100 && name.front() != '.' &&
           std::all_of(name.begin(), name.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '.' || c == '-' || c == '_';
           });
}

bool is_a(const fs::path& path, fs::file_type type) {
    std::error_code ignored;
    return fs::symlink_status(path, ignored).type() == type;
}

std::vector<std::string> folders_in(const fs::path& folder) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        auto name = it->path().filename().string();
        if (plain_name(name) && is_a(it->path(), fs::file_type::directory)) names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::optional<json::object> read_object(const fs::path& file) {
    if (!is_a(file, fs::file_type::regular)) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(in), {});
    boost::system::error_code not_json;
    auto value = json::parse(text, not_json);
    if (not_json || !value.is_object()) {
        std::cerr << "error: not a JSON object: " << file << '\n';
        return std::nullopt;
    }
    return std::move(value.get_object());
}

std::int64_t code_of(const json::value& release) {
    const auto* code = release.get_object().if_contains("code");
    return code && code->is_int64() ? code->get_int64() : 0;
}

bool reading(const Request& req) {
    return req.method() == http::verb::get || req.method() == http::verb::head;
}

Response read_only() {
    auto res = api::error(http::status::method_not_allowed, "Releases can only be read.");
    res.set(http::field::allow, "GET, HEAD");
    return res;
}

}  // namespace

Releases::Releases(fs::path root) : root_(std::move(root)) {}

std::optional<json::object> Releases::release(const std::string& app, const std::string& version) const {
    const auto folder = root_ / app / version;
    if (!is_a(root_ / app, fs::file_type::directory) || !is_a(folder, fs::file_type::directory)) return std::nullopt;
    auto details = read_object(folder / "release.json");
    if (!details) return std::nullopt;
    const auto* file = details->if_contains("file");
    if (!file || !file->is_string() || !plain_name(file->get_string())) return std::nullopt;
    const auto path = folder / std::string(file->get_string());
    std::error_code ec;
    const auto size = is_a(path, fs::file_type::regular) ? fs::file_size(path, ec) : 0;
    if (ec || size == 0) return std::nullopt;
    (*details)["version"] = version;
    (*details)["size"] = size;
    return details;
}

Response Releases::list(const Request& req) const {
    if (!reading(req)) return read_only();
    json::array apps;
    for (const auto& id : folders_in(root_)) {
        auto app = read_object(root_ / id / "app.json");
        if (!app) continue;
        json::array releases;
        for (const auto& version : folders_in(root_ / id))
            if (auto details = release(id, version)) releases.push_back(std::move(*details));
        if (releases.empty()) continue;
        std::stable_sort(releases.begin(), releases.end(),
                         [](const json::value& a, const json::value& b) { return code_of(a) > code_of(b); });
        (*app)["id"] = id;
        (*app)["releases"] = std::move(releases);
        apps.push_back(std::move(*app));
    }
    return api::reply(http::status::ok, {{"apps", std::move(apps)}});
}

Reply Releases::download(const Request& req, std::string_view path) const {
    if (!reading(req)) return read_only();
    const auto missing = [] { return api::error(http::status::not_found, "There is no such release."); };
    const auto first = path.find('/');
    const auto second = first == std::string_view::npos ? first : path.find('/', first + 1);
    if (second == std::string_view::npos) return missing();
    const std::string app(path.substr(0, first)), version(path.substr(first + 1, second - first - 1));
    const std::string file(path.substr(second + 1));
    if (!plain_name(app) || !plain_name(version)) return missing();
    const auto details = release(app, version);
    if (!details || details->at("file").get_string() != file) return missing();

    FileResponse res{http::status::ok, 11};
    boost::beast::error_code ec;
    res.body().open((root_ / app / version / file).c_str(), boost::beast::file_mode::scan, ec);
    if (ec) return missing();
    // Phones offer to install a file only if it has this type.
    res.set(http::field::content_type,
            file.ends_with(".apk") ? "application/vnd.android.package-archive" : "application/octet-stream");
    res.set(http::field::content_disposition, "attachment; filename=\"" + file + '"');
    res.set(http::field::cache_control, "no-cache");
    res.content_length(res.body().size());
    return res;
}
