#pragma once
#include "gameplay.hpp"
#include <utility>
#include <variant>

namespace sanctuary::definitions {

struct Scene { std::array<float, 6> bounds; std::vector<Id> markers; };
struct Circle { float x, y, radius; };
struct Markers { float broadcast; std::vector<Circle> exclusions; };
struct Actor { float height, radius, broadcast; Id state; };
struct DifficultyRow {
    float health, damage, magic_find, gold_find, xp_bonus, crushing_blow;
    std::uint32_t platinum, flags;
};
using Difficulty = std::vector<DifficultyRow>;

using Salvage = std::vector<SalvageRow>;
using Value = std::variant<std::monostate, Scene, Markers, Actor, Difficulty, Salvage, Items, Treasure, Monster, Behavior, State>;
static_assert(sizeof(DifficultyRow) == 32 && sizeof(SalvageRow) == 16 &&
              sizeof(Actor) == 16 && sizeof(Circle) == 12);

class Bytes : public Reader {
public:
    template<class Byte> explicit Bytes(const std::vector<Byte>& input) : Reader(input) {}
    Value balance(Id kind, std::size_t start, std::size_t bytes, bool loose = false) const {
        check(bytes != 0);
        if (!loose && (kind == 4 || kind == 5)) {
            Items result;
            if (kind == 4) {
                // Existing compact packs have six words per item.
                struct Legacy { Id gbid, level; SalvageRow overrides; };
                for (auto old : rows<Legacy>(start, bytes)) {
                    check(old.level > 0);
                    add(result, Item{old.gbid, old.level, old.overrides});
                }
            } else {
                for (auto item : rows<Item>(start, bytes)) add(result, item);
            }
            return result;
        }
        if (kind == 28) {
            auto table = rows<DifficultyRow>(start, bytes);
            for (const auto& row : table)
                check(std::isfinite(row.health) &&
                      (row.health > 0 || (loose && table.size() > 1 && &row == &table.back() &&
                                          row.health == 0 && row.damage == 0)) &&
                      std::isfinite(row.damage) && row.damage >= 0 &&
                      std::isfinite(row.magic_find) && std::isfinite(row.gold_find) &&
                      std::isfinite(row.xp_bonus) && std::isfinite(row.crushing_blow));
            return table;
        }
        check(kind == 29);
        auto table = rows<SalvageRow>(start, bytes);
        for (const auto& row : table)
            for (Id id : row) check(id >= -1);
        return table;
    }

    // Version 1 is Sanctuary's compact pack and test representation.
    Value compact(Id group, Id id) const {
        check(read<Id>(0) == 1 && read<Id>(8) == id && id >= 0);
        auto kind = read<Id>(4);
        auto start = read<std::uint32_t>(12), bytes = read<std::uint32_t>(16);
        check(start <= size && size - start == bytes);
        switch (kind) {
        case 1: {
            check(group == 33 && start == 44);
            Scene scene{read<std::array<float, 6>>(20), rows<Id>(start, bytes)};
            for (int i = 0; i < 6; ++i)
                check(std::isfinite(scene.bounds[i]) && (i < 3 || scene.bounds[i] > 0));
            for (Id marker : scene.markers) check(marker >= 0);
            return scene;
        }
        case 2: {
            check(group == 24 && start == 24);
            Markers markers{read<float>(20), rows<Circle>(start, bytes)};
            check(std::isfinite(markers.broadcast) && markers.broadcast >= 0);
            for (auto c : markers.exclusions)
                check(std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.radius) && c.radius > 0);
            return markers;
        }
        case 3: {
            check(group == 1 && start == 20 && bytes == sizeof(Actor));
            auto actor = read<Actor>(start);
            check(actor.height > 0 && actor.height < 10000 && actor.radius > 0 && actor.radius < 10000 &&
                  std::isfinite(actor.broadcast) && actor.broadcast >= 0 && actor.state >= 0);
            return actor;
        }
        case 6:
            check(group == 52 && start == 36);
            return validate(Treasure{read<float>(20), read<Id>(24), read<Id>(28), read<Id>(32),
                                     rows<Drop>(start, bytes)});
        case 7:
            check(group == 25 && start == 20 && bytes == sizeof(Monster));
            return validate(read<Monster>(start));
        case 8:
            check(group == 3 && start == 20 && bytes == sizeof(Behavior));
            return validate(read<Behavior>(start));
        case 9: {
            check(group == 4 && start == 24);
            auto first = read<Word>(20);
            check(first <= bytes / sizeof(Action));
            auto split = first * sizeof(Action);
            State state;
            state.decisions[0] = rows<Action>(start, split);
            state.decisions[1] = rows<Action>(start + split, bytes - split);
            return validate(std::move(state));
        }
        default:
            check(group == 20 && start == 20);
            return balance(kind, start, bytes);
        }
    }

    Value console(Id group, Id id) const {
        check(read<std::uint32_t>(0) == 0xDEADBEEF && read<Id>(16) == id && id >= 0);
        auto version = read<Id>(4);
        // PS4 and NX64 use adjacent versions for these layouts.
        auto supports = [version](Id ps4) { return version == ps4 || version == ps4 + 1; };
        if (group == 25 && supports(1498)) return monster();
        if (group == 3 && supports(20)) {
            check(size >= 16 + 48);
            return validate(read<Behavior>(28));
        }
        if (group == 4 && supports(34)) {
            check(size >= 16 + 64);
            State state;
            state.decisions[0] = block<Action>(32, 64, 16);
            state.decisions[1] = block<Action>(56, 64, 40);
            return validate(std::move(state));
        }
        if (group == 52 && supports(58)) {
            check(size >= 16 + 56);
            return validate(Treasure{read<float>(28), read<Id>(32), read<Id>(36), read<Id>(40),
                                     block<Drop>(40, 56, 28)});
        }
        if (group != 20 || !supports(2466)) return {};
        const auto kind = read<Id>(28);
        if (kind == 2) return items();
        if (kind != 28 && kind != 29) return {};
        // Version 2466 stores block offsets relative to the 16-byte envelope.
        const std::size_t descriptor = 16 + (kind == 28 ? 312 : 328);
        std::size_t offset = read<std::uint32_t>(descriptor);
        check(offset >= 568 && offset % 4 == 0 && offset <= size - 16);
        return balance(kind, 16 + offset, read<std::uint32_t>(descriptor + 4), true);
    }
};

} // namespace sanctuary::definitions
