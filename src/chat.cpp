#include "chat.h"

#include "api.h"
#include "crypto.h"

#include <openssl/crypto.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace http = boost::beast::http;

namespace {

constexpr std::size_t kAddress = 32, kPacket = 4096, kTag = 4;
constexpr std::size_t kPass = 1 + kTag + kAddress + kPacket;
constexpr std::size_t kMaxGuests = 200;                     // of the 512 connections the whole site takes
constexpr std::size_t kMaxAddresses = 1024;         // for one phone: three for each of its chats
constexpr std::size_t kMaxListeners = 4;            // at one address: a phone that changes networks has two for a moment
constexpr std::size_t kMaxWaiting = 128 * 1024;     // a phone this far behind gets nothing more for now
constexpr double kPacketsPerSecond = 100, kBurst = 300;

using Clock = std::chrono::steady_clock;

struct Guest {
    std::shared_ptr<Socket> socket;
    std::unordered_set<std::string> addresses;
    double allowance = kBurst;
    Clock::time_point counted = Clock::now();
};

}  // namespace

class Chat::Relay {
public:
    explicit Relay(bool on) : on_(on) {}

    bool enter(const std::shared_ptr<Guest>& guest) {
        std::lock_guard lock(mutex_);
        if (!on_ || guests_.size() >= kMaxGuests) return false;
        guests_.insert(guest);
        return true;
    }
    bool on() {
        std::lock_guard lock(mutex_);
        return on_;
    }
    void turn(bool on) {
        std::vector<std::shared_ptr<Socket>> ending;
        {
            std::lock_guard lock(mutex_);
            on_ = on;
            if (!on) for (const auto& guest : guests_) ending.push_back(guest->socket);
        }
        for (const auto& socket : ending) socket->close();
    }
    void closed(const std::shared_ptr<Guest>& guest) {
        std::lock_guard lock(mutex_);
        for (const auto& address : guest->addresses) forget(address, guest);
        guest->addresses.clear();
        guests_.erase(guest);
    }

    void message(const std::shared_ptr<Guest>& guest, const std::string& bytes) {
        const int kind = bytes.empty() ? 0 : bytes[0];
        if ((kind == 1 || kind == 2) && bytes.size() == 1 + kAddress) {
            const auto address = bytes.substr(1);
            std::lock_guard lock(mutex_);
            if (kind == 2) {
                if (guest->addresses.erase(address)) forget(address, guest);
            } else if (guest->addresses.size() < kMaxAddresses && !guest->addresses.contains(address)) {
                auto& listeners = listeners_[address];
                if (listeners.size() >= kMaxListeners) return;
                listeners.push_back(guest);
                guest->addresses.insert(address);
            }
        } else if (kind == 3 && bytes.size() == kPass) {
            pass(guest, bytes);
        } else {
            guest->socket->close();
        }
    }

private:
    void forget(const std::string& address, const std::shared_ptr<Guest>& guest) {
        const auto found = listeners_.find(address);
        if (found == listeners_.end()) return;
        std::erase(found->second, guest);
        if (found->second.empty()) listeners_.erase(found);
    }

    void pass(const std::shared_ptr<Guest>& guest, const std::string& bytes) {
        const auto now = Clock::now();
        guest->allowance = std::min(kBurst, guest->allowance + kPacketsPerSecond * std::chrono::duration<double>(now - guest->counted).count());
        guest->counted = now;
        char passed = 0;
        if (guest->allowance >= 1) {
            guest->allowance -= 1;
            std::vector<std::shared_ptr<Socket>> to;
            {
                std::lock_guard lock(mutex_);
                if (const auto found = listeners_.find(bytes.substr(1 + kTag, kAddress)); on_ && found != listeners_.end())
                    for (const auto& other : found->second)
                        if (other != guest && other->socket->waiting() < kMaxWaiting) to.push_back(other->socket);
            }
            if (!to.empty()) {
                passed = 1;
                const auto packet = std::make_shared<const std::string>('\3' + bytes.substr(1 + kTag));
                for (const auto& socket : to) socket->send(packet);
            }
        }
        guest->socket->send(std::make_shared<const std::string>('\4' + bytes.substr(1, kTag) + passed));
    }

    std::mutex mutex_;
    std::unordered_map<std::string, std::vector<std::shared_ptr<Guest>>> listeners_;
    std::unordered_set<std::shared_ptr<Guest>> guests_;
    bool on_;
};

Chat::Chat(std::string key, AccountsApi& accounts, std::filesystem::path switch_file)
    : key_hash_(key.empty() ? "" : crypto::sha256_hex(key)),
      switch_(accounts, std::move(switch_file), "chat server"),
      relay_(std::make_shared<Relay>(switch_.on())) {
    if (!key.empty() && key.size() < 24) throw std::runtime_error("SITE_CHAT_KEY is too short; make one with: openssl rand -hex 16");
}

std::variant<Response, SocketEvents> Chat::join(const RequestHeader& req) {
    if (key_hash_.empty()) return api::error(http::status::not_found, "No such endpoint.");
    // Nothing is logged here, not even a wrong key: the log would say who uses the relay.
    const auto given = crypto::sha256_hex(req["X-Chat-Key"]);
    if (CRYPTO_memcmp(given.data(), key_hash_.data(), key_hash_.size()) != 0)
        return api::error(http::status::unauthorized, "Wrong key.");
    if (!relay_->on()) return api::error(http::status::service_unavailable, "The chat server is off.");  // phones try again

    const auto guest = std::make_shared<Guest>();
    SocketEvents events;
    events.max_message = kPass;
    events.opened = [relay = relay_, guest](std::shared_ptr<Socket> socket) {
        guest->socket = std::move(socket);
        if (!relay->enter(guest)) {
            guest->socket->close();
            guest->socket.reset();
        }
    };
    events.message = [relay = relay_, guest](std::string bytes) {
        if (guest->socket) relay->message(guest, bytes);
    };
    events.closed = [relay = relay_, guest] {
        if (guest->socket) relay->closed(guest);
    };
    return events;
}

Response Chat::handle_switch(const Request& req) {
    if (key_hash_.empty()) return api::error(http::status::not_found, "No such endpoint.");
    return switch_.handle(req, [this] { return api::reply(http::status::ok, {{"on", relay_->on()}}); }, [this](bool on) { relay_->turn(on); });
}
