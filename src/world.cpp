#include "world.hpp"
#include <limits>
#include <stdexcept>

namespace sanctuary {
bool Scene::contains(Cell cell) const {
    return cell.x >= 0 && cell.x < width && cell.y >= 0 && cell.y < height;
}

bool World::load(Scene scene) {
    if (running() || scene.width <= 0 || scene.height <= 0) return false;
    scene_ = scene;
    tick_ = 0;
    return true;
}

void World::stop() {
    moves_.clear();
    positions_.clear();
    scene_.reset();
    // Retain the final tick for reporting. Never recycle IDs on reload.
}

std::optional<Entity> World::spawn(Cell cell) {
    if (!scene_ || !scene_->contains(cell) || next_id_ == 0) return std::nullopt;
    const Entity id = next_id_++;
    positions_.emplace(id, cell);
    return id;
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
    positions_.erase(id);
    return true;
}

bool World::schedule_move(Entity id, Tick due, Cell destination) {
    if (!scene_ || !scene_->contains(destination) || due <= tick_ ||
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
        positions_.at(move.id) = move.destination;
        moves_.erase(moves_.begin());
        ++applied;
    }
    return applied;
}
} // namespace sanctuary
