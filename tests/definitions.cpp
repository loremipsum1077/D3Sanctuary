#include "definitions/registry.hpp"
#include <limits>

using namespace sanctuary::definitions;
namespace fs = std::filesystem;
using Buffer = std::vector<char>;

template<class T> void append(Buffer& data, T value) {
    auto p = reinterpret_cast<const char*>(&value);
    data.insert(data.end(), p, p + sizeof(T));
}
void field(Buffer& data, const std::string& text) {
    append(data, static_cast<unsigned>(text.size()));
    data.insert(data.end(), text.begin(), text.end());
}
void save(const fs::path& file, const Buffer& data) {
    std::ofstream out(file, std::ios::binary);
    check(bool(out.write(data.data(), data.size())));
}
void compact(Buffer& manifest, Id group, Id id, Id kind, Id offset, Buffer payload) {
    append(manifest, char(4));
    field(manifest, key(group, id));
    field(manifest, "custom");
    field(manifest, "{}");
    append(manifest, unsigned(20 + payload.size()));
    append(manifest, std::array<Id, 5>{1, kind, id, offset, Id(20 + payload.size() - offset)});
    manifest.insert(manifest.end(), payload.begin(), payload.end());
}

template<class T> void put(Buffer& bytes, std::size_t at, T value) {
    check(at + sizeof(value) <= bytes.size());
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}
void gameplay_fields() {
    auto file = [](Id version, std::size_t body) {
        Buffer data(16 + body);
        put(data, 0, 0xDEADBEEFu);
        put(data, 4, version);
        put(data, 16, 7);
        return data;
    };
    auto invalid = [](const Buffer& bytes, Id group) {
        try { Bytes(bytes).console(group, 7); }
        catch (const std::logic_error&) { return true; }
        return false;
    };
    for (int platform : {0, 1}) {
        auto table = file(2466 + platform, 1371);
        put(table, 28, 2);
        put(table, 56, 568);
        put(table, 60, 800);
        put(table, 584, 1368);
        put(table, 588, 3);
        put(table, 584 + 24, 21);
        put(table, 584 + 44, 55);
        put(table, 584 + 96, 42);
        put(table, 584 + 148, 123);
        put(table, 16 + 1368, 'A');
        put(table, 16 + 1369, 'b');
        auto items = std::get<Items>(Bytes(table).console(20, 7));
        auto& item = items.at(3299);
        check(item.actor == 21 && item.item_level == 55 && item.level == 42 &&
              item.overrides[2] == 123 && item.overrides[3] == -1);
        table.back() = 'X';
        check(invalid(table, 20));
        put(table, 584, 0xfffffff0u);
        check(invalid(table, 20));

        auto treasure = file(58 + platform, 56 + 132);
        put(treasure, 28, 0.25f);
        put(treasure, 32, 1);
        put(treasure, 56, 56);
        put(treasure, 60, 132);
        put(treasure, 72, 2);
        put(treasure, 72 + 32, 3299);
        put(treasure, 72 + 88, 5);
        auto tc = std::get<Treasure>(Bytes(treasure).console(52, 7));
        check(tc.no_drop == 0.25f && tc.choose == 1 && tc.drops.at(0).item == 3299 &&
              tc.drops.at(0).quantity == 5);
        put(treasure, 44, 2);
        check(invalid(treasure, 52));
        put(treasure, 44, 1);
        put(treasure, 60, 131);
        check(invalid(treasure, 52));

        auto state = file(34 + platform, 64 + 184);
        put(state, 72, 64);
        put(state, 76, 184);
        put(state, 80 + 16 + 8, 3.5f);
        put(state, 80 + 156, 101);
        put(state, 80 + 168, 90);
        put(state, 80 + 180, 3);
        auto ai = std::get<State>(Bytes(state).console(4, 7));
        auto& action = ai.decisions[1].at(0);
        check(ai.decisions[0].empty() && action.power == 101 && action.cooldown == 90 &&
              action.next_state == 3 && action.conditions[0].parameters[0] == 3.5f);
        put(state, 80 + 16 + 8, std::numeric_limits<float>::infinity());
        check(invalid(state, 4));

        auto monster = file(1498 + platform, 0x558);
        put(monster, 16 + 0x31c + 8, 17);
        put(monster, 16 + 0x3a0, 5);
        put(monster, 16 + 0x3dc, 8);
        put(monster, 16 + 0x548, 9);
        auto m = std::get<Monster>(Bytes(monster).console(25, 7));
        check(m.skills[0].weight == 17 && m.treasure[1] == 5 && m.behaviors[0] == 8 && m.cap_state == 9);
        monster.pop_back();
        check(invalid(monster, 25));
        put(monster, 4, 0);
        check(std::holds_alternative<std::monostate>(Bytes(monster).console(25, 7)));
    }
}


int main() {
    gameplay_fields();
    const auto root = fs::absolute("definition-test-data");
    fs::create_directories(root);
    auto file = root / "table.bin";
    Buffer console;
    append(console, 0x31503344u);
    append(console, 2);
    for (auto platform : {"Switch", "PS4"}) {
        append(console, char(1));
        field(console, key(20, platform[0] == 'S' ? 10 : 11));
        field(console, platform);
        field(console, (platform[0] == 'S' ? file : root / "other.bin").u8string());
    }
    save(root / "console.d3p", console);
    DifficultyRow row{2, 1, 0, 0, 0, 1, 0, 0};
    for (int id : {10, 11}) {
        Buffer bytes;
        append(bytes, 0xDEADBEEFu);
        append(bytes, std::array<Id, 7>{2466, 0, 0, id, 0, 0, 28});
        bytes.resize(328);
        append(bytes, 568);
        append(bytes, 64);
        bytes.resize(584);
        append(bytes, row);
        append(bytes, DifficultyRow{});
        save(id == 10 ? file : root / "other.bin", bytes);
        bytes[331] = char(255);
        bool rejected = false;
        try { Bytes(bytes).console(20, id); } catch (const std::logic_error&) { rejected = true; }
        check(rejected);
    }
    save(root / "packs.d3p", {'D','3','P','1',0,0,0,0});
    {
        sanctuary::data::Provider source(root);
        Registry registry(source);
        for (int id : {10, 11}) {
            auto first = registry.balance<Difficulty>(id, 0);
            check(first && first->health == 2 && !registry.balance<Difficulty>(id, 1));
            check(!registry.balance<Difficulty>(id, 2) && !registry.find<Actor>(20, id));
        }
        save(file, {'x'});
        check(registry.balance<Difficulty>(10, 0)->health == 2);
    }

    Buffer manifest;
    append(manifest, 0x31503344u);
    append(manifest, 9);
    Buffer payload;
    row.health = 4;
    append(payload, row);
    compact(manifest, 20, 10, 28, 20, payload);
    row.health = std::numeric_limits<float>::quiet_NaN();
    payload.clear();
    append(payload, row);
    compact(manifest, 20, 11, 28, 20, payload);
    payload.clear();
    append(payload, std::array<float, 6>{0,0,0,1,1,1});
    append(payload, 13);
    compact(manifest, 33, 12, 1, 44, payload);
    append(payload, 99);
    compact(manifest, 33, 14, 1, 44, payload);
    payload.clear();
    append(payload, 3.f);
    append(payload, Circle{1,2,3});
    compact(manifest, 24, 13, 2, 24, payload);
    payload.clear();
    append(payload, Actor{2,1,5,45});
    compact(manifest, 1, 15, 3, 20, payload);
    payload.clear();
    append(payload, SalvageRow{1,2,3,4});
    compact(manifest, 20, 16, 29, 20, payload);
    payload.clear();
    Item item{7,2,{-1,-1,-1,-1}};
    append(payload, item);
    append(payload, Item{8, 1, {-1,-1,-1,999}});
    compact(manifest, 20, 17, 5, 20, payload);
    append(payload, item);
    compact(manifest, 20, 18, 5, 20, payload);
    save(root / "packs.d3p", manifest);
    sanctuary::data::Provider source(root);
    Registry registry(source);
    check(registry.balance<Difficulty>(10, 0)->health == 4);
    check(registry.inspect(key(20, 11)).status == Status::invalid);
    check(registry.find<Scene>(33, 12) && registry.find<Markers>(24, 13));
    check(!registry.find<Scene>(33, 14) && registry.inspect(key(33, 14)).unresolved.count(key(24, 99)));
    check(registry.inspect(key(1, 15)).unresolved.count(key(4, 45)));
    check(registry.inspect(key(20, 16)).unresolved.size() == 4);
    check(registry.item(17, 7)->level == 2 && !registry.item(17, 8));
    check(!registry.item(18, 7));
    check(registry.item(7) && !registry.item(8) && !registry.find<Items>(20, 17));
    Salvage levels{{1,2,3,4}, {5,6,7,8}};
    check(salvage_class(levels, item, Quality::rare) == 7);
    item.overrides[2] = 9;
    check(salvage_class(levels, item, Quality::rare) == 9);
    check(salvage_class(levels, 100, Quality::magic) == 6);
    auto counts = registry.audit();
    check(counts.checked == 9 && counts.parsed == 7 && counts.usable == 3 && counts.invalid == 2);
}
