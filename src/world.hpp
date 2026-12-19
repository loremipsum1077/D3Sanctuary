#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace sanctuary {
using Tick = std::uint64_t;
using Entity = std::uint64_t;

struct Cell {
    int x, y;
    bool operator==(Cell other) const { return x == other.x && y == other.y; }
};

struct Scene {
    int width, height;
    std::vector<Cell> walls{};
    bool contains(Cell cell) const;
    bool blocked(Cell cell) const;
};

enum class MoveResult {
    moved, unknown_player, stale, rate_limited, invalid_step, outside, wall, occupied
};

// Single-threaded. Handles are local to this World and survive no despawn.
class World {
public:
    bool load(Scene scene);
    void stop();
    bool running() const { return scene_.has_value(); }
    Tick tick() const { return tick_; }
    std::size_t pending() const { return moves_.size(); }
    std::size_t entities() const { return positions_.size(); }

    std::optional<Entity> spawn(Cell cell);
    std::optional<Entity> spawn_player(Cell cell);
    std::size_t players() const { return players_.size(); }
    MoveResult walk(Entity player, std::uint64_t sequence, Cell delta);
    std::optional<Cell> position(Entity id) const;
    bool despawn(Entity id);
    bool schedule_move(Entity id, Tick due, Cell destination);
    std::size_t step();

private:
    struct Player {
        std::uint64_t sequence = 0;
        Tick last_move = 0;
    };
    std::map<Entity, Player> players_;
    bool occupied(Cell cell) const;
    struct Move {
        Entity id;
        Cell destination;
    };
    std::optional<Scene> scene_;
    Tick tick_ = 0;
    Entity next_id_ = 1;
    std::map<Entity, Cell> positions_;
    // Equivalent keys retain insertion order.
    std::multimap<Tick, Move> moves_;
};
} // namespace sanctuary
