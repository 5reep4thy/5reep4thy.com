#pragma once

#include <string>
#include <string_view>

namespace crypto {

// `bytes` of CSPRNG output, hex encoded.
std::string random_hex(std::size_t bytes);

std::string sha256_hex(std::string_view data);

// Salted scrypt hash, in a self-describing format for storage. Takes 64 MiB and
// around a tenth of a second or more, so callers must limit how many run at once.
std::string hash_password(std::string_view password);
bool verify_password(std::string_view password, std::string_view stored);

}  // namespace crypto
