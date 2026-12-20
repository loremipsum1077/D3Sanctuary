#pragma once
#include "world.hpp"
#include <chrono>
#include <cstdint>
#include <optional>
#include <random>
#include <string>

namespace sanctuary {
// A single-use local test handoff. This is not a Battle.net identity or login.
class Handoff {
public:
    using Clock = std::chrono::steady_clock;
    struct Claim {
        unsigned version;
        Cell spawn;
    };

    std::string issue(unsigned version, Cell spawn, Clock::time_point now = Clock::now()) {
        static constexpr char digits[] = "0123456789abcdef";
        std::string token;
        token.reserve(32);
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t part = random_();
            for (int shift = 28; shift >= 0; shift -= 4)
                token.push_back(digits[(part >> shift) & 15]);
        }
        pending_ = Pending{token, {version, spawn}, now + std::chrono::seconds(30)};
        return token;
    }

    std::optional<Claim> redeem(const std::string& token, Clock::time_point now = Clock::now()) {
        if (!pending_ || token != pending_->token) return std::nullopt;
        const auto pending = *pending_;
        pending_.reset();
        if (now >= pending.expires) return std::nullopt;
        return pending.claim;
    }

private:
    struct Pending {
        std::string token;
        Claim claim;
        Clock::time_point expires;
    };
    std::random_device random_;
    std::optional<Pending> pending_;
};
} // namespace sanctuary
