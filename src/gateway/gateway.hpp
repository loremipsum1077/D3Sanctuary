#pragma once
// Translate between a PC client and the Switch-data server on this computer.
//
// The server speaks the console message format on one loopback port and the PC
// client connects to another one. Both message tables are generated from the
// player's own files (see docs/PLAY.md). This is the native form of the first
// gateway, tools/pc_gateway.py, and keeps its behavior.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace sanctuary::gateway {

constexpr uint32_t kLimit = 1u << 20;
constexpr int64_t kBounded = 1 << 4, kVariableCount = 1 << 3, kFloat16 = 1 << 7;
constexpr int kJoinPc = 16, kJoinConsole = 18, kVersions = 20, kEstablished = 41, kNewPlayer = 46;
constexpr int kRiftPostScore = 527;
constexpr int kGetAchievements = 451, kAchievements = 452;
constexpr int kPreloadActor = 5, kEnterActor = 63, kLeaveActor = 64, kFlippy = 149;
constexpr int64_t kLoginAccount = 1;  // The first account, when the saves are not known.

// Console numbers of messages that only the console client handles, such as
// saving on the device. The PC client ends the game when it gets one of them.
inline bool console_only(int number) {
    static const std::set<int> numbers = [] {
        std::set<int> set{13, 15, 45, 364, 418, 456, 457, 545, 573};
        for (int n = 436; n < 448; ++n) set.insert(n);
        return set;
    }();
    return numbers.count(number) != 0;
}

class FormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The PC number of a console message, or 0 when the PC has none.
inline int to_pc(int number) {
    if (number <= 0) return 0;
    if (number <= 434) return number == 249 || number == 250 ? 0 : number;
    const int ranges[][3] = {{436, 505, 1}, {534, 582, 29}, {589, 595, 35}};
    for (const auto& r : ranges)
        if (r[0] <= number && number <= r[1]) return number - r[2];
    return 0;
}

inline int from_pc(int number) {
    static const std::map<int, int> numbers = [] {
        std::map<int, int> map;
        for (int n = 1; n < 596; ++n)
            if (const int pc = to_pc(n)) map[pc] = n;
        return map;
    }();
    const auto found = numbers.find(number);
    return found == numbers.end() ? 0 : found->second;
}

inline int bit_length(int64_t value) {
    uint64_t magnitude = value < 0 ? 0 - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
    int bits = 0;
    while (magnitude) ++bits, magnitude >>= 1;
    return bits;
}

inline int64_t signed32(int64_t value) {
    const auto low = static_cast<uint32_t>(value);
    return static_cast<int64_t>(static_cast<int32_t>(low));
}

// Bits fill each byte from the low end. Values start with their high part.
class Reader {
public:
    explicit Reader(const std::string& data) : data_(data), size_(data.size() * 8) {}

    uint64_t get(int bits) {
        if (used_ + static_cast<size_t>(bits) > size_) throw FormatError("the message is too short");
        uint64_t value = 0;
        while (bits) {
            const int at = static_cast<int>(used_ & 7);
            const int take = std::min(8 - at, bits);
            const auto byte = static_cast<unsigned char>(data_[used_ >> 3]);
            value = value << take | ((byte >> at) & ((1u << take) - 1));
            used_ += static_cast<size_t>(take);
            bits -= take;
        }
        return value;
    }

    std::string get_bytes(uint64_t count) {
        used_ = (used_ + 7) & ~static_cast<size_t>(7);
        const size_t start = used_ >> 3;
        if (count > data_.size() || start + count > data_.size()) throw FormatError("the message is too short");
        used_ += static_cast<size_t>(count) * 8;
        return data_.substr(start, static_cast<size_t>(count));
    }

    size_t used() const { return used_; }
    void seek(size_t used) { used_ = used; }
    size_t size() const { return size_; }

private:
    const std::string& data_;
    size_t used_ = 0, size_;
};

class Writer {
public:
    void put(uint64_t value, int bits) {
        if (bits < 64) value &= (uint64_t{1} << bits) - 1;
        while (bits) {
            const int at = static_cast<int>(used_ & 7);
            if (!at) data.push_back('\0');
            const int take = std::min(8 - at, bits);
            bits -= take;
            const auto part = static_cast<unsigned>((value >> bits) & ((1u << take) - 1));
            data.back() = static_cast<char>(static_cast<unsigned char>(data.back()) | (part << at));
            used_ += static_cast<size_t>(take);
        }
    }

    void put_bytes(const std::string& bytes) {
        data += bytes;
        used_ = data.size() * 8;
    }

    std::string data;

private:
    size_t used_ = 0;
};

// A decoded message: numbers, texts, lists and absent optionals.
struct Value {
    enum class Kind : uint8_t { none, integer, bytes, list };
    Kind kind = Kind::none;
    int64_t number = 0;
    std::string bytes;
    std::vector<Value> list;

    static Value of(int64_t n) { Value v; v.kind = Kind::integer; v.number = n; return v; }
    static Value text(std::string b) { Value v; v.kind = Kind::bytes; v.bytes = std::move(b); return v; }
    static Value items(std::vector<Value> l = {}) { Value v; v.kind = Kind::list; v.list = std::move(l); return v; }
    bool is_none() const { return kind == Kind::none; }
    bool is_int() const { return kind == Kind::integer; }

    const Value& operator[](size_t i) const {
        if (kind != Kind::list || i >= list.size()) throw FormatError("a message has fewer fields than expected");
        return list[i];
    }
    Value& operator[](size_t i) {
        if (kind != Kind::list || i >= list.size()) throw FormatError("a message has fewer fields than expected");
        return list[i];
    }
    int64_t integer() const {
        if (kind != Kind::integer) throw FormatError("a field is not a number");
        return number;
    }
    bool operator==(const Value& o) const {
        return kind == o.kind && number == o.number && bytes == o.bytes && list == o.list;
    }
};

// An attribute value as packed: `brief` is the FloatVariable size bit, or -1.
struct Packed {
    int brief = -1;
    uint64_t value = 0;
    bool operator==(const Packed& o) const { return brief == o.brief && value == o.value; }
};

// What follows the fields: blob bytes, attribute values, or nothing.
struct Extra {
    bool has_bytes = false;
    std::string bytes;
    std::vector<Packed> values;
};

// How each attribute value is packed, from the recovered definition list.
class Attributes {
public:
    Attributes(const std::string& text, const std::map<std::string, std::pair<int64_t, int64_t>>& ranges = {}) {
        static const std::regex line_pattern(
            R"re(^\s*\{ (\d+), .*"([^"]+)", AttributeCompressor(\w+)::Register\((.*?)\))re");
        std::istringstream lines(text);
        std::string line;
        std::smatch match;
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!std::regex_search(line, match, line_pattern)) continue;
            Kind kind;
            kind.name = match[3].str();
            if (kind.name == "BoundedInt") {
                const auto values = match[4].str();
                const auto comma = values.find(", ");
                if (comma == std::string::npos) continue;
                kind.bounds = {std::stoll(values.substr(0, comma)), std::stoll(values.substr(comma + 2))};
            }
            const auto range = ranges.find(match[2].str());
            if (range != ranges.end()) kind.bounds = range->second;
            kinds_[std::stoi(match[1].str())] = kind;
        }
    }

    Packed read(int64_t number, Reader& reader) const {
        const auto& kind = find(number);
        if (kind.name == "BoundedInt")
            return {-1, static_cast<uint64_t>(static_cast<int64_t>(reader.get(bit_length(kind.bounds->second - kind.bounds->first))) +
                                              kind.bounds->first)};
        if (kind.name == "FloatVariable") {
            const int brief = static_cast<int>(reader.get(1));
            return {brief, reader.get(brief ? 16 : 32)};
        }
        return {-1, reader.get(kind.name == "Float16" ? 16 : 32)};
    }

    void write(int64_t number, const Packed& packed, Writer& writer) const {
        const auto& kind = find(number);
        if (kind.name == "BoundedInt") {
            const auto value = static_cast<int64_t>(packed.value);
            if (value < kind.bounds->first || value > kind.bounds->second)
                throw FormatError("attribute " + std::to_string(number) + " is out of range: " + std::to_string(value));
            writer.put(static_cast<uint64_t>(value - kind.bounds->first),
                       bit_length(kind.bounds->second - kind.bounds->first));
        } else if (kind.name == "FloatVariable") {
            writer.put(static_cast<uint64_t>(packed.brief), 1);
            writer.put(packed.value, packed.brief ? 16 : 32);
        } else {
            writer.put(packed.value, kind.name == "Float16" ? 16 : 32);
        }
    }

    size_t size() const { return kinds_.size(); }

private:
    struct Kind {
        std::string name;
        std::optional<std::pair<int64_t, int64_t>> bounds;
    };

    const Kind& find(int64_t number) const {
        const auto found = kinds_.find(static_cast<int>(number));
        if (found == kinds_.end()) throw FormatError("unknown attribute " + std::to_string(number));
        if (found->second.name == "BoundedInt" && !found->second.bounds)
            throw FormatError("attribute " + std::to_string(number) + " has no bounds");
        return found->second;
    }

    std::unordered_map<int, Kind> kinds_;
};

// One column list of a "field" line: type, element, offset, low, high, flags, count, ...
using Field = std::vector<int64_t>;

inline int64_t column(const Field* field, size_t i) {
    if (!field || field->size() <= i) throw FormatError("a table field is incomplete");
    return (*field)[i];
}

// One side's message types. The game server and tools/pc_messages.py write these.
class Table {
public:
    Table(const std::string& text, Attributes attributes) : attributes_(std::move(attributes)) {
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> values;
            size_t start = 0;
            for (size_t tab; (tab = line.find('\t', start)) != std::string::npos; start = tab + 1)
                values.push_back(line.substr(start, tab - start));
            values.push_back(line.substr(start));
            const auto kind = values[0];
            if (kind == "hash" && values.size() > 1) {
                hash = std::stoll(values[1]);
            } else if (kind == "type" && values.size() > 2) {
                types_.push_back({values[2], {}});
            } else if (kind == "field" && !types_.empty()) {
                Field field;
                for (size_t i = 1; i < values.size(); ++i) field.push_back(std::stoll(values[i]));
                types_.back().fields.push_back(field);
            } else if (kind == "message" && values.size() > 2) {
                messages[std::stoi(values[1])] = std::stoi(values[2]);
            }
        }
        header_ = -1;
        for (size_t i = 0; i < types_.size(); ++i)
            if (types_[i].name == "RequiredMessageHeader") {
                header_ = static_cast<int>(i);
                break;
            }
        if (header_ < 0) throw FormatError("the table has no message header");
    }

    const std::string& name(int64_t index) const {
        if (index < 0 || static_cast<size_t>(index) >= types_.size()) throw FormatError("unknown type");
        return types_[static_cast<size_t>(index)].name;
    }

    // The last field of each type marks its end.
    std::vector<Field> fields(int64_t index) const {
        name(index);
        const auto& all = types_[static_cast<size_t>(index)].fields;
        return all.empty() ? std::vector<Field>{} : std::vector<Field>(all.begin(), all.end() - 1);
    }

    std::tuple<std::string, std::string, int64_t> signature(const Field& field) const {
        return {name(column(&field, 0)), name(column(&field, 1)), column(&field, 6)};
    }

    static std::optional<std::pair<int64_t, int64_t>> bounds(const Field* field) {
        if (!field || !(column(field, 5) & kBounded)) return std::nullopt;
        return std::make_pair(signed32(column(field, 3)), signed32(column(field, 4)));
    }

    int bits(const std::string& name, const Field* field) const {
        if (name == "DT_INT64" || name == "DT_SNONAME_HANDLE") return 64;
        const auto range = bounds(field);
        if (range && (name == "DT_INT" || name == "DT_BYTE" || name == "DT_ENUM" || name == "DT_DATAID"))
            return bit_length(range->second - range->first);
        if (name == "DT_BYTE") return 8;
        if (name == "DT_FLOAT") return column(field, 5) & kFloat16 ? 16 : 32;
        return 32;
    }

    Value read(int64_t index, const Field* field, Reader& reader) const {
        const auto& kind = name(index);
        const auto children = fields(index);
        if (!children.empty()) {
            Value out = Value::items();
            for (const auto& child : children) out.list.push_back(read(child[0], &child, reader));
            return out;
        }
        if (kind == "DT_OPTIONAL") return reader.get(1) ? read(column(field, 1), field, reader) : Value{};
        if (kind == "DT_FIXEDARRAY") {
            int64_t count = column(field, 6);
            if (column(field, 5) & kVariableCount) {
                const auto used = static_cast<int64_t>(reader.get(bit_length(count)));
                if (used > count) throw FormatError("an array is too long");
                count = used;
            }
            Value out = Value::items();
            for (int64_t i = 0; i < count; ++i) out.list.push_back(read(column(field, 1), field, reader));
            return out;
        }
        if (kind == "DT_CHARARRAY") return Value::text(reader.get_bytes(reader.get(bit_length(column(field, 6)))));
        if (kind == "DT_VECTOR3D" || kind == "DT_IVECTOR2D") {
            Value out = Value::items();
            for (int i = 0; i < (kind == "DT_VECTOR3D" ? 3 : 2); ++i)
                out.list.push_back(Value::of(static_cast<int64_t>(reader.get(32))));
            return out;
        }
        const int size = bits(kind, field);
        auto value = static_cast<int64_t>(reader.get(size));
        const auto range = bounds(field);
        if (range && size < 32) {
            value += range->first;
            if (value > range->second) throw FormatError(kind + " is out of range: " + std::to_string(value));
        }
        return Value::of(value);
    }

    Value empty(int64_t index, const Field* field) const {
        const auto& kind = name(index);
        const auto children = fields(index);
        if (!children.empty()) {
            Value out = Value::items();
            for (const auto& child : children) out.list.push_back(empty(child[0], &child));
            return out;
        }
        if (kind == "DT_OPTIONAL") return {};
        if (kind == "DT_FIXEDARRAY") {
            Value out = Value::items();
            if (!(column(field, 5) & kVariableCount))
                for (int64_t i = 0; i < column(field, 6); ++i) out.list.push_back(empty(column(field, 1), field));
            return out;
        }
        if (kind == "DT_CHARARRAY") return Value::text("");
        if (kind == "DT_VECTOR3D" || kind == "DT_IVECTOR2D")
            return Value::items(std::vector<Value>(kind == "DT_VECTOR3D" ? 3 : 2, Value::of(0)));
        const auto range = bounds(field);
        return Value::of(range ? std::max(range->first, std::min<int64_t>(0, range->second)) : 0);
    }

    void write(int64_t index, const Field* field, const Value& value, Writer& writer) const {
        const auto& kind = name(index);
        const auto children = fields(index);
        if (!children.empty()) {
            if (value.kind != Value::Kind::list) throw FormatError("a field is not a list");
            const size_t count = std::min(children.size(), value.list.size());
            for (size_t i = 0; i < count; ++i) write(children[i][0], &children[i], value.list[i], writer);
        } else if (kind == "DT_OPTIONAL") {
            writer.put(!value.is_none(), 1);
            if (!value.is_none()) write(column(field, 1), field, value, writer);
        } else if (kind == "DT_FIXEDARRAY") {
            if (value.kind != Value::Kind::list) throw FormatError("a field is not a list");
            if (column(field, 5) & kVariableCount) writer.put(value.list.size(), bit_length(column(field, 6)));
            for (const auto& part : value.list) write(column(field, 1), field, part, writer);
        } else if (kind == "DT_CHARARRAY") {
            if (value.kind != Value::Kind::bytes) throw FormatError("a field is not a text");
            if (static_cast<int64_t>(value.bytes.size()) >= column(field, 6)) throw FormatError("a text is too long");
            writer.put(value.bytes.size(), bit_length(column(field, 6)));
            writer.put_bytes(value.bytes);
        } else if (kind == "DT_VECTOR3D" || kind == "DT_IVECTOR2D") {
            if (value.kind != Value::Kind::list) throw FormatError("a field is not a list");
            for (const auto& part : value.list) writer.put(static_cast<uint64_t>(part.integer()), 32);
        } else {
            const int size = bits(kind, field);
            const auto range = bounds(field);
            int64_t number = value.integer();
            if (range && size < 32) {
                number = signed32(number);
                if (number < range->first || number > range->second)
                    throw FormatError(kind + " is out of range: " + std::to_string(number));
                number -= range->first;
            }
            writer.put(static_cast<uint64_t>(number), size);
        }
    }

    std::string label(int number) const {
        const auto found = messages.find(number);
        return found == messages.end() ? "unknown" : name(found->second);
    }

    struct Message {
        int number;
        Value value;
        Extra extra;
    };

    // The next message, or nothing at the end of a packet.
    std::optional<Message> decode(Reader& reader) const {
        if (reader.size() - reader.used() < 8) return std::nullopt;
        const size_t start = reader.used();
        const auto number = static_cast<int>(read(header_, nullptr, reader)[0].integer());
        if (!number) return std::nullopt;
        const auto found = messages.find(number);
        if (found == messages.end()) throw FormatError("unknown message " + std::to_string(number));
        reader.seek(start);
        Message message{number, read(found->second, nullptr, reader), {}};
        const auto kind = label(number);
        if (kind == "GenericBlobMessage" || kind == "ChunkMessage") {
            message.extra.has_bytes = true;
            message.extra.bytes = reader.get_bytes(static_cast<uint64_t>(message.value[1].integer()));
        } else if (kind == "AttributeSetValueMessage") {
            message.extra.values.push_back(attributes_.read(message.value[2][1].integer(), reader));
        } else if (kind == "AttributesSetValuesMessage") {
            for (const auto& key : message.value[2].list) message.extra.values.push_back(attributes_.read(key[1].integer(), reader));
        }
        return message;
    }

    void encode(int number, const Value& value, const Extra& extra, Writer& writer) const {
        const auto found = messages.find(number);
        if (found == messages.end()) throw FormatError("unknown message " + std::to_string(number));
        Value copy = value;
        copy[0][0] = Value::of(number);
        write(found->second, nullptr, copy, writer);
        if (extra.has_bytes) {
            writer.put_bytes(extra.bytes);
        } else if (!extra.values.empty()) {
            const bool one = label(number) == "AttributeSetValueMessage";
            const auto& keys = one ? std::vector<Value>{value[2]} : value[2].list;
            const size_t count = std::min(keys.size(), extra.values.size());
            for (size_t i = 0; i < count; ++i) attributes_.write(keys[i][1].integer(), extra.values[i], writer);
        }
    }

    int64_t hash = 0;
    std::map<int, int> messages;  // Message number to type.

private:
    struct Type {
        std::string name;
        std::vector<Field> fields;
    };
    std::vector<Type> types_;
    int header_ = 0;
    Attributes attributes_;
};

// The opcodes of Python's difflib.SequenceMatcher without junk, which the first
// gateway used to pair fields. Keeping the same algorithm keeps the pairs.
struct Opcode {
    char tag;  // 'e'qual, 'r'eplace, 'd'elete, 'i'nsert
    size_t i1, i2, j1, j2;
};

inline std::vector<Opcode> opcodes(const std::vector<int>& a, const std::vector<int>& b) {
    std::map<int, std::vector<size_t>> b2j;
    for (size_t j = 0; j < b.size(); ++j) b2j[b[j]].push_back(j);
    auto longest = [&](size_t alo, size_t ahi, size_t blo, size_t bhi) {
        size_t besti = alo, bestj = blo, bestsize = 0;
        std::map<size_t, size_t> j2len;
        for (size_t i = alo; i < ahi; ++i) {
            std::map<size_t, size_t> next;
            const auto found = b2j.find(a[i]);
            if (found != b2j.end())
                for (size_t j : found->second) {
                    if (j < blo) continue;
                    if (j >= bhi) break;
                    const auto previous = j ? j2len.find(j - 1) : j2len.end();
                    const size_t k = next[j] = (previous == j2len.end() ? 0 : previous->second) + 1;
                    if (k > bestsize) besti = i - k + 1, bestj = j - k + 1, bestsize = k;
                }
            j2len = std::move(next);
        }
        while (besti > alo && bestj > blo && a[besti - 1] == b[bestj - 1]) --besti, --bestj, ++bestsize;
        while (besti + bestsize < ahi && bestj + bestsize < bhi && a[besti + bestsize] == b[bestj + bestsize]) ++bestsize;
        return std::make_tuple(besti, bestj, bestsize);
    };
    std::vector<std::tuple<size_t, size_t, size_t>> blocks;
    std::vector<std::tuple<size_t, size_t, size_t, size_t>> queue{{0, a.size(), 0, b.size()}};
    while (!queue.empty()) {
        const auto [alo, ahi, blo, bhi] = queue.back();
        queue.pop_back();
        const auto [i, j, k] = longest(alo, ahi, blo, bhi);
        if (k) {
            blocks.emplace_back(i, j, k);
            if (alo < i && blo < j) queue.emplace_back(alo, i, blo, j);
            if (i + k < ahi && j + k < bhi) queue.emplace_back(i + k, ahi, j + k, bhi);
        }
    }
    std::sort(blocks.begin(), blocks.end());
    std::vector<std::tuple<size_t, size_t, size_t>> merged;
    size_t i1 = 0, j1 = 0, k1 = 0;
    for (const auto& [i2, j2, k2] : blocks) {
        if (i1 + k1 == i2 && j1 + k1 == j2) {
            k1 += k2;
        } else {
            if (k1) merged.emplace_back(i1, j1, k1);
            i1 = i2, j1 = j2, k1 = k2;
        }
    }
    if (k1) merged.emplace_back(i1, j1, k1);
    merged.emplace_back(a.size(), b.size(), 0);
    std::vector<Opcode> out;
    size_t i = 0, j = 0;
    for (const auto& [ai, bj, size] : merged) {
        char tag = 0;
        if (i < ai && j < bj) tag = 'r';
        else if (i < ai) tag = 'd';
        else if (j < bj) tag = 'i';
        if (tag) out.push_back({tag, i, ai, j, bj});
        i = ai + size, j = bj + size;
        if (size) out.push_back({'e', ai, i, bj, j});
    }
    return out;
}

// Move a decoded message from one table to the other by matching fields.
class Translator {
public:
    Translator(const Table& source, const Table& target) : source_(source), target_(target) {}

    Value message(int number, int other, const Value& value) {
        return move(source_.messages.at(number), nullptr, target_.messages.at(other), nullptr, value);
    }

    std::map<int64_t, int64_t> accounts;  // Account numbers that differ between the two sides.

private:
    // Target field place to source field place.
    const std::map<size_t, size_t>& match(int64_t a, int64_t b) {
        const auto key = std::make_pair(a, b);
        const auto cached = pairs_.find(key);
        if (cached != pairs_.end()) return cached->second;
        std::map<std::tuple<std::string, std::string, int64_t>, int> ids;
        auto id = [&](const auto& signature) {
            return ids.emplace(signature, static_cast<int>(ids.size())).first->second;
        };
        std::vector<int> left, right;
        for (const auto& field : source_.fields(a)) left.push_back(id(source_.signature(field)));
        for (const auto& field : target_.fields(b)) right.push_back(id(target_.signature(field)));
        std::map<size_t, size_t> found;
        for (const auto& op : opcodes(left, right))
            if (op.tag == 'e' || (op.tag == 'r' && op.i2 - op.i1 == op.j2 - op.j1))
                for (size_t n = 0; n < op.j2 - op.j1; ++n) found[op.j1 + n] = op.i1 + n;
        return pairs_.emplace(key, std::move(found)).first->second;
    }

    Value move(int64_t a, const Field* f, int64_t b, const Field* g, const Value& value) {
        const auto& kind = target_.name(b);
        const auto children = target_.fields(b);
        if (kind == "GameAccountHandle") {
            Value out = value;
            const auto account = out[0].integer();
            const auto mapped = accounts.find(account);
            if (mapped != accounts.end()) out[0] = Value::of(mapped->second);
            return out;
        }
        if (!children.empty()) {
            const auto found = match(a, b);
            const auto fields = source_.fields(a);
            Value out = Value::items();
            for (size_t i = 0; i < children.size(); ++i) {
                const auto at = found.find(i);
                if (at != found.end())
                    out.list.push_back(move(fields[at->second][0], &fields[at->second], children[i][0], &children[i],
                                            value[at->second]));
                else
                    out.list.push_back(target_.empty(children[i][0], &children[i]));
            }
            return out;
        }
        if (kind == "DT_OPTIONAL") return value.is_none() ? Value{} : move(column(f, 1), f, column(g, 1), g, value);
        if (kind == "DT_FIXEDARRAY") {
            if (value.kind != Value::Kind::list) throw FormatError("a field is not a list");
            Value out = Value::items();
            const auto limit = static_cast<size_t>(std::max<int64_t>(0, column(g, 6)));
            for (size_t i = 0; i < value.list.size() && i < limit; ++i)
                out.list.push_back(move(column(f, 1), f, column(g, 1), g, value.list[i]));
            if (!(column(g, 5) & kVariableCount))
                while (out.list.size() < limit) out.list.push_back(target_.empty(column(g, 1), g));
            return out;
        }
        return value;
    }

    const Table& source_;
    const Table& target_;
    std::map<std::pair<int64_t, int64_t>, std::map<size_t, size_t>> pairs_;
};

inline std::string frame(const Table& table, int number, const Value& value, const Extra& extra = {}) {
    Writer writer;
    writer.put(0, 32);
    table.encode(number, value, extra, writer);
    const auto size = static_cast<uint32_t>(writer.data.size());
    for (int i = 0; i < 4; ++i) writer.data[static_cast<size_t>(i)] = static_cast<char>(size >> (24 - 8 * i));
    return writer.data;
}

// Split a byte stream at its 32-bit lengths.
class Frames {
public:
    std::vector<std::string> feed(const std::string& data) {
        pending_ += data;
        std::vector<std::string> packets;
        while (pending_.size() >= 4) {
            uint32_t size = 0;
            for (int i = 0; i < 4; ++i) size = size << 8 | static_cast<unsigned char>(pending_[static_cast<size_t>(i)]);
            if (size < 4 || size > kLimit) throw FormatError("bad packet length " + std::to_string(size));
            if (pending_.size() < size) break;
            packets.push_back(pending_.substr(4, size - 4));
            pending_.erase(0, size);
        }
        return packets;
    }

private:
    std::string pending_;
};

class Session {
public:
    using Log = std::function<void(const std::string&)>;

    Session(const Table& console, const Table& pc, Log log, std::optional<std::set<int64_t>> actors = std::nullopt)
        : console_(console), pc_(pc), log_(std::move(log)), actors_(std::move(actors)), down_(console, pc),
          up_(pc, console) {}

    // The account that owns a hero, or 0 when unknown.
    std::function<int64_t(int64_t)> account_of;
    // Called with the hero and the CompressedPostScore bytes of each rift score
    // the server posts (console message 527, which the PC client lacks).
    std::function<void(int64_t, const std::string&)> score_posted;

    // A message from its field places after the header.
    std::string message(const Table& table, int number, const std::map<size_t, Value>& values) {
        Value value = table.empty(table.messages.at(number), nullptr);
        for (const auto& [place, part] : values) value[place] = part;
        return frame(table, number, value);
    }

    struct Packets {
        std::vector<std::string> back, out;
    };

    // The packets for the client and for the server.
    Packets from_client(const std::string& packet) {
        Packets packets;
        Reader reader(packet);
        while (auto found = pc_.decode(reader)) {
            const int number = found->number;
            const auto& value = found->value;
            if (number == kJoinPc) {
                const auto hero = value[1].integer(), game = value[2].integer(), locale = value[4].integer();
                const auto protocol = value[5].integer(), core = value[6].integer();
                join_ = Join{protocol, core, hero};
                std::ostringstream text;
                text << "join: hero=" << hero << " game=" << game << " locale=" << locale << " protocol=0x" << std::hex
                     << protocol << std::dec << " known_protocol=" << (protocol == pc_.hash ? "True" : "False");
                log_(text.str());
                // The client closes the game unless both values match its own.
                packets.back.push_back(message(pc_, kVersions,
                                               {{1, Value::of(core)}, {2, Value::of(protocol)}, {3, Value::text("2.8.0.99920")}}));
                // The server reads the hero number before the message stream.
                std::string id(8, '\0');
                for (int i = 0; i < 8; ++i)
                    id[static_cast<size_t>(i)] = static_cast<char>(static_cast<uint64_t>(hero) >> (56 - 8 * i));
                packets.out.push_back(id);
                packets.out.push_back(message(console_, kJoinConsole, {{1, Value::of(locale)}}));
                continue;
            }
            note("client", pc_, number);
            const int other = from_pc(number);
            if (!join_ || !console_.messages.count(other)) continue;
            if (other == kGetAchievements) rename_owner(found->extra.bytes, up_.accounts);
            packets.out.push_back(frame(console_, other, up_.message(number, other, value), found->extra));
        }
        return packets;
    }

    std::vector<std::string> from_server(const std::string& packet) {
        std::vector<std::string> out;
        Reader reader(packet);
        while (auto found = console_.decode(reader)) {
            const int number = found->number;
            const auto& value = found->value;
            note("server", console_, number);
            if (number == kRiftPostScore) {
                if (!found->extra.has_bytes) log_("rift score: no data");
                else if (score_posted) score_posted(join_ ? join_->hero : 0, found->extra.bytes);
                continue;
            }
            const int other = to_pc(number);
            if (console_only(number) || !pc_.messages.count(other) || hides(number, value)) continue;
            try {
                if (number == kNewPlayer) {
                    // The server makes up an account number for each player. The
                    // client shows its own hero twice unless it gets the number
                    // from its login, so use the accounts of the saves.
                    const auto hero = value[2].integer(), made_up = value[3][0].integer();
                    int64_t login = account_of ? account_of(hero) : 0;
                    if (!login && join_ && hero == join_->hero) login = kLoginAccount;
                    if (login) {
                        down_.accounts[made_up] = login;
                        up_.accounts[login] = made_up;
                    }
                }
                auto moved = down_.message(number, other, value);
                // A drop flying through the air: without its actor only the trail shows.
                if (number == kFlippy && actors_ && moved.list.size() > 3 && moved[3].is_int() &&
                    !actors_->count(moved[3].number))
                    moved[3] = Value::of(int64_t{-1});
                if (number == kEstablished && join_) moved[3] = Value::of(join_->core);
                if (number == kAchievements) rename_owner(found->extra.bytes, down_.accounts);
                out.push_back(frame(pc_, other, moved, found->extra));
            } catch (const FormatError& error) {
                log_("server message " + std::to_string(number) + " dropped: " + error.what());
            }
        }
        return out;
    }

    size_t total() const {
        size_t sum = 0;
        for (const auto& [key, count] : counts_) sum += count;
        return sum;
    }

private:
    struct Join {
        int64_t protocol, core, hero;
    };

    // Both achievement messages start with the player's GameAccountHandle: field 1,
    // whose own field 1 is the account number (fixed32). The sides number accounts
    // differently, as in the new player message.
    static void rename_owner(std::string& blob, const std::map<int64_t, int64_t>& accounts) {
        if (blob.size() < 7 || blob[0] != 0x0a || blob[2] != 0x0d) return;
        uint32_t account = 0;
        for (int i = 0; i < 4; ++i) account |= static_cast<uint32_t>(static_cast<uint8_t>(blob[3 + static_cast<size_t>(i)])) << (8 * i);
        const auto other = accounts.find(account);
        if (other == accounts.end()) return;
        for (int i = 0; i < 4; ++i)
            blob[3 + static_cast<size_t>(i)] = static_cast<char>(static_cast<uint64_t>(other->second) >> (8 * i));
    }

    // Is this message about an actor that the PC game does not have?
    bool hides(int number, const Value& value) {
        if (value.kind != Value::Kind::list || value.list.size() < 2 || !value.list[1].is_int()) return false;
        const auto actor = value.list[1].number;
        if (actors_ && (number == kPreloadActor || number == kEnterActor) && value.list.size() > 2 &&
            value.list[2].is_int()) {
            if (actors_->count(value.list[2].number)) {
                hidden_.erase(actor);  // The server gave the number of a hidden actor to one the PC game has.
            } else {
                if (lacking_.insert(value.list[2].number).second)
                    log_("hidden: actor " + std::to_string(value.list[2].number) + " is not in the PC game");
                hidden_.insert(actor);
            }
        }
        const bool found = hidden_.count(actor) != 0;
        if (number == kLeaveActor) hidden_.erase(actor);
        return found;
    }

    void note(const char* side, const Table& table, int number) {
        if (++counts_[{side, number}] == 1) log_(std::string(side) + ": " + std::to_string(number) + " " + table.label(number));
    }

    const Table& console_;
    const Table& pc_;
    Log log_;
    std::optional<std::set<int64_t>> actors_;
    std::set<int64_t> hidden_, lacking_;
    Translator down_, up_;
    std::map<std::pair<std::string, int>, size_t> counts_;
    std::optional<Join> join_;
};

}  // namespace sanctuary::gateway
