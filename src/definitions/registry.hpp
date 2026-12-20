#pragma once
#include "../data_provider.hpp"
#include "balance.hpp"
#include <string_view>
#include <set>

namespace sanctuary::definitions {
inline std::string key(Id group, Id id) {
    return "sno." + std::to_string(group) + "/" + std::to_string(id);
}

enum class Status { missing, indexed, unreadable, opaque, invalid, inactive, pending, unresolved, usable };
struct Definition {
    Status status = Status::missing;
    data::Kind source = data::Kind::indexed;
    std::string owner;
    std::size_t bytes = 0;
    Value value;
    std::set<std::string> references, unresolved;
    bool parsed() const { return value.index() != 0; }
    bool usable() const { return status == Status::usable; }
    const char* type() const {
        constexpr const char* names[] = {"unknown", "scene", "markers", "actor", "difficulty", "salvage", "items",
                                         "treasure", "monster", "behavior", "state"};
        return names[value.index()];
    }
    std::size_t rows() const {
        if (auto table = std::get_if<Difficulty>(&value)) return table->size();
        if (auto table = std::get_if<Salvage>(&value)) return table->size();
        if (auto table = std::get_if<Items>(&value)) return table->size();
        if (auto table = std::get_if<Treasure>(&value)) return table->drops.size();
        if (auto state = std::get_if<State>(&value))
            return state->decisions[0].size() + state->decisions[1].size();
        return 0;
    }
};

inline const char* status_name(Status status) {
    switch (status) {
    case Status::missing: return "missing";
    case Status::indexed: return "indexed";
    case Status::unreadable: return "unreadable";
    case Status::opaque: return "unsupported";
    case Status::invalid: return "invalid";
    case Status::inactive: return "inactive";
    case Status::unresolved: return "unresolved";
    case Status::usable: return "usable";
    default: return "pending";
    }
}

struct Issue {
    std::string record, owner, dependency;
    bool custom;
    Status status;
    const char* reason;
};

struct Coverage {
    std::size_t blocked = 0, unsupported = 0, inactive = 0;
    std::vector<Issue> issues;
    std::size_t checked = 0, available = 0, parsed = 0, usable = 0, invalid = 0;
    void add(const Definition& result) {
        ++checked;
        blocked += result.status == Status::unresolved;
        unsupported += result.status == Status::opaque;
        inactive += result.status == Status::inactive;
        available += result.bytes != 0;
        parsed += result.parsed();
        usable += result.usable();
        invalid += result.status == Status::invalid || result.status == Status::unreadable;
    }
};

// One immutable provider selection per session. Only decoded values and
// diagnostics survive a lookup, never the backing archive or raw payload.
class Registry {
    const data::Provider& provider;
    std::mutex mutex;
    std::map<std::string, Definition> cache;
    std::map<Id, const Item*> by_gbid;
    bool indexed_items = false;

    static Id number(std::string_view text) {
        Id result = -1;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, result);
        check(parsed.ec == std::errc{} && parsed.ptr == end && result >= 0);
        return result;
    }
    static Value decode(std::string_view name, const data::Record& record) {
        if (name.substr(0, 4) != "sno.") return {};
        if (record.kind == data::Kind::json && record.definition.empty()) return {};
        name = name.substr(0, name.find('@'));
        auto slash = name.find('/');
        auto group = number(name.substr(4, slash - 4)), id = number(name.substr(slash + 1));
        if (!record.definition.empty()) return Bytes(record.definition).compact(group, id);
        Bytes input(record.bytes);
        if (record.kind == data::Kind::loose) return input.console(group, id);
        if (record.bytes.size() < 4) return {};
        auto magic = input.read<std::uint32_t>(0);
        if (magic == 0xDEADBEEF) return input.console(group, id);
        if (magic == 1 && (group == 1 || group == 3 || group == 4 || group == 20 ||
                           group == 24 || group == 25 || group == 33 || group == 52))
            return input.compact(group, id);
        return {};
    }
    Definition& load(const std::string& name) {
        auto found = cache.find(name);
        if (found != cache.end()) return found->second;
        Definition result;
        std::optional<data::Record> record;
        try {
            record = provider.load(name);
        } catch (const std::runtime_error&) {
            auto source = provider.winner(name);
            result.source = source.first;
            result.owner = source.second;
            result.status = Status::unreadable;
            return cache.emplace(name, std::move(result)).first->second;
        }
        if (!record) {
            if (provider.indexed(name)) result.status = Status::indexed;
            return cache.emplace(name, std::move(result)).first->second;
        }
        result.bytes = record->bytes.size();
        result.source = record->kind;
        result.owner = record->owner;
        try {
            result.value = decode(name, *record);
            result.status = result.parsed() ? Status::usable : Status::opaque;
        } catch (const std::logic_error&) {
            result.status = Status::invalid;
        }
        record.reset();
        if (auto scene = std::get_if<Scene>(&result.value))
            for (Id marker : scene->markers) result.references.insert(key(24, marker));
        if (auto actor = std::get_if<Actor>(&result.value))
            result.references.insert(key(4, actor->state));
        if (auto table = std::get_if<Salvage>(&result.value)) {
            for (const auto& row : *table)
                for (Id id : row) if (id >= 0) result.references.insert(key(52, id));
            if (result.references.empty()) result.status = Status::inactive;
        }

        auto link = [&](Id group, Id id) {
            if (id >= 0) result.references.insert(key(group, id));
        };
        if (auto items = std::get_if<Items>(&result.value)) {
            for (const auto& pair : *items) {
                link(52, pair.second.random_treasure);
                for (Id id : pair.second.overrides) link(52, id);
            }
        }
        if (auto treasure = std::get_if<Treasure>(&result.value))
            for (const auto& drop : treasure->drops) {
                if (drop.kind == 0) link(52, drop.child);
                if (drop.kind == 2) result.references.insert("gbid/" + std::to_string(drop.item));
            }
        if (auto monster = std::get_if<Monster>(&result.value)) {
            for (Id id : monster->behaviors) link(3, id);
            for (Id id : monster->treasure) link(52, id);
            link(4, monster->cap_state);
        }
        if (auto behavior = std::get_if<Behavior>(&result.value))
            for (Id id : behavior->states) link(4, id);

        if (!result.references.empty()) result.status = Status::pending;
        return cache.emplace(name, std::move(result)).first->second;
    }

    // A drop needs the item itself, not its eventual salvage rewards.
    // Index only winning balance tables, on the first specific-item lookup.
    const Item* lookup(Id gbid) {
        if (!indexed_items) {
            provider.each_available([&](const std::string& name) {
                if (name.compare(0, 7, "sno.20/") != 0) return;
                auto items = std::get_if<Items>(&load(name).value);
                if (!items) return;
                for (const auto& pair : *items) {
                    auto added = by_gbid.emplace(pair.first, &pair.second);
                    if (!added.second) added.first->second = nullptr; // ambiguous across tables
                }
            });
            indexed_items = true;
        }
        auto found = by_gbid.find(gbid);
        return found == by_gbid.end() ? nullptr : found->second;
    }

    const Definition& resolve(const std::string& name) {
        auto& root = load(name);
        if (root.status != Status::pending) return root;
        // Iterative postorder keeps deeply nested pack trees off the call
        // stack. A link to an active ancestor is an unresolved cycle.
        struct Frame {
            Definition& entry;
            std::set<std::string>::const_iterator next;
            explicit Frame(Definition& value) : entry(value), next(value.references.begin()) {
                entry.status = Status::unresolved;
            }
        };
        std::vector<Frame> stack;
        stack.emplace_back(root);
        while (!stack.empty()) {
            auto& frame = stack.back();
            if (frame.next == frame.entry.references.end()) {
                if (frame.entry.unresolved.empty()) frame.entry.status = Status::usable;
                stack.pop_back();
                continue;
            }
            const auto& ref = *frame.next;
            if (ref.compare(0, 5, "gbid/") == 0) {
                if (!lookup(static_cast<Id>(std::stoi(ref.substr(5))))) frame.entry.unresolved.insert(ref);
            } else {
                auto& dependency = load(ref);
                if (dependency.status == Status::pending) {
                    stack.emplace_back(dependency);
                    continue;
                }
                if (!dependency.usable()) frame.entry.unresolved.insert(ref);
            }
            ++frame.next;
        }
        return root;
    }

    const Item* usable_item(const Item* row) {
        if (!row) return nullptr;
        auto ready = [&](Id id) { return id == -1 || resolve(key(52, id)).usable(); };
        if (!ready(row->random_treasure)) return nullptr;
        for (Id id : row->overrides) if (!ready(id)) return nullptr;
        return row;
    }
public:
    explicit Registry(const data::Provider& source) : provider(source) {}
    const Definition& inspect(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex);
        return resolve(name);
    }
    template<class T> const T* find(Id group, Id id) {
        const auto& entry = inspect(key(group, id));
        return entry.usable() ? std::get_if<T>(&entry.value) : nullptr;
    }
    template<class Table> const typename Table::value_type* balance(Id id, std::size_t row) {
        auto table = find<Table>(20, id);
        return table ? balance_row(*table, row) : nullptr;
    }
    const Item* item(Id table_id, Id gbid) {
        std::lock_guard<std::mutex> lock(mutex);
        auto items = std::get_if<Items>(&load(key(20, table_id)).value);
        return items ? usable_item(item_by_gbid(*items, gbid)) : nullptr;
    }
    const Item* item(Id gbid) {
        std::lock_guard<std::mutex> lock(mutex);
        return usable_item(lookup(gbid));
    }
    void summarize(Coverage& counts, const std::string& name) {
        const auto& entry = inspect(name);
        counts.add(entry);
        if (entry.status != Status::invalid && entry.status != Status::unreadable &&
            entry.status != Status::unresolved) return;
        // Bound output even for very large catalogs. Prefer direct read and
        // format errors over downstream references, then sort by record key.
        auto at = counts.issues.begin();
        bool indirect = entry.status == Status::unresolved;
        for (; at != counts.issues.end(); ++at) {
            bool other = at->status == Status::unresolved;
            if (indirect != other ? !indirect : name < at->record) break;
        }
        if (at == counts.issues.end() && counts.issues.size() == 12) return;
        Issue issue{name, entry.owner, {}, entry.source != data::Kind::loose, entry.status, ""};
        if (indirect) {
            issue.dependency = *entry.unresolved.begin();
            issue.reason = issue.dependency.compare(0, 5, "gbid/") == 0
                ? "item" : status_name(inspect(issue.dependency).status);
        }
        counts.issues.insert(at, std::move(issue));
        if (counts.issues.size() > 12) counts.issues.pop_back();
    }
    Coverage audit() {
        Coverage counts;
        provider.each_available([&](const auto& name) { summarize(counts, name); });
        return counts;
    }
};
} // namespace sanctuary::definitions
