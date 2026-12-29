// The gateway with made-up tables, the same checks as tools/test_pc_gateway.py.
#include "gateway/gateway.hpp"
#include "gateway/scores.hpp"
#include "play/private_address.hpp"
#include "play/settings.hpp"
#include <cstdio>
#include <cstdlib>
#include <iostream>

using namespace sanctuary::gateway;

namespace {
int failures = 0;

#define CHECK(condition)                                                              \
    do {                                                                              \
        if (!(condition)) {                                                           \
            std::cerr << __FILE__ << ":" << __LINE__ << ": failed: " #condition "\n"; \
            ++failures;                                                               \
        }                                                                             \
    } while (0)

const char* kAttributes =
    "    { 1, FastAttribValue(0), -1, 1, 1, \"\", \"\", \"Pet_Owner\", AttributeCompressorBoundedInt::Register(-1, 4), 0 },\n"
    "    { 2, FastAttribValue(0), -1, 1, 1, \"\", \"\", \"With Space\", AttributeCompressorFloatVariable::Register(), 0 },\n";

std::string number_field(int low = 0, int high = 0, int flags = 1) {
    return "field\t0\t1\t0\t" + std::to_string(low) + "\t" + std::to_string(high) + "\t" + std::to_string(flags) +
           "\t-1\t0\t0";
}

// A join, a version, a text message, an attribute, a new player and actors.
std::string table_text(int limit, int players, const std::vector<std::string>& second) {
    const std::string end = "field\t1\t1\t0\t0\t0\t0\t-1\t0\t0", header = "field\t3\t1\t0\t0\t0\t1\t-1\t0\t0";
    std::vector<std::string> parts = {"hash\t7", "type\t0\tDT_INT\t0", "type\t1\tDT_NULL\t0", "type\t2\tDT_CHARARRAY\t0",
                                      "type\t3\tRequiredMessageHeader\t1", number_field(0, limit, 17)};
    parts.insert(parts.end(), second.begin(), second.end());
    const std::vector<std::string> rest = {
        end, "type\t4\tJoin\t1", header, number_field(), number_field(), number_field(), number_field(), number_field(),
        number_field(), end, "type\t5\tVersionsMessage\t1", header, number_field(), number_field(),
        "field\t2\t1\t0\t0\t0\t1\t32\t0\t0", end, "type\t6\tPlayerText\t1", header, number_field(0, players, 17),
        "field\t2\t1\t0\t0\t0\t1\t16\t0\t0", end, "type\t7\tNetAttributeKeyValue\t1",
        "field\t8\t0\t0\t0\t1048575\t17\t-1\t0\t0", number_field(0, 1485, 17), end, "type\t8\tDT_OPTIONAL\t0",
        "type\t9\tAttributeSetValueMessage\t1", header, number_field(), "field\t7\t1\t0\t0\t0\t1\t-1\t0\t0", end,
        "type\t10\tGameAccountHandle\t1", number_field(), number_field(), end, "type\t11\tNewPlayerMessage\t1", header,
        number_field(), number_field(), "field\t10\t1\t0\t0\t0\t1\t-1\t0\t0", end, "type\t12\tActorMessage\t1", header,
        number_field(), number_field(), end, "type\t13\tFlippyMessage\t1", header, number_field(), number_field(),
        number_field(), end};
    parts.insert(parts.end(), rest.begin(), rest.end());
    for (const auto& [n, t] : std::vector<std::pair<int, int>>{{16, 4}, {18, 4}, {20, 5}, {30, 6}, {46, 11}, {63, 12},
                                                               {64, 12}, {80, 9}, {149, 13}, {436, 6}})
        parts.push_back("message\t" + std::to_string(n) + "\t" + std::to_string(t));
    std::string text;
    for (const auto& part : parts) text += part + "\n";
    return text;
}

Value list(std::vector<Value> items) { return Value::items(std::move(items)); }
Value n(int64_t value) { return Value::of(value); }
Value header(int number, bool console) { return console ? list({n(number), n(0)}) : list({n(number)}); }

Table::Message decode(const Table& table, const std::string& framed) {
    const auto packet = framed.substr(4);
    Reader reader(packet);
    auto found = table.decode(reader);
    if (!found) throw FormatError("nothing decoded");
    return *found;
}
}  // namespace

int main() {
    {  // Seasons and events reach the game server only through the allow list.
        using namespace sanctuary::settings;
        CHECK(environment({}) == "Perk.CommunityEventEnabled=1");
        CHECK(environment({{"communityEvent", 0}}) == "Perk.CommunityEventEnabled=0");
        CHECK(environment({{"bonusExperience", 150}, {"season", 30}, {"darkening", -1}}) ==
              "OnlineService.Season.Num=30 OnlineService.AnniversaryEvent.Status=-1 "
              "Perk.CommunityEventEnabled=1 Perk.CommunityEventXP=1.50");
        CHECK(environment({{"bonusGold", 5}}) == "Perk.CommunityEventEnabled=1 Perk.CommunityEventGoldFind=0.05");
        CHECK(environment({{"allFollowers", 1}, {"experienceRate", 250}, {"legendaryDropRate", 10000}}) ==
              "Perk.CommunityEventEnabled=1 Sanctuary.ExperienceRate=2.50 "
              "Sanctuary.LegendaryDropRate=100.00 Sanctuary.AllFollowers=1");
        CHECK(parse_value(*find("experienceRate"), "0") == 0 && !parse_value(*find("itemDropRate"), "10001"));
        const Setting& season = *find("season");
        CHECK(parse_value(season, "30") == 30 && !parse_value(season, "0") && !parse_value(season, "100") &&
              !parse_value(season, "3x") && !parse_value(season, "") && !parse_value(season, "-"));
        CHECK(parse_value(*find("darkening"), "-1") == -1 && !find("Perk.CommunityEventEnabled"));
        for (const auto& setting : kSettings)
            CHECK(setting.fallback >= setting.low && setting.fallback <= setting.high &&
                  std::string(setting.game).find(' ') == std::string::npos);
    }
    {  // Only private IPv4 addresses can host friends.
        using namespace sanctuary::address;
        uint32_t a = 0;
        for (const char* ok : {"192.168.1.20", "10.0.0.5", "172.16.0.1", "172.31.255.254", "100.64.0.1", "100.127.3.4"})
            CHECK(private_host(ok, a) && format_ipv4(a) == ok);
        for (const char* no : {"127.0.0.1", "8.8.8.8", "172.32.0.1", "100.128.0.1", "192.169.0.1", "0.0.0.0", "", "1.2.3",
                               "1.2.3.4.5", "192.168.01.2", "192.168.1.256", "192.168.1.2 ", "10.0.0.x", "::1",
                               "us.actual.battle.net"})
            CHECK(!private_host(no, a));
    }
    const Table console(table_text(595, 3, {"field\t0\t1\t0\t0\t255\t17\t-1\t0\t0"}), Attributes(kAttributes));
    const Table pc(table_text(560, 7, {}), Attributes(kAttributes, {{"Pet_Owner", {-1, 8}}}));
    auto quiet = [](const std::string&) {};

    {  // Bits fill from the low end.
        Writer writer;
        writer.put(16, 10);
        writer.put(1, 3);
        CHECK(writer.data == std::string("\x04\x04", 2));
        Reader reader(writer.data);
        CHECK(reader.get(10) == 16);
        CHECK(reader.get(3) == 1);
    }
    {  // Message numbers.
        const int numbers[] = {434, 435, 436, 505, 534, 582, 589, 595}, expected[] = {434, 0, 435, 504, 505, 553, 554, 560};
        for (int i = 0; i < 8; ++i) CHECK(to_pc(numbers[i]) == expected[i]);
        CHECK(to_pc(249) == 0);
        CHECK(from_pc(504) == 505);
    }
    {  // Text and header are translated.
        Session session(console, pc, quiet);
        const auto sent = session.from_server(frame(console, 30, list({header(30, true), n(3), Value::text("Hello")})).substr(4));
        CHECK(sent.size() == 1);
        const auto message = decode(pc, sent.at(0));
        CHECK(message.number == 30);
        CHECK(message.value == list({list({n(30)}), n(3), Value::text("Hello")}));
    }
    {  // Attribute values are repacked.
        Session session(console, pc, quiet);
        const std::pair<int, Packed> cases[] = {{1, {-1, 4}}, {2, {1, 0x3C00}}, {2, {0, 0x3F800000}}};
        for (const auto& [key, packed] : cases) {
            Extra extra;
            extra.values = {packed};
            const auto sent = session.from_server(
                frame(console, 80, list({header(80, true), n(9), list({Value{}, n(key)})}), extra).substr(4));
            CHECK(sent.size() == 1);
            const auto message = decode(pc, sent.at(0));
            CHECK(message.extra.values.size() == 1 && message.extra.values[0] == packed);
        }
    }
    {  // A console-only message is dropped.
        Session session(console, pc, quiet);
        CHECK(session.from_server(frame(console, 436, list({header(436, true), n(0), Value::text("")})).substr(4)).empty());
    }
    {  // The join answers both sides.
        Session session(console, pc, quiet);
        const auto packets =
            session.from_client(frame(pc, 16, list({header(16, false), n(1), n(1), n(0), n(2), n(7), n(99)})).substr(4));
        const auto back = decode(pc, packets.back.at(0));
        CHECK(back.value[1] == n(99) && back.value[2] == n(7));
        CHECK(decode(console, packets.out.at(1)).number == 18);
        CHECK(packets.out.at(0) == std::string(7, '\0') + "\x01");
    }
    {  // The player's own hero gets the login account.
        Session session(console, pc, quiet);
        session.from_client(frame(pc, 16, list({header(16, false), n(5), n(1), n(0), n(2), n(7), n(99)})).substr(4));
        const int64_t cases[][3] = {{6, 800, 800}, {5, 900, 1}, {5, 900, 1}};
        for (const auto& c : cases) {
            const auto sent = session.from_server(
                frame(console, 46, list({header(46, true), n(0), n(c[0]), list({n(c[1]), n(17459)})})).substr(4));
            CHECK(decode(pc, sent.at(0)).value == list({list({n(46)}), n(0), n(c[0]), list({n(c[2]), n(17459)})}));
        }
        const auto packets =
            session.from_client(frame(pc, 46, list({header(46, false), n(0), n(5), list({n(1), n(17459)})})).substr(4));
        CHECK(decode(console, packets.out.at(0)).value[3] == list({n(900), n(17459)}));
    }
    {  // With the saves known, every player's hero shows its owner's account.
        Session session(console, pc, quiet);
        session.account_of = [](int64_t hero) -> int64_t { return hero == 5 ? 3 : hero == 6 ? 4 : 0; };
        session.from_client(frame(pc, 16, list({header(16, false), n(5), n(1), n(0), n(2), n(7), n(99)})).substr(4));
        const int64_t cases[][3] = {{5, 4, 3}, {6, 8, 4}, {9, 12, 12}};
        for (const auto& c : cases) {
            const auto sent = session.from_server(
                frame(console, 46, list({header(46, true), n(0), n(c[0]), list({n(c[1]), n(17459)})})).substr(4));
            CHECK(decode(pc, sent.at(0)).value == list({list({n(46)}), n(0), n(c[0]), list({n(c[2]), n(17459)})}));
        }
        const auto packets =
            session.from_client(frame(pc, 46, list({header(46, false), n(0), n(6), list({n(4), n(17459)})})).substr(4));
        CHECK(decode(console, packets.out.at(0)).value[3] == list({n(8), n(17459)}));
    }
    {  // Actors that the PC lacks are hidden.
        Session session(console, pc, quiet, std::set<int64_t>{100});
        auto sent = [&](int number, std::vector<Value> rest, Extra extra = {}) {
            rest.insert(rest.begin(), header(number, true));
            return session.from_server(frame(console, number, list(rest), extra).substr(4)).size();
        };
        Extra four;
        four.values = {{-1, 4}};
        const auto attribute = list({Value{}, n(1)});
        CHECK(sent(63, {n(7), n(100)}) == 1);
        CHECK(sent(63, {n(8), n(200)}) == 0);
        CHECK(sent(80, {n(7), attribute}, four) == 1);
        CHECK(sent(80, {n(8), attribute}, four) == 0);
        CHECK(sent(64, {n(8), n(0)}) == 0);
        CHECK(sent(63, {n(8), n(100)}) == 1);
        // A number the server gives to an actor the PC has, without a leave message first.
        CHECK(sent(63, {n(9), n(200)}) == 0);
        CHECK(sent(63, {n(9), n(100)}) == 1);
        CHECK(sent(80, {n(9), attribute}, four) == 1);
        // A drop in the air keeps its trail and loses an actor the PC lacks.
        auto drop = [&](int64_t actor) {
            const auto out = session.from_server(frame(console, 149, list({header(149, true), n(7), n(50), n(actor)})).substr(4));
            return static_cast<int32_t>(decode(pc, out.at(0)).value[3].integer());
        };
        CHECK(drop(100) == 100);
        CHECK(drop(200) == -1);
    }
    {  // Damaged input.
        bool thrown = false;
        try {
            Frames().feed(std::string("\xff\xff\xff\xff", 4));
        } catch (const FormatError&) {
            thrown = true;
        }
        CHECK(thrown);
        thrown = false;
        try {
            const auto framed = frame(pc, 30, list({header(30, false), n(3), Value::text("Hello")}));
            const auto cut = framed.substr(4, 3);
            Reader reader(cut);
            pc.decode(reader);
        } catch (const FormatError&) {
            thrown = true;
        }
        CHECK(thrown);
        Frames frames;
        CHECK(frames.feed(std::string("\0\0\0", 3)).empty());
        const auto packets = frames.feed(std::string("\x05" "A", 2));
        CHECK(packets.size() == 1 && packets[0] == "A");
    }
    {  // Field pairing follows difflib: an inserted field keeps the others paired.
        const auto ops = opcodes({1, 2, 3}, {1, 9, 2, 3});
        CHECK(ops.size() == 3 && ops[0].tag == 'e' && ops[1].tag == 'i' && ops[2].tag == 'e');
        const auto replaced = opcodes({1, 2, 3}, {1, 4, 3});
        CHECK(replaced.size() == 3 && replaced[1].tag == 'r');
    }
    {  // Rift scores: the inflater reads stored, fixed and dynamic blocks.
        using sanctuary::gateway::scores::Inflater;
        const std::string stored("\x78\x01\x01\x06\x00\xf9\xff\x73\x74\x6f\x72\x65\x64\x09\x3c\x02\x92", 17);
        CHECK(Inflater::zlib(stored) == "stored");
        const std::string dynamic(
            "\x78\xda\xed\xc7\xa1\x0d\x00\x30\x08\x00\xb0\x5b\x09\x41\x21\x26\x50\x7c\xcf\x1b\x13\xad\x6b\x54\x4f\xbe"
            "\x9c\xae\xd8\x0d\x11\x11\x11\x11\x11\xf9\x31\x07\xa4\xa6\xe6\x13", 42);
        std::string expected;
        for (int i = 0; i < 3000; ++i) expected += static_cast<char>('a' + (i * i + 3 * i) % 26);
        CHECK(Inflater::zlib(dynamic) == expected);
        bool refused = false;
        try { Inflater::zlib(dynamic, 100); } catch (const std::runtime_error&) { refused = true; }
        CHECK(refused);
        // A compressed PostScore: board 30, scope 6, score 123456, timestamp 99, partition 7.
        const std::string message(
            "\x0a\x27\x00\x08\x5a\x12\x22\x78\xda\xe3\x90\x13\x60\x93\x60\x54\x74\x78\xc4\xc8\x00\x02\x9a\xc9\x0c\x10"
            "\x60\xc4\xc4\xc1\xe8\xc0\xce\x41\x81\x2c\x00\x7d\xb4\x07\xfc", 41);
        const auto posted = sanctuary::gateway::scores::parse(message);
        CHECK(posted.leaderboard == 30 && posted.scope == 6 && posted.partition == 7);
        CHECK(posted.score == 123456 && posted.timestamp == 99 && posted.metadata == std::string("\x08\x01", 2));
        // An uncompressed one is read as it is.
        const std::string plain("\x0a\x04\x08\x02\x10\x03", 6);
        const auto simple = sanctuary::gateway::scores::parse(plain);
        CHECK(simple.leaderboard == 2 && simple.scope == 3);
    }
    if (failures) std::cerr << failures << " checks failed\n";
    else std::cout << "gateway: all checks passed\n";
    return failures ? 1 : 0;
}
