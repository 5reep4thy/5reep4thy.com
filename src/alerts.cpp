// Emails the owner when something on this machine needs attention. It reads the systemd
// journal, so it notices a website that crashed as well as what the website reports, and
// the mail password stays out of the program that faces the internet.
//   5reep4thy-com-alerts        watch the journal
//   5reep4thy-com-alerts test   send a test email
// ALERTS_MAIL names a curl configuration file with the mail server, password and
// addresses; deploy/alerts-setup.sh writes it. ALERTS_STATE is a folder to remember the
// place in the journal, so that nothing is missed or repeated after a restart.
#include <boost/json.hpp>

#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

extern char** environ;

namespace fs = std::filesystem;
namespace json = boost::json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

constexpr std::string_view kWebsite = "5reep4thy-com-backend.service";
constexpr std::size_t kMaxKinds = 50;  // in one email
constexpr std::size_t kMaxText = 300;

std::chrono::seconds seconds_from(const char* name, long fallback) {
    const char* value = std::getenv(name);
    return std::chrono::seconds(value ? std::atol(value) : fallback);
}

struct Entry {
    std::string message, unit, program, transport, boot, cursor;
    int level = 6;
    bool from_systemd = false;
    std::time_t time = 0;
};

// Much of this text is written by strangers, such as the names they try over SSH.
std::string clean(std::string text) {
    if (text.size() > kMaxText) text = text.substr(0, kMaxText) + "...";
    std::replace_if(text.begin(), text.end(), [](unsigned char c) { return c < ' ' || c >= 127; }, '?');
    return text;
}

std::optional<Entry> parse(const std::string& line) {
    boost::system::error_code failed;
    const auto value = json::parse(line, failed);
    if (failed || !value.is_object()) return std::nullopt;
    const auto field = [&](std::string_view name) -> std::string {
        const auto* found = value.get_object().if_contains(name);
        if (!found) return {};
        if (found->is_string()) return std::string(found->get_string());
        std::string bytes;  // the journal gives text that is not valid UTF-8 as numbers
        if (found->is_array())
            for (const auto& byte : found->get_array())
                bytes += byte.is_int64() ? static_cast<char>(byte.get_int64()) : '?';
        return bytes;
    };
    Entry entry{field("MESSAGE"), field("_SYSTEMD_UNIT"), field("SYSLOG_IDENTIFIER"), field("_TRANSPORT"),
                field("_BOOT_ID"), field("__CURSOR")};
    if (entry.cursor.empty()) return std::nullopt;
    if (const auto level = field("PRIORITY"); !level.empty()) entry.level = std::atoi(level.c_str());
    entry.from_systemd = field("_PID") == "1";
    entry.time = static_cast<std::time_t>(std::atoll(field("__REALTIME_TIMESTAMP").c_str()) / 1'000'000);
    return entry;
}

// What to call an entry in the email, or nothing if it is not worth one.
std::optional<std::string> reason(const Entry& e) {
    static const std::regex ssh(
        "^(Failed |Invalid user |error: maximum authentication attempts|"
        "(Connection (closed|reset) by|Disconnected from) authenticating user )");
    static const std::regex sudo("incorrect password attempt|NOT in sudoers|command not allowed");
    static const std::regex other_login("^pam_unix\\((?!sudo|sshd)[^)]*:auth\\): authentication failure");
    static const std::regex kernel("Out of memory: Killed process|I/O error|BTRFS (error|critical)|EXT4-fs error|critical temperature");
    const auto has = [&](const std::regex& pattern) { return std::regex_search(e.message, pattern); };

    if (e.unit == kWebsite && e.level <= 4) return "Website";
    if (e.from_systemd && e.message.find(": Failed with result ") != std::string::npos) return "Service stopped";
    if (e.program.starts_with("sshd") && has(ssh)) return "SSH";
    if (e.program == "sudo" && has(sudo)) return "sudo";
    if (has(other_login)) return "Login on the machine";
    if (e.transport == "kernel" && (e.level <= 2 || has(kernel))) return "System";
    return std::nullopt;
}

std::string clock_text(std::time_t time) {
    char text[32];
    std::strftime(text, sizeof text, "%d %b %H:%M", std::localtime(&time));
    return text;
}

struct Event {
    std::string kind, text, pattern;  // the pattern is the text without what differs in each repeat
    std::time_t first = 0, last = 0;
    int count = 1;
};

class Pending {
public:
    bool empty() const { return total_ == 0; }
    Clock::time_point since() const { return since_; }
    int total() const { return total_; }

    void add(const std::string& kind, const std::string& message, std::time_t time) {
        static const std::regex changing(" port [0-9]+|\\[[0-9]+\\]");
        if (total_++ == 0) since_ = Clock::now();
        const auto text = clean(message);
        const auto pattern = std::regex_replace(text, changing, "");
        const auto same = std::find_if(events_.begin(), events_.end(),
                                       [&](const Event& e) { return e.kind == kind && e.pattern == pattern; });
        if (same != events_.end()) {
            ++same->count;
            same->last = time;
        } else if (events_.size() < kMaxKinds) {
            events_.push_back({kind, text, pattern, time, time});
        } else {
            ++left_out_;
        }
    }

    std::string subject() const {
        const auto& first = events_.front();
        auto text = first.kind + ": " + first.pattern.substr(0, 90);
        if (total_ > 1) text += " (+" + std::to_string(total_ - 1) + " more)";
        return text;
    }

    std::string body(const std::string& host) const {
        std::string out = "On " + host + ":\n\n";
        for (const auto& e : events_) {
            out += clock_text(e.first) + "  " + e.kind + ": " + e.text + '\n';
            if (e.count > 1)
                out += "              " + std::to_string(e.count) + " times, until " + clock_text(e.last) + '\n';
        }
        if (left_out_) out += "\nand " + std::to_string(left_out_) + " more events of other kinds.\n";
        char since[32];
        std::strftime(since, sizeof since, "%Y-%m-%d %H:%M", std::localtime(&events_.front().first));
        return out + "\nThe full log from then on:\n  sudo journalctl --since \"" + since + "\"\n";
    }

private:
    std::vector<Event> events_;
    Clock::time_point since_;
    int total_ = 0, left_out_ = 0;
};

// Starts a program with one end of a pipe as its standard input or output.
pid_t start(const std::vector<std::string>& command, int child_end, int as, int& ours) {
    int ends[2];
    if (pipe(ends) != 0) throw std::runtime_error("cannot make a pipe");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[child_end], as);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);
    std::vector<char*> arguments;
    for (const auto& part : command) arguments.push_back(const_cast<char*>(part.c_str()));
    arguments.push_back(nullptr);
    pid_t child = 0;
    const int failed = posix_spawnp(&child, arguments[0], &actions, nullptr, arguments.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[child_end]);
    ours = ends[1 - child_end];
    if (failed) {
        close(ours);
        throw std::runtime_error("cannot run " + command[0] + ": " + std::strerror(failed));
    }
    return child;
}

// One of the addresses in curl's configuration file, such as mail-from = "me@example.com".
std::string address(const char* settings, const std::string& name) {
    std::ifstream file(settings);
    const std::string start = name + " = \"";
    for (std::string line; std::getline(file, line);)
        if (line.starts_with(start) && line.ends_with('"') && line.size() > start.size())
            return line.substr(start.size(), line.size() - start.size() - 1);
    throw std::runtime_error("no " + name + " in " + settings);
}

// The whole email. Gmail accepts one that is not quite right, but then changes it, which
// breaks its own signature, and bounces it. So: a Message-ID, quotes around a name with a
// dot in it, plain text without parts, and lines that end in "\r\n".
std::string compose(const char* settings, const std::string& subject, const std::string& body) {
    const auto from = address(settings, "mail-from");
    char date[64];
    const auto now = std::time(nullptr);
    std::strftime(date, sizeof date, "%a, %d %b %Y %H:%M:%S %z", std::localtime(&now));
    std::random_device random;
    std::ostringstream mail;
    mail << "From: \"5reep4thy.com\" <" << from << ">\n"
         << "To: " << address(settings, "mail-rcpt") << '\n'
         << "Subject: 5reep4thy.com alert: " << subject << '\n'
         << "Date: " << date << '\n'
         << "Message-ID: <" << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) mail << std::setw(8) << random();
    mail << from.substr(from.find('@')) << ">\n"
         << "MIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\n\n"
         << body;
    return std::regex_replace(mail.str(), std::regex("\n"), "\r\n");
}

bool send_mail(const std::string& subject, const std::string& body) {
    const char* settings = std::getenv("ALERTS_MAIL");
    if (!settings) throw std::runtime_error("ALERTS_MAIL is not set");
    const auto mail = compose(settings, subject, body);
    int input = -1;
    const auto curl = start({"curl", "--config", settings, "--silent", "--show-error", "--max-time", "60",
                             "--upload-file", "-"}, 0, STDIN_FILENO, input);
    for (std::size_t sent = 0; sent < mail.size();) {
        const auto n = write(input, mail.data() + sent, mail.size() - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;  // curl gave up, and its exit code says so
        sent += static_cast<std::size_t>(n);
    }
    close(input);
    int status = 0;
    while (waitpid(curl, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int watch() {
    const auto gather = seconds_from("ALERTS_GATHER", 20);     // so that one email covers a burst
    const auto between = seconds_from("ALERTS_BETWEEN", 600);  // emails, however much happens
    const char* folder = std::getenv("ALERTS_STATE");
    if (!folder) throw std::runtime_error("ALERTS_STATE is not set");
    const auto place = fs::path(folder) / "cursor";
    char host[256] = "the server";
    gethostname(host, sizeof host - 1);

    // The place is a journal cursor, then the boot it was in and its time.
    std::string cursor, boot;
    std::time_t last_time = 0;
    std::ifstream(place) >> cursor >> boot >> last_time;
    // Without --boot=all, --follow would skip what happened before a restart.
    std::vector<std::string> command{"journalctl", "--quiet", "--boot=all", "--follow", "--output=json"};
    if (cursor.empty()) command.push_back("--lines=0");
    else command.insert(command.end(), {"--no-tail", "--after-cursor=" + cursor});
    int journal = -1;
    start(command, 1, STDOUT_FILENO, journal);

    const auto save = [&] {
        const auto next = place.string() + ".new";
        std::ofstream out(next, std::ios::trunc);
        out << cursor << ' ' << boot << ' ' << last_time << '\n';
        out.close();
        if (out) fs::rename(next, place);
        else std::cerr << "error: cannot save the place in the journal\n";
    };

    Pending pending;
    std::string unread;
    bool moved = false;
    auto saved = Clock::now(), not_before = Clock::now();
    auto pause = 60s;
    for (;;) {
        pollfd ready{journal, POLLIN, 0};
        if (poll(&ready, 1, 1000) > 0) {
            char buffer[64 * 1024];
            const auto n = read(journal, buffer, sizeof buffer);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw std::runtime_error("journalctl stopped");
            unread.append(buffer, static_cast<std::size_t>(n));
            std::size_t begin = 0;
            for (std::size_t end; (end = unread.find('\n', begin)) != std::string::npos; begin = end + 1) {
                const auto entry = parse(unread.substr(begin, end - begin));
                if (!entry) continue;
                if (!boot.empty() && entry->boot != boot)
                    pending.add("System", "the machine restarted; it was last running at " + clock_text(last_time), entry->time);
                if (const auto kind = reason(*entry)) pending.add(*kind, entry->message, entry->time);
                cursor = entry->cursor;
                boot = entry->boot;
                last_time = entry->time;
                moved = true;
            }
            unread.erase(0, begin);
        }
        const auto now = Clock::now();
        if (pending.empty()) {
            if (moved && now - saved >= 60s) {
                save();
                saved = now;
                moved = false;
            }
        } else if (now - pending.since() >= gather && now >= not_before) {
            if (send_mail(pending.subject(), pending.body(host))) {
                std::cout << "emailed " << pending.total() << " event(s)\n" << std::flush;
                pending = {};
                save();
                moved = false;
                pause = 60s;
                not_before = Clock::now() + between;
            } else {
                std::cerr << "could not send the email; trying again in " << pause.count() << " s\n";
                not_before = Clock::now() + pause;
                pause = std::min<std::chrono::seconds>(pause * 2, 30min);
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) try {
    std::signal(SIGPIPE, SIG_IGN);  // when curl stops before reading the whole email
    if (argc == 1) return watch();
    if (argc == 2 && std::string_view(argv[1]) == "test")
        return send_mail("test", "Alerts from the server will look like this one.\n") ? 0 : 1;
    std::cerr << "Usage: 5reep4thy-com-alerts [test]\n";
    return 2;
} catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << '\n';
    return 1;
}
