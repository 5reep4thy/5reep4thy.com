#include "accounts.h"
#include "accounts_api.h"
#include "admin_api.h"
#include "api.h"
#include "chat.h"
#include "crypto.h"
#include "files_api.h"
#include "moon.h"
#include "photos_api.h"
#include "releases.h"
#include "server.h"
#include "static_files.h"
#include "store.h"

#include <boost/asio/signal_set.hpp>

#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace http = boost::beast::http;

namespace {

std::string env(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value && *value ? value : fallback;
}

std::uint16_t env_port(const char* name, const char* fallback) {
    const auto text = env(name, fallback);
    char* end = nullptr;
    const long port = std::strtol(text.c_str(), &end, 10);
    if (*end != '\0' || port < 1 || port > 65535)
        throw std::runtime_error(std::string(name) + " is not a valid port: " + text);
    return static_cast<std::uint16_t>(port);
}

void add_security_headers(const RequestHeader& req, ResponseHeader& res) {
    // Pictures, sound and videos come from the shared folder.
    res.set("Content-Security-Policy",
            // The game compiles WebAssembly, which this allows without allowing eval.
            "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self'; img-src 'self' data:; "
            "media-src 'self'; font-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; "
            "frame-ancestors 'none'");
    res.set("X-Content-Type-Options", "nosniff");
    res.set("Referrer-Policy", "no-referrer");
    res.set("Cross-Origin-Opener-Policy", "same-origin");
    res.set("Cross-Origin-Resource-Policy", "same-origin");
    // With the opener policy above, lets the game use several processor cores.
    res.set("Cross-Origin-Embedder-Policy", "require-corp");
    if (!is_local_request(req))
        res.set("Strict-Transport-Security", "max-age=31536000");
}

int serve(Store& store, const fs::path& data) {
    const auto bind = env("SITE_BIND", "127.0.0.1");
    const auto port = env_port("SITE_PORT", "8080");
    const auto signup = env("SITE_SIGNUP", "closed");
    if (signup != "open" && signup != "closed")
        throw std::runtime_error("SITE_SIGNUP must be open or closed");

    const StaticFiles pages(env("SITE_WEB", "web"));
    std::optional<GoogleSignIn::Settings> google;
    const auto google_id = env("SITE_GOOGLE_ID", ""), google_secret = env("SITE_GOOGLE_SECRET", "");
    if (google_id.empty() != google_secret.empty())
        throw std::runtime_error("set both SITE_GOOGLE_ID and SITE_GOOGLE_SECRET, or neither");
    if (!google_id.empty()) {
        google = {google_id, google_secret, env("SITE_ORIGIN", ("http://localhost:" + std::to_string(port)).c_str())};
        if (std::getenv("SITE_GOOGLE_TEST_PORT")) google->test_port = env_port("SITE_GOOGLE_TEST_PORT", "");
    }
    const auto passwords = env("SITE_PASSWORD_LOGIN", "on");
    if (passwords != "on" && passwords != "off")
        throw std::runtime_error("SITE_PASSWORD_LOGIN must be on or off");
    if (passwords == "off" && !google)
        throw std::runtime_error("SITE_PASSWORD_LOGIN=off needs Google sign-in, or nobody could sign in");
    const auto root_text = env("SITE_ROOT_ADMIN", "");
    const auto root = root_text.empty() ? "" : accounts::normalize_email(root_text).value_or("");
    if (root.empty() != root_text.empty()) throw std::runtime_error("SITE_ROOT_ADMIN is not a valid email address: " + root_text);
    AccountsApi accounts(store, signup == "open", passwords == "on", std::move(google), root, env("SITE_ORIGIN", ""));
    const fs::path shared = env("SITE_FILES", (data / "files").c_str());
    FilesApi files(accounts, store, shared, env("SITE_ORIGIN", ""));
    std::optional<PhotosApi::Settings> photo_server;
    if (const auto file = env("SITE_PHOTOS_SWITCH", ""); !file.empty())
        photo_server = {file, env("SITE_PHOTOS_URL", "http://localhost:2283"), env_port("SITE_PHOTOS_PORT", "2283")};
    PhotosApi photos(accounts, std::move(photo_server));
    const Releases releases(env("SITE_RELEASES", (data / "releases").c_str()));

    const int threads = static_cast<int>(std::max(6u, std::thread::hardware_concurrency()));
    boost::asio::io_context io(threads);
    Moon moon(io, accounts, store);
    Chat chat(env("SITE_CHAT_KEY", ""), accounts, data / "chat-switch");
    AdminApi admin(accounts, store, shared, [&] { return moon.online(); });
    constexpr std::string_view files_prefix = "/api/files/";
    constexpr std::string_view shares_prefix = "/api/shares", shared_prefix = "/api/shared/";
    constexpr std::string_view admin_prefix = "/api/admin/";
    constexpr std::string_view downloads_prefix = "/downloads/";
    const auto path_of = [](const RequestHeader& req) {
        const std::string_view target = req.target();
        return target.substr(0, target.find('?'));
    };
    Handlers handlers;
    handlers.add_headers = add_security_headers;
    handlers.handle = [&](const Request& req) -> Reply {
        const auto path = path_of(req);
        if (path.starts_with(files_prefix)) return files.handle(req, path.substr(files_prefix.size()));
        if (path == shares_prefix || path == "/api/shares/end") return files.shares(req, path.substr(shares_prefix.size()));
        if (path.starts_with(shared_prefix)) return files.shared(req, path.substr(shared_prefix.size()));
        if (path.starts_with(admin_prefix)) return admin.handle(req, path.substr(admin_prefix.size()));
        if (path == "/api/photos") return photos.handle(req);
        if (path == "/api/chat/switch") return chat.handle_switch(req);
        if (path == "/api/moon") return moon.handle(req);
        if (path == "/api/moon/board") return moon.board(req);
        if (path == "/api/releases") return releases.list(req);
        if (path.starts_with(downloads_prefix)) return releases.download(req, path.substr(downloads_prefix.size()));
        if (path.starts_with("/api/")) return accounts.handle(req, path.substr(5));
        return pages.handle(req, path);
    };
    handlers.upload = [&](const RequestHeader& req) -> std::variant<Response, Upload> {
        const auto path = path_of(req);
        if (path.starts_with(files_prefix)) return files.upload(req, path.substr(files_prefix.size()));
        return api::error(http::status::not_found, "No such endpoint.");
    };
    handlers.socket = [&](const RequestHeader& req) -> std::variant<Response, SocketEvents> {
        if (path_of(req) == "/api/moon/play") return moon.join(req);
        if (path_of(req) == "/api/chat") return chat.join(req);
        return api::error(http::status::not_found, "No such endpoint.");
    };
    listen(io, bind, port, std::move(handlers));

    boost::asio::signal_set signals(io, SIGINT, SIGTERM);
    signals.async_wait([&](auto, auto) { io.stop(); });
    std::cout << "Serving http://" << bind << ':' << port << "  (public sign-up: " << signup << ")\n" << std::flush;

    std::vector<std::thread> pool;
    for (int i = 1; i < threads; ++i) pool.emplace_back([&] { io.run(); });
    io.run();
    for (auto& thread : pool) thread.join();
    return 0;
}

std::string prompt_hidden(const char* prompt) {
    std::cout << prompt << std::flush;
    termios before{};
    const bool terminal = tcgetattr(STDIN_FILENO, &before) == 0;
    if (terminal) {
        termios hidden = before;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
    std::string line;
    std::getline(std::cin, line);
    if (terminal) tcsetattr(STDIN_FILENO, TCSAFLUSH, &before);
    std::cout << '\n';
    return line;
}

User find_user(Store& store, const std::string& text) {
    const auto email = accounts::normalize_email(text);
    const auto user = email ? store.user_by_email(*email) : std::nullopt;
    if (!user) throw std::runtime_error("no account for " + text);
    return *user;
}

int list_users(Store& store) {
    for (const auto& user : store.users()) {
        const std::time_t created = user.created_at;
        std::cout << std::put_time(std::localtime(&created), "%Y-%m-%d") << "  " << user.email
                  << "  (Google sign-in: " << user.google << ")" << (user.admin ? "  admin" : "") << "\n";
    }
    return 0;
}

// Asks for a new password twice and returns its hash.
std::string prompt_new_password(const std::string& email) {
    const auto password = prompt_hidden("New password: ");
    if (const auto problem = accounts::password_problem(password, email); !problem.empty())
        throw std::runtime_error(problem);
    if (prompt_hidden("Repeat it: ") != password) throw std::runtime_error("the passwords do not match");
    return crypto::hash_password(password);
}

int add_user(Store& store, const std::string& text) {
    const auto email = accounts::normalize_email(text);
    if (!email) throw std::runtime_error("not a valid email address: " + text);
    if (store.user_by_email(*email) || !store.create_user(*email, prompt_new_password(*email), true))
        throw std::runtime_error(*email + " already has an account");
    std::cout << "Added " << *email << ". They can change the password after signing in.\n";
    return 0;
}

int set_password(Store& store, const std::string& email) {
    const auto user = find_user(store, email);
    if (!store.set_password(user, prompt_new_password(user.email)))
        throw std::runtime_error("the password was changed by someone else just now; try again");
    std::cout << "Password changed. " << user.email << " is signed out everywhere.\n";
    return 0;
}

int set_admin(Store& store, const std::string& email, bool admin) {
    const auto user = find_user(store, email);
    store.set_admin(user.id, admin);
    std::cout << user.email << (admin ? " is now an admin.\n" : " is no longer an admin.\n");
    return 0;
}

constexpr auto kUsage =
    "Usage: 5reep4thy-com-backend [COMMAND]\n"
    "  (no command)          run the server\n"
    "  users                 list accounts, and whether each can sign in with Google\n"
    "  add-user EMAIL        create an account\n"
    "  set-password EMAIL    reset a forgotten password\n"
    "  delete-user EMAIL     delete an account\n"
    "  make-admin EMAIL      let an account switch the photo and chat servers on and off\n"
    "  remove-admin EMAIL    undo that\n";

}  // namespace

int main(int argc, char** argv) try {
    umask(077);  // the database must be readable by this user only
    const std::vector<std::string> args(argv + 1, argv + argc);
    const bool known = args.empty() || (args.size() == 1 && args[0] == "users") ||
                       (args.size() == 2 && (args[0] == "add-user" || args[0] == "set-password" || args[0] == "delete-user" ||
                                             args[0] == "make-admin" || args[0] == "remove-admin"));
    if (!known) {
        std::cerr << kUsage;
        return 2;
    }

    const fs::path data = env("SITE_DATA", "data");
    fs::create_directories(data);
    Store store(data / "accounts.db");

    if (args.empty()) return serve(store, data);
    if (args[0] == "users") return list_users(store);
    if (args[0] == "add-user") return add_user(store, args[1]);
    if (args[0] == "set-password") return set_password(store, args[1]);
    if (args[0] == "make-admin" || args[0] == "remove-admin")
        return set_admin(store, args[1], args[0] == "make-admin");
    const auto user = find_user(store, args[1]);
    store.delete_user(user.id);
    std::cout << "Deleted " << user.email << ".\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << '\n';
    return 1;
}
