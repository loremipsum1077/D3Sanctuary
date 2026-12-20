#pragma once
#include "data_json.hpp"
#include "definitions/gameplay.hpp"

namespace sanctuary::data {
template<class T, std::size_t N>
std::array<T, N> slots(const Json& value, const char* key, T fallback = {}) {
    std::array<T, N> out;
    out.fill(fallback);
    std::size_t i = 0;
    for (const auto& item : value.list(key, N)) out[i++] = numeric<T>(item.raw);
    return out;
}

// Build the compact v1 record consumed by the same validator as legacy packs.
inline std::vector<char> compile_definition(const std::string& key, const Json& v) {
    using namespace definitions;
    if (v.raw.front() != '{' || !v.has("$definition")) return {};
    struct Format { int group, kind, offset; };
    static const std::map<std::string, Format> formats{
        {"scene",{33,1,44}}, {"markers",{24,2,24}}, {"actor",{1,3,20}},
        {"items",{20,5,20}}, {"treasure",{52,6,36}}, {"monster",{25,7,20}},
        {"behavior",{3,8,20}}, {"state",{4,9,24}},
        {"difficulty",{20,28,20}}, {"salvage",{20,29,20}}
    };
    auto [group, kind, offset] = formats.at(v.text("$definition"));
    auto id = numeric<Id>(key.substr(key.find('/') + 1));
    require(id >= 0 && key == "sno." + std::to_string(group) + "/" + std::to_string(id));
    std::vector<char> data;
    auto put = [&](const auto& field) {
        static_assert(std::is_trivially_copyable_v<std::decay_t<decltype(field)>>);
        auto p = reinterpret_cast<const char*>(&field);
        data.insert(data.end(), p, p + sizeof(field));
    };
    put(std::array<Id, 5>{1, kind, id, offset, 0});
    auto floats = [&](const Json& values, std::size_t n) {
        require(values.list().size() == n);
        for (const auto& item : values.elements) put(numeric<float>(item.raw));
    };
    if (kind == 3) {
        floats(v.at("bounds"), 3);
        put(numeric<Id>(v.at("state").raw));
    } else if (kind == 6) {
        put(v.real("noDrop"));
        put(v.id("choose", 0));
        put(v.id("level"));
        put(v.id("ancient"));
        for (const auto& r : v.list("rows", 1024)) {
            put(Drop{numeric<Id>(r.at("kind").raw), r.id("child"), r.real("chance", 1),
                r.id("weight", 1), r.id("quality"), r.id("label"), r.id("secondLabel"),
                r.id("condition"), r.id("item"), Id(r.list("affixes", 6).size()),
                slots<Id,6>(r,"affixes",-1), r.id("randomAffixes",0), r.id("randomDelta",0),
                r.id("minimumLegendary",0), r.id("bound",0), r.id("major",0), r.id("minor",0),
                r.id("quantity",1), r.id("delta",0), slots<Word,5>(r,"mask"),
                r.id("stack",0), r.id("boss",0), r.real("gold",1), r.id("ignoreRanges",0)});
        }
    } else if (kind == 7) {
        Monster monster{{}, slots<Id,5>(v,"treasure",-1), v.real("noDrop",1),
            v.real("flee"), v.real("fleeMin"), v.real("fleeDelta"), slots<Id,6>(v,"behaviors",-1),
            slots<Id,8>(v,"movement",-1), slots<Id,3>(v,"targets",-1), v.id("capState")};
        std::size_t i = 0;
        for (const auto& s : v.list("skills", 8))
            monster.skills[i++] = {s.real("min"), s.real("max"), s.word("weight"), s.real("timer")};
        put(monster);
    } else if (kind == 8) {
        put(slots<Id,8>(v,"states",-1));
    } else if (kind == 9) {
        const auto& decisions = v.at("decisions").list(2);
        require(!decisions.empty());
        put(Word(decisions.front().list().size()));
        for (const auto& decision : decisions) {
            for (const auto& a : decision.list()) {
                Action action{a.word("priority"), a.word("warmup"), a.word("warmupDelta"),
                    a.word("weight",1), {}, a.id("power"), a.id("movement"), a.id("target"),
                    a.word("cooldown"), a.word("cooldownDelta"), a.id("cooldownType"), a.id("nextState")};
                action.conditions.fill(Condition{-1,-1,{},-1});
                std::size_t i = 0;
                for (const auto& c : a.list("conditions",5))
                    action.conditions[i++] = {c.id("kind"), c.id("target"),
                        slots<float,4>(c,"parameters"), c.id("power")};
                put(action);
            }
        }
    } else {
        if (kind == 1) floats(v.at("bounds"), 6);
        if (kind == 2) put(numeric<float>(v.at("broadcast").raw));
        const auto& rows = v.at("rows").list();
        require(kind < 4 || !rows.empty());
        for (const auto& r : rows) {
            switch (kind) {
            case 1: put(numeric<Id>(r.raw)); break;
            case 2: floats(r,3); break;
            case 5:
                put(Item{numeric<Id>(r.at("gbid").raw), numeric<Id>(r.at("level").raw),
                    slots<Id,4>(r,"overrides",-1), r.id("actor"), r.id("type"),
                    r.id("itemLevel",0), r.id("sockets",0), r.id("stack",1), r.id("gold",0),
                    r.id("base"), r.id("set"), r.id("randomTreasure"), r.word("flags")});
                break;
            case 28:
                floats(r.at("scalars"),6);
                put(r.word("platinum"));
                put(r.word("flags"));
                break;
            case 29:
                require(r.list().size() == 4);
                for (const auto& item : r.elements) put(numeric<Id>(item.raw));
                break;
            }
        }
    }
    auto bytes = Word(data.size() - offset);
    std::memcpy(data.data() + 16, &bytes, sizeof bytes);
    return data;
}
} // namespace sanctuary::data
