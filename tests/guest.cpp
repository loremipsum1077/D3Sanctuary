#include "guest.hpp"
#include <iostream>

using namespace sanctuary;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << " failed at line " << __LINE__ << '\n'; return 1; } } while (false)

int main() {
    World world;
    {
        Guest peer(world);
        CHECK(!peer.join(Guest::version, {0, 0}));
        CHECK(world.load({4, 3, {{0, 1}}}));
        CHECK(!peer.join(0, {0, 0}));
        CHECK(!peer.join(Guest::version, {0, 1}));
        CHECK(world.players() == 0);
        auto first = peer.join(Guest::version, {0, 0});
        CHECK(first && first->tick == 0 && world.players() == 1);
        CHECK(!peer.join(Guest::version, {1, 0}));
        CHECK(peer.move(first->actor, 1, {1, 0}) == MoveResult::rate_limited);
        world.step();
        CHECK(peer.move(first->actor, 1, {1, 0}) == MoveResult::stale);
        CHECK(peer.move(first->actor, 2, {0, 1}) == MoveResult::wall);
        CHECK(peer.move(first->actor, 3, {1, 0}) == MoveResult::moved);
        auto next = peer.state();
        CHECK(next && next->tick == 1 && (next->position == Cell{1, 0}));
        CHECK(peer.leave(first->actor) && !peer.state() && world.players() == 0);
        auto second = peer.join(Guest::version, {1, 0});
        CHECK(second && second->actor != first->actor);
        CHECK(!peer.leave(first->actor));
        CHECK(peer.move(first->actor, 4, {1, 0}) == MoveResult::unknown_player);
        CHECK(peer.move(second->actor, 1, {1, 0}) == MoveResult::moved);
        world.stop();
        CHECK(!peer.state());
        CHECK(world.load({4, 3}));
        auto third = peer.join(Guest::version, {0, 0});
        CHECK(third && third->actor != second->actor);
    }
    CHECK(world.players() == 0 && world.entities() == 0);
}
