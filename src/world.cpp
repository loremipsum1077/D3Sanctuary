#include "world.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace sanctuary {
bool Scene::contains(Cell cell) const {
    return cell.x >= 0 && cell.x < width && cell.y >= 0 && cell.y < height;
}

bool Scene::blocked(Cell cell) const {
    return std::find(walls.begin(), walls.end(), cell) != walls.end();
}

bool World::load(Scene scene) {
    if (running() || scene.width <= 0 || scene.height <= 0) return false;
    for (Cell wall : scene.walls)
        if (!scene.contains(wall)) return false;
    scene_ = std::move(scene);
    tick_ = 0;
    return true;
}

void World::stop() {
    moves_.clear();
    players_.clear();
    positions_.clear();
    scene_.reset();
    // Retain the final tick for reporting. Never recycle IDs on reload.
}

bool World::occupied(Cell cell) const {
    return std::any_of(positions_.begin(), positions_.end(),
                       [cell](const auto& entry) { return entry.second == cell; });
}

std::optional<Entity> World::spawn(Cell cell) {
    if (!scene_ || !scene_->contains(cell) || scene_->blocked(cell) ||
        occupied(cell) || next_id_ == 0) return std::nullopt;
    const Entity id = next_id_++;
    positions_.emplace(id, cell);
    return id;
}

std::optional<Entity> World::spawn_player(Cell cell) {
    auto id = spawn(cell);
    if (id) players_.emplace(*id, Player{});
    return id;
}

MoveResult World::walk(Entity id, std::uint64_t sequence, Cell delta) {
    auto it = players_.find(id);
    if (it == players_.end()) return MoveResult::unknown_player;
    auto& player = it->second;
    if (sequence <= player.sequence) return MoveResult::stale;
    // Consume rejected input too, so a replay cannot succeed on a later tick.
    player.sequence = sequence;
    if (player.last_move == tick_) return MoveResult::rate_limited;
    if (!((delta.x == 0 && (delta.y == 1 || delta.y == -1)) ||
          (delta.y == 0 && (delta.x == 1 || delta.x == -1))))
        return MoveResult::invalid_step;
    auto& current = positions_.at(id);
    const Cell next{current.x + delta.x, current.y + delta.y};
    if (!scene_->contains(next)) return MoveResult::outside;
    if (scene_->blocked(next)) return MoveResult::wall;
    if (occupied(next)) return MoveResult::occupied;
    current = next;
    player.last_move = tick_;
    return MoveResult::moved;
}

std::optional<Cell> World::position(Entity id) const {
    auto it = positions_.find(id);
    if (it == positions_.end()) return std::nullopt;
    return it->second;
}

bool World::despawn(Entity id) {
    if (!positions_.count(id)) return false;
    for (auto it = moves_.begin(); it != moves_.end();) {
        if (it->second.id == id) it = moves_.erase(it);
        else ++it;
    }
    players_.erase(id);
    positions_.erase(id);
    return true;
}

bool World::schedule_move(Entity id, Tick due, Cell destination) {
    if (!scene_ || !scene_->contains(destination) || scene_->blocked(destination) ||
        players_.count(id) || due <= tick_ ||
        !positions_.count(id)) return false;
    moves_.emplace(due, Move{id, destination});
    return true;
}

std::size_t World::step() {
    if (!running()) throw std::logic_error("world stopped");
    if (tick_ == std::numeric_limits<Tick>::max()) throw std::overflow_error("tick");
    ++tick_;
    std::size_t applied = 0;
    while (!moves_.empty() && moves_.begin()->first <= tick_) {
        const auto& move = moves_.begin()->second;
        if (!occupied(move.destination)) {
            positions_.at(move.id) = move.destination;
            ++applied;
        }
        moves_.erase(moves_.begin());
    }
    return applied;
}
} // namespace sanctuary
