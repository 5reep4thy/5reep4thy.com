#include "static_files.h"

#include "crypto.h"

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace fs = std::filesystem;
namespace http = boost::beast::http;

namespace {

std::string mime_type(const fs::path& file) {
    static const std::unordered_map<std::string, std::string> types = {
        {".html", "text/html; charset=utf-8"}, {".css", "text/css; charset=utf-8"},
        {".js", "text/javascript; charset=utf-8"}, {".wasm", "application/wasm"}, {".json", "application/json"},
        {".svg", "image/svg+xml"}, {".png", "image/png"}, {".jpg", "image/jpeg"},
        {".webp", "image/webp"}, {".ico", "image/x-icon"}, {".woff2", "font/woff2"},
        {".txt", "text/plain; charset=utf-8"}, {".pdf", "application/pdf"}};
    const auto it = types.find(file.extension().string());
    return it == types.end() ? "application/octet-stream" : it->second;
}

}  // namespace

StaticFiles::StaticFiles(const fs::path& root) {
    if (!fs::is_directory(root)) throw std::runtime_error("no web directory at " + root.string());
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || entry.path().filename().string().starts_with('.')) continue;
        std::ifstream in(entry.path(), std::ios::binary);
        File file;
        file.body.assign(std::istreambuf_iterator<char>(in), {});
        file.type = mime_type(entry.path());
        file.etag = '"' + crypto::sha256_hex(file.body).substr(0, 32) + '"';

        std::string url = "/" + fs::relative(entry.path(), root).generic_string();
        if (url.ends_with("/index.html")) url.resize(url.size() - std::string_view("index.html").size());
        files_.emplace(std::move(url), std::move(file));
    }
}

Response StaticFiles::not_found() const {
    Response res{http::status::not_found, 11};
    const auto it = files_.find("/404.html");
    res.set(http::field::content_type, "text/html; charset=utf-8");
    res.body() = it == files_.end() ? "Not found" : it->second.body;
    return res;
}

Response StaticFiles::handle(const Request& req, std::string_view path) const {
    if (req.method() != http::verb::get && req.method() != http::verb::head) {
        Response res{http::status::method_not_allowed, 11};
        res.set(http::field::allow, "GET, HEAD");
        return res;
    }
    const auto it = files_.find(std::string(path));
    if (it == files_.end()) {
        if (files_.contains(std::string(path) + "/")) {
            Response res{http::status::moved_permanently, 11};
            res.set(http::field::location, std::string(path) + "/");
            return res;
        }
        return not_found();
    }
    const File& file = it->second;
    Response res{http::status::ok, 11};
    res.set(http::field::etag, file.etag);
    res.set(http::field::cache_control, "no-cache");
    if (req[http::field::if_none_match] == file.etag) {
        res.result(http::status::not_modified);
        return res;
    }
    res.set(http::field::content_type, file.type);
    res.body() = file.body;
    return res;
}
