#include "accounts.h"

#include <algorithm>

namespace accounts {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return lower(c); });
    return out;
}

}  // namespace

std::optional<std::string> normalize_email(std::string_view text) {
    while (text.starts_with(' ')) text.remove_prefix(1);
    while (text.ends_with(' ')) text.remove_suffix(1);
    const auto at = text.find('@');
    if (text.size() > 254 || at == 0 || at == std::string_view::npos || at > 64) return std::nullopt;
    const auto domain = text.substr(at + 1);
    const bool clean = std::all_of(text.begin(), text.end(), [](char c) {
        return c > ' ' && c < 127 && c != '<' && c != '>' && c != '"' && c != ',' && c != ';';
    });
    if (!clean || domain.find('@') != std::string_view::npos || domain.find('.') == std::string_view::npos ||
        domain.starts_with('.') || domain.ends_with('.'))
        return std::nullopt;
    return lower(text);
}

std::string password_problem(std::string_view password, std::string_view email) {
    // Count characters, not bytes: UTF-8 continuation bytes look like 10xxxxxx.
    const auto length = std::count_if(password.begin(), password.end(),
                                      [](unsigned char c) { return (c & 0xC0) != 0x80; });
    if (length < 12) return "Use a password of at least 12 characters.";
    if (password.size() > 1024) return "That password is too long.";
    if (lower(password) == email) return "Your password cannot be your email address.";
    if (std::all_of(password.begin(), password.end(), [&](char c) { return c == password.front(); }))
        return "That password is too easy to guess.";
    return {};
}

}  // namespace accounts
