#include "world.hpp"
#include <iostream>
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
}
