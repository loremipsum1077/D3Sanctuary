#pragma once
// Account passwords: PBKDF2-HMAC-SHA256 with a random salt, stored as
// "pbkdf2-sha256$<iterations>$<salt hex>$<hash hex>". Only the hash is kept.
#include "../play/sha256.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#ifdef _WIN32
// Lean, so a later winsock2.h does not clash with the old winsock.h.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <fstream>
#endif

namespace sanctuary::storage::password {

constexpr int kIterations = 60000;
constexpr size_t kMinLength = 4, kMaxLength = 128;

using Digest = std::array<unsigned char, 32>;

inline Digest hmac(const std::string& key, const unsigned char* data, size_t size) {
    unsigned char block[64] = {};
    if (key.size() > 64) {
        play::Sha256 hashed;
        hashed.update(reinterpret_cast<const unsigned char*>(key.data()), key.size());
        const auto d = hashed.digest();
        std::memcpy(block, d.data(), d.size());
    } else {
        std::memcpy(block, key.data(), key.size());
    }
    unsigned char inner[64], outer[64];
    for (int i = 0; i < 64; ++i) {
        inner[i] = block[i] ^ 0x36;
        outer[i] = block[i] ^ 0x5c;
    }
    play::Sha256 first;
    first.update(inner, 64);
    first.update(data, size);
    const auto middle = first.digest();
    play::Sha256 second;
    second.update(outer, 64);
    second.update(middle.data(), middle.size());
    return second.digest();
}

// One 32-byte block of PBKDF2, which is all a 32-byte key needs.
inline Digest pbkdf2(const std::string& secret, const std::string& salt, int iterations) {
    std::string first = salt + std::string("\0\0\0\1", 4);
    Digest u = hmac(secret, reinterpret_cast<const unsigned char*>(first.data()), first.size());
    Digest out = u;
    for (int i = 1; i < iterations; ++i) {
        u = hmac(secret, u.data(), u.size());
        for (size_t j = 0; j < out.size(); ++j) out[j] ^= u[j];
    }
    return out;
}

inline std::string hex(const unsigned char* data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

inline std::string random_bytes(size_t count) {
    std::string out(count, '\0');
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(out.data()), static_cast<ULONG>(count),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("no random source");
#else
    std::ifstream in("/dev/urandom", std::ios::binary);
    if (!in.read(out.data(), static_cast<std::streamsize>(count))) throw std::runtime_error("no random source");
#endif
    return out;
}

inline bool acceptable(const std::string& secret) {
    return secret.size() >= kMinLength && secret.size() <= kMaxLength;
}

inline std::string hash(const std::string& secret, int iterations = kIterations) {
    const auto salt = random_bytes(16);
    const auto key = pbkdf2(secret, salt, iterations);
    return "pbkdf2-sha256$" + std::to_string(iterations) + "$" +
           hex(reinterpret_cast<const unsigned char*>(salt.data()), salt.size()) + "$" + hex(key.data(), key.size());
}

inline bool verify(const std::string& secret, const std::string& stored) {
    const auto a = stored.find('$'), b = stored.find('$', a + 1), c = stored.find('$', b + 1);
    if (a == std::string::npos || b == std::string::npos || c == std::string::npos ||
        stored.compare(0, a, "pbkdf2-sha256") != 0)
        return false;
    const int iterations = std::atoi(stored.substr(a + 1, b - a - 1).c_str());
    const auto salt_hex = stored.substr(b + 1, c - b - 1), want = stored.substr(c + 1);
    if (iterations < 1 || iterations > 10000000 || salt_hex.size() % 2 || want.size() != 64) return false;
    std::string salt;
    for (size_t i = 0; i < salt_hex.size(); i += 2)
        salt += static_cast<char>(std::stoi(salt_hex.substr(i, 2), nullptr, 16));
    const auto key = pbkdf2(secret, salt, iterations);
    const auto got = hex(key.data(), key.size());
    unsigned char diff = 0;  // Compare in constant time.
    for (size_t i = 0; i < got.size(); ++i) diff |= static_cast<unsigned char>(got[i] ^ want[i]);
    return diff == 0;
}

}  // namespace sanctuary::storage::password
