#pragma once

#include <optional>
#include <string>
#include <string_view>

// Rules shared by the website and the command line.
namespace accounts {

// Trimmed and lower-cased, or nothing if it cannot be an email address.
std::optional<std::string> normalize_email(std::string_view text);

// Why the password is not acceptable, or an empty string if it is.
std::string password_problem(std::string_view password, std::string_view email);

}  // namespace accounts
