#pragma once
// Client builds that `play` knows work, by the SHA-256 of the unmodified
// Diablo III64.exe. Like LocalExile's ClientBuilds table, only hashes are kept
// here, never the client itself.
#include <string>

namespace sanctuary::play {

struct ClientBuild {
    const char* version;
    const char* sha256;  // Lower-case hex.
};

inline constexpr ClientBuild kClientBuilds[] = {
    {"2.8.0.99920", "753d5f79d12b035b7268fdb255b5b2502ec858d149b6ebb62969a6e92dd23cc4"},
};

inline const ClientBuild* find_client_build(const std::string& sha256) {
    for (const auto& build : kClientBuilds)
        if (sha256 == build.sha256) return &build;
    return nullptr;
}

}  // namespace sanctuary::play
