#include "crypto.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace crypto {
namespace {

std::string to_hex(const unsigned char* data, std::size_t size) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0xf]);
    }
    return out;
}

// scrypt with N = 2^16, r = 8, p = 2. Change the name along with the numbers.
constexpr std::string_view kPrefix = "scrypt-16-8-2$";

std::string scrypt_hex(std::string_view secret, std::string_view salt) {
    constexpr std::uint64_t n = 1 << 16, r = 8, p = 2, max_memory = 128 * 1024 * 1024;
    unsigned char key[32];
    if (EVP_PBE_scrypt(secret.data(), secret.size(),
                       reinterpret_cast<const unsigned char*>(salt.data()), salt.size(),
                       n, r, p, max_memory, key, sizeof key) != 1)
        throw std::runtime_error("scrypt failed");
    return to_hex(key, sizeof key);
}

}  // namespace

std::string random_hex(std::size_t bytes) {
    std::vector<unsigned char> buffer(bytes);
    if (RAND_bytes(buffer.data(), static_cast<int>(bytes)) != 1)
        throw std::runtime_error("RAND_bytes failed");
    return to_hex(buffer.data(), buffer.size());
}

std::string sha256_hex(std::string_view data) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (EVP_Digest(data.data(), data.size(), digest, &size, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("SHA-256 failed");
    return to_hex(digest, size);
}

std::string hash_password(std::string_view password) {
    const auto salt = random_hex(16);
    return std::string(kPrefix) + salt + '$' + scrypt_hex(password, salt);
}

bool verify_password(std::string_view password, std::string_view stored) {
    const auto split = stored.rfind('$');
    if (!stored.starts_with(kPrefix) || split < kPrefix.size())
        throw std::runtime_error("unknown password hash format");
    const auto expected = stored.substr(split + 1);
    const auto actual = scrypt_hex(password, stored.substr(kPrefix.size(), split - kPrefix.size()));
    return actual.size() == expected.size() &&
           CRYPTO_memcmp(actual.data(), expected.data(), actual.size()) == 0;
}

}  // namespace crypto
