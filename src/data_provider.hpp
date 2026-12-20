#pragma once

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <utility>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace sanctuary {
namespace data {
namespace fs = std::filesystem;

enum class Kind : unsigned char { indexed, loose, json, resource };
struct Record {
    Kind kind;
    std::string owner;
    std::vector<char> bytes, definition;
};

struct Counts {
    std::size_t indexed = 0, loose = 0, custom = 0, missing = 0;
};

// Configured packs live in memory. Open external
// resources only when requested. A provider represents one saved selection.
class Provider {
    void configure(const fs::path& path);
    struct Entry {
        Kind kind;
        std::string owner;
        fs::path path;
        std::streamoff offset = 0;
        std::uint32_t size = 0, compiled = 0;
        std::shared_ptr<const Record> payload{};
    };
    struct Slot {
        bool indexed = false;
        std::vector<Entry> layers;
    };
    std::unordered_map<std::string, Slot> slots;
    std::map<std::string, Counts> totals;
    mutable std::ifstream packs;
    mutable std::mutex io;

    static std::uint32_t number(std::istream& stream) {
        unsigned char b[4];
        if (!stream.read(reinterpret_cast<char*>(b), 4)) throw std::runtime_error("short manifest");
        return b[0] | (b[1] << 8) | (b[2] << 16) | (std::uint32_t(b[3]) << 24);
    }
    static std::string text(std::istream& stream, std::size_t limit) {
        const auto length = number(stream);
        if (length > limit) throw std::runtime_error("invalid field size");
        std::string value(length, '\0');
        if (!stream.read(value.data(), length) || value.find('\0') != std::string::npos)
            throw std::runtime_error("invalid field");
        return value;
    }
    void mount(std::ifstream& stream, const fs::path& file, bool custom) {
        if (!fs::exists(file)) return;
        stream.open(file, std::ios::binary | std::ios::ate);
        const auto end = stream.tellg();
        stream.seekg(0);
        if (number(stream) != 0x31503344) throw std::runtime_error("unknown provider version");
        auto count = number(stream);
        if (count > 4000000) throw std::runtime_error("too many entries");
        while (count--) {
            int tag = stream.get();
            if (tag < 0 || tag > 4 || (tag >= 2) != custom) throw std::runtime_error("invalid source");
            auto key = text(stream, 512);
            auto slash = key.find('/');
            if (slash == 0 || slash == std::string::npos || slash + 1 == key.size())
                throw std::runtime_error("invalid key");
            auto& slot = slots[key];
            if (tag == 0) {
                slot.indexed = true;
                continue;
            }
            Entry entry{tag == 4 ? Kind::json : static_cast<Kind>(tag), text(stream, 128), {}};
            if (entry.kind == Kind::json) {
                entry.size = number(stream);
                entry.offset = stream.tellg();
                if (!entry.size || entry.size > 256u * 1024 * 1024) throw std::runtime_error("invalid value");
                stream.seekg(entry.size, std::ios::cur);
                if (tag == 4) {
                    entry.compiled = number(stream);
                    if (entry.compiled < 20 || entry.compiled > 512 * 1024) throw std::runtime_error("invalid definition size");
                    stream.seekg(entry.compiled, std::ios::cur);
                }
                if (!stream || stream.tellg() > end) throw std::runtime_error("short value");
            } else {
                entry.path = fs::u8path(text(stream, 131072));
                if (!entry.path.is_absolute()) throw std::runtime_error("relative resource");
            }
            slot.layers.push_back(std::move(entry));
        }
        if (stream.tellg() != end) throw std::runtime_error("unexpected trailing data");
    }

    static bool matches_header(const std::string& key, const std::vector<char>& bytes) {
        if (bytes.size() < 20 || key.compare(0, 4, "sno.") != 0) return false;
        auto value = [&](int at) {
            auto p = reinterpret_cast<const unsigned char*>(bytes.data() + at);
            return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24);
        };
        auto id = key.substr(key.find('/') + 1);
        auto locale = id.find('@');
        if (locale != std::string::npos) id.resize(locale);
        std::uint32_t expected = 0;
        auto end = id.data() + id.size();
        auto parsed = std::from_chars(id.data(), end, expected);
        return parsed.ec == std::errc{} && parsed.ptr == end &&
               value(0) == 0xDEADBEEF && value(16) == expected;
    }

    const Entry* resolve(const std::string& key) const {
        auto it = slots.find(key);
        if (it == slots.end() || it->second.layers.empty()) return nullptr;
        return &it->second.layers.front();
    }

public:
    explicit Provider(const fs::path& folder) {
        auto config = folder / "data-sources.json";
        if (fs::exists(config)) configure(config);
        else {
            mount(packs, folder / "packs.d3p", true);
            std::ifstream console;
            mount(console, folder / "console.d3p", false);
        }
        // Coverage counts IDs, not language variants. Preserve explicit
        // @locale lookups and give locale-only records a stable default.
        std::map<std::string, std::string> localized;
        for (const auto& pair : slots) {
            auto at = pair.first.find('@');
            if (at == std::string::npos || pair.second.layers.empty()) continue;
            auto locale = pair.first.substr(at + 1);
            auto& selected = localized[pair.first.substr(0, at)];
            if (selected.empty() || locale == "enUS" || (selected != "enUS" && locale < selected))
                selected = locale;
        }
        for (const auto& pair : localized) {
            auto& layers = slots[pair.first].layers;
            if (layers.empty() || layers.back().kind != Kind::loose)
                layers.push_back(slots.at(pair.first + "@" + pair.second).layers.front());
        }
        // A base pack override also replaces each registered locale variant.
        for (auto& pair : slots) {
            auto locale = pair.first.find('@');
            if (locale == std::string::npos) continue;
            auto base = slots.find(pair.first.substr(0, locale));
            if (base == slots.end()) continue;
            auto& variants = pair.second.layers;
            auto insert = variants.begin();
            for (const auto& source : base->second.layers) {
                if (source.kind == Kind::loose) break;
                insert = variants.insert(insert, source) + 1;
            }
        }
        for (const auto& pair : slots) {
            if (pair.first.find('@') != std::string::npos) continue;
            const auto& slot = pair.second;
            auto& c = totals[pair.first.substr(0, pair.first.find('/'))];
            c.indexed += slot.indexed;
            if (slot.layers.empty()) ++c.missing;
            else if (slot.layers.front().kind == Kind::loose) ++c.loose;
            else ++c.custom;
        }
    }

    const auto& categories() const { return totals; }
    template<class Visit> void each_available(Visit visit) const {
        for (const auto& pair : slots)
            if (!pair.second.layers.empty() && pair.first.find('@') == std::string::npos)
                visit(pair.first);
    }
    bool indexed(const std::string& key) const {
        auto it = slots.find(key);
        return it != slots.end() && it->second.indexed;
    }
    std::pair<Kind, std::string> winner(const std::string& key) const {
        const auto* entry = resolve(key);
        if (!entry) return {Kind::indexed, {}};
        return {entry->kind, entry->owner};
    }
    std::vector<std::string> sources(const std::string& key) const {
        std::vector<std::string> result;
        auto it = slots.find(key);
        if (it != slots.end())
            for (const auto& entry : it->second.layers) result.push_back(entry.owner);
        return result;
    }
    std::optional<Record> load(const std::string& key) const {
        auto entry = resolve(key);
        if (!entry) return std::nullopt;
        if (entry->payload) return *entry->payload;
        Record result{entry->kind, entry->owner, {}, {}};
        if (entry->kind == Kind::json) {
            std::lock_guard<std::mutex> lock(io);
            packs.clear();
            packs.seekg(entry->offset);
            result.bytes.resize(entry->size);
            if (!packs.read(result.bytes.data(), entry->size)) throw std::runtime_error("short value");
            if (entry->compiled) {
                packs.seekg(4, std::ios::cur);
                result.definition.resize(entry->compiled);
                if (!packs.read(result.definition.data(), entry->compiled)) throw std::runtime_error("short definition");
            }
        } else {
            std::ifstream file(entry->path, std::ios::binary | std::ios::ate);
            std::streamoff length = file.tellg();
            if (length <= 0 || length > 256 * 1024 * 1024) throw std::runtime_error("unreadable resource");
            file.seekg(0);
            result.bytes.resize(static_cast<std::size_t>(length));
            if (!file.read(result.bytes.data(), length)) throw std::runtime_error("short resource");
            if (entry->kind == Kind::loose && !matches_header(key, result.bytes))
                throw std::runtime_error("definition ID mismatch");
        }
        return result;
    }
};
} // namespace data
} // namespace sanctuary
