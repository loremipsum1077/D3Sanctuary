#pragma once
#include "loader.hpp"

namespace sanctuary::definitions {
template<class Table>
const typename Table::value_type* balance_row(const Table& table, std::size_t index) {
    if (index >= table.size()) return nullptr;
    // Some console tables end with an inactive zero-scalar row.
    if constexpr (std::is_same_v<Table, Difficulty>)
        if (table[index].health == 0) return nullptr;
    return &table[index];
}

inline const Item* item_by_gbid(const Items& items, Id gbid) {
    auto found = items.find(gbid);
    return found == items.end() ? nullptr : &found->second;
}

enum class Quality { normal, magic, rare, legendary };
inline Id salvage_class(const Salvage& table, int level, Quality quality, Id override_id = -1) {
    auto column = static_cast<std::size_t>(quality);
    check(!table.empty() && column < 4 && override_id >= -1);
    auto index = level <= 1 ? 0u : static_cast<std::size_t>(level - 1);
    return override_id >= 0 ? override_id : table[index < table.size() ? index : table.size() - 1][column];
}

inline Id salvage_class(const Salvage& table, const Item& item, Quality quality) {
    auto column = static_cast<std::size_t>(quality);
    check(column < item.overrides.size());
    return salvage_class(table, item.level, quality, item.overrides[column]);
}
} // namespace sanctuary::definitions
