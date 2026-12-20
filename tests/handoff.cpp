#include "handoff.hpp"
#include <chrono>
#include <iostream>

using namespace sanctuary;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << " failed\n"; return 1; } } while (false)

int main() {
    Handoff handoff;
    const Handoff::Clock::time_point now{};
    const auto first = handoff.issue(1, {1, 2}, now);
    CHECK(first.size() == 32);
    CHECK(!handoff.redeem("invalid", now));
    const auto claim = handoff.redeem(first, now + std::chrono::seconds(29));
    CHECK(claim && claim->version == 1 && (claim->spawn == Cell{1, 2}));
    CHECK(!handoff.redeem(first, now));
    const auto expired = handoff.issue(1, {2, 3}, now);
    CHECK(!handoff.redeem(expired, now + std::chrono::seconds(30)));
    const auto replaced = handoff.issue(1, {0, 0}, now);
    const auto current = handoff.issue(1, {1, 1}, now);
    CHECK(replaced != current);
    CHECK(!handoff.redeem(replaced, now));
    CHECK(handoff.redeem(current, now));
}
