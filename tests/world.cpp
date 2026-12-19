#include "world.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace sanctuary;

// Keep checks active in Release builds.
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << " failed at line " << __LINE__ << '\n'; return 1; } } while (false)

int main() {
    World world;
    CHECK(!world.load({0, 3}));
    CHECK(!world.spawn({0, 0}));
    try {
        world.step();
        return 1;
    } catch (const std::logic_error&) {}

    Entity previous = 0;
    for (int run = 0; run < 2; ++run) {
        CHECK(world.load({4, 3}));
        CHECK(!world.load({2, 2}));
        CHECK(world.tick() == 0);
        CHECK(!world.spawn({4, 1}));
        CHECK(!world.spawn({1, -1}));
        const auto actor = world.spawn({0, 0}).value();
        const auto removed = world.spawn({1, 1}).value();
        CHECK(actor != previous);
        CHECK(!world.schedule_move(previous, 1, {1, 1}));
        CHECK(!world.schedule_move(actor, 0, {1, 1}));
        CHECK(!world.schedule_move(actor, 2, {1, 3}));
        CHECK(world.schedule_move(actor, 120, {3, 2}));
        CHECK(world.schedule_move(actor, 60, {1, 0}));
        CHECK(world.schedule_move(removed, 60, {1, 2}));
        CHECK(world.schedule_move(actor, 60, {2, 0}));
        CHECK(world.despawn(removed));
        CHECK(!world.despawn(removed));
        CHECK(!world.position(removed));
        CHECK(world.pending() == 3);
        for (Tick tick = 1; tick <= 120; ++tick) {
            const auto count = world.step();
            CHECK(world.tick() == tick);
            CHECK(count == (tick == 60 ? 2u : tick == 120 ? 1u : 0u));
            const auto cell = world.position(actor).value();
            CHECK(cell.x == (tick < 60 ? 0 : tick < 120 ? 2 : 3));
            CHECK(cell.y == (tick == 120 ? 2 : 0));
        }
        CHECK(world.pending() == 0);
        CHECK(world.schedule_move(actor, 121, {0, 0}));
        world.stop();
        CHECK(!world.running() && !world.entities() && !world.pending());
        CHECK(!world.position(actor));
        previous = actor;
    }

    CHECK(!world.load({3, 3, {{3, 0}}}));
    CHECK(world.load({3, 3, {{1, 0}}}));
    CHECK(!world.spawn_player({1, 0}));
    const auto player = world.spawn_player({0, 0}).value();
    CHECK(!world.spawn({0, 0}));
    const auto blocker = world.spawn({1, 1}).value();
    CHECK(!world.schedule_move(player, 1, {2, 0}));
    CHECK(!world.schedule_move(blocker, 1, {1, 0}));
    CHECK(world.schedule_move(blocker, 2, {0, 1}));
    CHECK(world.walk(player, 1, {0, 1}) == MoveResult::rate_limited);
    world.step();
    CHECK(world.walk(blocker, 1, {0, 1}) == MoveResult::unknown_player);
    CHECK(world.walk(player, 2, {1, 0}) == MoveResult::wall);
    CHECK(world.walk(player, 3, {-1, 0}) == MoveResult::outside);
    CHECK(world.walk(player, 4, {1, 1}) == MoveResult::invalid_step);
    CHECK(world.walk(player, 5, {0, 0}) == MoveResult::invalid_step);
    CHECK(world.walk(player, 6, {std::numeric_limits<int>::min(), 0}) == MoveResult::invalid_step);
    CHECK(world.walk(player, 7, {2, 0}) == MoveResult::invalid_step);
    CHECK(world.walk(player, 8, {0, 1}) == MoveResult::moved);
    CHECK(world.walk(player, 9, {0, 1}) == MoveResult::rate_limited);
    CHECK(world.step() == 0);
    CHECK(world.walk(player, 9, {0, 1}) == MoveResult::stale);
    CHECK(world.walk(player, 8, {0, 1}) == MoveResult::stale);
    CHECK(world.walk(player, 10, {1, 0}) == MoveResult::occupied);
    CHECK((world.position(player).value() == Cell{0, 1}));
    CHECK(world.despawn(blocker));
    CHECK(world.walk(player, 11, {1, 0}) == MoveResult::moved);
    CHECK(world.despawn(player));
    CHECK(!world.players());
    CHECK(world.walk(player, 12, {1, 0}) == MoveResult::unknown_player);
    CHECK(world.spawn_player({1, 1}));
    world.stop();
    CHECK(!world.players());
}
