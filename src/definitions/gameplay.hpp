#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace sanctuary::definitions {
using Id = std::int32_t;
using Word = std::uint32_t;
using SalvageRow = std::array<Id, 4>;

struct Item {
    Id gbid, level;
    SalvageRow overrides;
    Id actor = -1, type = -1, item_level = 0, sockets = 0, stack = 1, gold = 0;
    Id base = -1, set = -1, random_treasure = -1;
    Word flags = 0;
};
using Items = std::map<Id, Item>;

struct Drop {
    Id kind, child;
    float chance;
    Id weight, quality, label, second_label, condition, item, affix_count;
    std::array<Id, 6> affixes;
    Id random_affixes, random_delta, minimum_legendary, bound, major, minor;
    Id quantity, delta;
    std::array<Word, 5> mask;
    Id stack, boss;
    float gold;
    Id ignore_ranges;
};
struct Treasure {
    float no_drop;
    Id choose, level, ancient;
    std::vector<Drop> drops;
};
struct Condition {
    Id kind, target;
    std::array<float, 4> parameters;
    Id power;
};
struct Action {
    Word priority, warmup, warmup_delta, weight;
    std::array<Condition, 5> conditions;
    Id power, movement, target;
    Word cooldown, cooldown_delta;
    Id cooldown_type, next_state;
};
struct State { std::array<std::vector<Action>, 2> decisions; };
struct Behavior { std::array<Id, 8> states; };
struct Skill { float minimum, maximum; Word weight; float timer; };
struct Monster {
    std::array<Skill, 8> skills;
    std::array<Id, 5> treasure;
    float no_drop, flee, flee_min, flee_delta;
    std::array<Id, 6> behaviors;
    std::array<Id, 8> movement;
    std::array<Id, 3> targets;
    Id cap_state;
};
static_assert(sizeof(Drop) == 132 && sizeof(Action) == 184 && sizeof(Skill) == 16);
static_assert(sizeof(Monster) == 236 && sizeof(Item) == 64 && sizeof(Behavior) == 32);

inline void check(bool valid) {
    if (!valid) throw std::logic_error("invalid definition");
}

// Only fixed-width little-endian fields. Offsets inside SNO payloads are
// relative to the body, after the 16-byte file envelope.
class Reader {
protected:
    const char* data;
    std::size_t size;
    template<class Byte>
    explicit Reader(const std::vector<Byte>& input)
        : data(reinterpret_cast<const char*>(input.data())), size(input.size()) {
        static_assert(sizeof(Byte) == 1);
    }
public:
    template<class T> T read(std::size_t at) const {
        static_assert(std::is_trivially_copyable_v<T>);
        check(at <= size && sizeof(T) <= size - at);
        T result;
        std::memcpy(&result, data + at, sizeof(T));
        return result;
    }
    template<class T> std::vector<T> rows(std::size_t start, std::size_t bytes,
                                          std::size_t limit = 1024) const {
        check(start <= size && bytes <= size - start && bytes % sizeof(T) == 0 &&
              bytes / sizeof(T) <= limit);
        std::vector<T> values(bytes / sizeof(T));
        if (bytes) std::memcpy(values.data(), data + start, bytes);
        return values;
    }
protected:
    template<class T> std::vector<T> block(std::size_t descriptor, std::size_t minimum,
                                           std::size_t count_at) const {
        auto offset = read<Word>(16 + descriptor), length = read<Word>(20 + descriptor);
        auto count = read<Word>(16 + count_at);
        // Some builds populate the runtime count only after deserialization.
        check(!count || (length / sizeof(T) == count && length % sizeof(T) == 0));
        if (!length) return {};
        check(offset >= minimum && offset % 4 == 0 && offset <= size - 16);
        return rows<T>(16ull + offset, length, 16384);
    }
    static void add(Items& result, const Item& item) {
        check(item.gbid != -1 && item.level >= 0 && item.actor >= -1 && item.random_treasure >= -1 &&
              item.item_level >= 0 && item.stack >= 0 && item.sockets >= 0);
        for (Id id : item.overrides) check(id >= -1);
        check(result.emplace(item.gbid, item).second);
    }
    Id item_id(std::size_t at, std::size_t names_start) const {
        std::size_t offset = read<Word>(at), length = read<Word>(at + 4);
        check(length >= 2 && length <= 256 && offset >= names_start && offset <= size - 16 &&
              length <= size - 16 - offset);
        const auto* name = data + 16 + offset;
        check(name[length - 1] == 0);
        // Console GBIDs use the case-insensitive asset name, not the
        // uninitialized runtime ID stored in the row.
        Word id = 0;
        for (std::size_t i = 0; i + 1 < length; ++i) {
            unsigned char c = name[i];
            check(c != 0 && c < 128);
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            id = 33u * id + c;
        }
        return static_cast<Id>(id);
    }
    Items items() const {
        std::size_t offset = read<Word>(56), length = read<Word>(60);
        constexpr std::size_t stride = 800;
        check(offset >= 568 && offset % 4 == 0 && offset <= size - 16 &&
              length && length <= size - 16 - offset && length % stride == 0);
        Items result;
        for (std::size_t pos = 16 + offset; pos < 16 + offset + length; pos += stride) {
            auto field = [&](int displacement) { return read<Id>(pos + displacement); };
            Item item{item_id(pos, offset + length), field(96), {field(140), field(144), field(148), -1}};
            item.actor = field(24);
            item.type = field(28);
            item.flags = read<Word>(pos + 32);
            item.item_level = field(44);
            item.sockets = field(68);
            item.stack = field(72);
            item.gold = field(76);
            item.base = field(128);
            item.set = field(132);
            item.random_treasure = field(136);
            add(result, item);
        }
        return result;
    }
    static Treasure validate(Treasure table) {
        check(std::isfinite(table.no_drop) && table.no_drop >= 0 && table.choose >= -1 && table.choose <= 3);
        for (const auto& d : table.drops) {
            check(d.kind >= -1 && d.kind <= 4 && d.weight >= 0 && d.condition >= -1 &&
                  std::isfinite(d.chance) && d.chance >= 0 && std::isfinite(d.gold) &&
                  d.affix_count >= 0 && d.affix_count <= 6 && d.quantity >= 0 && d.delta >= 0);
            if (d.kind == 0) check(d.child >= 0);
            if (d.kind == 2) check(d.item != -1);
        }
        return table;
    }
    static State validate(State state) {
        for (const auto& decision : state.decisions)
            for (const auto& action : decision) {
                check(action.power >= -1 && action.next_state >= -1 && action.next_state < 8);
                for (const auto& condition : action.conditions) {
                    check(condition.power >= -1);
                    for (auto parameter : condition.parameters) check(std::isfinite(parameter));
                }
            }
        return state;
    }
    static Behavior validate(Behavior behavior) {
        for (Id id : behavior.states) check(id >= -1);
        return behavior;
    }
    static Monster validate(Monster monster) {
        for (Id id : monster.treasure) check(id >= -1);
        for (Id id : monster.behaviors) check(id >= -1);
        check(monster.cap_state >= -1);
        for (float v : {monster.no_drop, monster.flee, monster.flee_min, monster.flee_delta})
            check(std::isfinite(v));
        for (const auto& s : monster.skills)
            check(std::isfinite(s.minimum) && std::isfinite(s.maximum) && std::isfinite(s.timer));
        return monster;
    }
    Monster monster() const {
        check(size >= 16 + 0x558);
        Monster m{};
        m.skills = read<decltype(m.skills)>(16 + 0x31c);
        m.treasure = read<decltype(m.treasure)>(16 + 0x39c);
        m.no_drop = read<float>(16 + 0x3b0);
        m.flee = read<float>(16 + 0x3b4);
        m.flee_min = read<float>(16 + 0x3b8);
        m.flee_delta = read<float>(16 + 0x3bc);
        m.behaviors = read<decltype(m.behaviors)>(16 + 0x3dc);
        m.movement = read<decltype(m.movement)>(16 + 0x3f4);
        m.targets = read<decltype(m.targets)>(16 + 0x458);
        m.cap_state = read<Id>(16 + 0x548);
        return validate(m);
    }
};
} // namespace sanctuary::definitions
