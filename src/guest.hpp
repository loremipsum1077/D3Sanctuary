#pragma once
#include "world.hpp"

namespace sanctuary {
// One scripted peer per instance. The world must outlive the peer.
// Entity IDs identify fixtures only and convey no network credentials.
class Guest {
public:
    struct State {
        Entity actor;
        Tick tick;
        Cell position;
    };
    static constexpr unsigned version = 1;

    explicit Guest(World& world) : world_(world) {}
    Guest(const Guest&) = delete;
    Guest& operator=(const Guest&) = delete;
    ~Guest() { leave(actor_); }

    std::optional<State> join(unsigned requested_version, Cell spawn) {
        if (requested_version != version || !world_.running() || state()) return std::nullopt;
        actor_ = world_.spawn_player(spawn).value_or(0);
        return state();
    }

    std::optional<State> state() const {
        auto position = world_.position(actor_);
        if (!position) return std::nullopt;
        return State{actor_, world_.tick(), *position};
    }

    MoveResult move(Entity actor, std::uint64_t sequence, Cell delta) {
        if (!actor || actor != actor_) return MoveResult::unknown_player;
        return world_.walk(actor, sequence, delta);
    }

    bool leave(Entity actor) {
        if (!actor || actor != actor_) return false;
        actor_ = 0;
        return world_.despawn(actor);
    }

private:
    World& world_;
    Entity actor_ = 0;
};
} // namespace sanctuary
