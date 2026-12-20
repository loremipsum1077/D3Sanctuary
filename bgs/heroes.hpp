#pragma once
#include "bgs.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace bgs {

struct Hero {
    uint64_t id = 0;
    std::string name;
    uint32_t gbid_class = 0;
    bool hardcore = false;
    bool female = false;
    bool season = false;
    bool solo = false;
};

// The game server keeps progress beside the store: one file for each hero and one
// account file for normal heroes and one for hardcore heroes.
inline std::filesystem::path hero_save_path(const std::filesystem::path& store, uint64_t id) {
    return store.parent_path() / ("hero-" + std::to_string(id) + ".bin");
}
inline std::filesystem::path account_save_path(const std::filesystem::path& store, bool hardcore) {
    return store.parent_path() / (hardcore ? "account-hardcore.bin" : "account.bin");
}
inline std::string read_save(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return {};
    std::ifstream in(path, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in || data.empty()) throw std::runtime_error("cannot read a save file");
    return data;
}
// Keep the previous save as a backup, and never leave a partial one.
inline void write_save(const std::filesystem::path& path, const std::string& data) {
    auto temp = path, backup = path;
    temp += ".tmp";
    backup += ".old";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out || data.empty()) throw std::runtime_error("cannot write a save file");
    }
    if (std::filesystem::exists(path))
        std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::rename(temp, path);
}

// This is local test-account state. The path is supplied by the caller and must
// point to scratch storage outside the source tree.
class HeroStore {
public:
    explicit HeroStore(std::filesystem::path path = {}) : path_(std::move(path)) {
        if (!path_.empty()) load();
    }

    std::vector<Hero> list() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return heroes_;
    }

    uint64_t create(const std::vector<uint8_t>& payload) {
        std::lock_guard<std::mutex> lock(mutex_);
        Hero hero;
        bool name = false, klass = false, hardcore = false, female = false, season = false;
        ProtoReader in(payload);
        while (!in.done()) {
            WireType type;
            auto field = in.tag(type);
            if (field == 1 && type == WireType::Bytes) {
                hero.name = in.str(); name = true;
            } else if (field == 2 && type == WireType::Fixed32) {
                hero.gbid_class = in.fixed32(); klass = true;
            } else if (field >= 3 && field <= 6 && type == WireType::Varint) {
                auto value = in.varint();
                if (value > 1) throw std::runtime_error("invalid hero flags");
                if (field == 3) { hero.hardcore = value; hardcore = true; }
                if (field == 4) { hero.female = value; female = true; }
                if (field == 5) { hero.season = value; season = true; }
                if (field == 6) hero.solo = value;
            } else in.skip(type);
        }
        if (!name || !klass || !hardcore || !female || !season ||
            hero.name.empty() || hero.name.size() > 32 || heroes_.size() >= 10)
            throw std::runtime_error("invalid hero request");
        for (unsigned char c : hero.name)
            if (c < 0x20 || c == 0x7f) throw std::runtime_error("invalid hero name");
        if (std::any_of(heroes_.begin(), heroes_.end(), [&](const Hero& h) { return h.name == hero.name; }))
            throw std::runtime_error("duplicate hero name");
        hero.id = next_id_++;
        heroes_.push_back(hero);
        try { save(); }
        catch (...) { heroes_.pop_back(); --next_id_; throw; }
        return hero.id;
    }

    std::vector<uint8_t> digest_list() const {
        std::lock_guard<std::mutex> lock(mutex_);
        ProtoWriter out;
        for (const auto& hero : heroes_) {
            auto saved = saved_digest(hero);
            out.message_field(1, saved.empty() ? digest(hero) : saved);
        }
        return out.take();
    }

private:
    // The digest inside a saved hero has the level, quest and equipment. The
    // console and PC formats give its fields the same numbers.
    std::vector<uint8_t> saved_digest(const Hero& hero) const {
        if (path_.empty()) return {};
        try {
            const auto data = read_save(hero_save_path(path_, hero.id));
            ProtoReader in(reinterpret_cast<const uint8_t*>(data.data()), data.size());
            while (!in.done()) {
                WireType type;
                const auto field = in.tag(type);
                if (field == 2 && type == WireType::Bytes) {
                    const auto text = in.str();
                    return {text.begin(), text.end()};
                }
                in.skip(type);
            }
        } catch (const std::exception&) {}  // Show the new hero instead.
        return {};
    }

    static std::vector<uint8_t> digest(const Hero& hero) {
        ProtoWriter out;
        out.varint_field(1, 1); // version
        out.message_field(2, d3_entity_id(0, hero.id));
        out.string_field(3, hero.name);
        out.fixed32_field(4, hero.gbid_class);
        out.varint_field(5, 2); // level 1, sint32 zigzag encoded
        // The class model reads sex from player-flags bit 1 (bit 0 is hardcore).
        out.varint_field(6, (hero.hardcore ? 1u : 0u) | (hero.female ? 2u : 0u));
        out.message_field(7, {}); // visual equipment, no items
        out.varint_field(9, 0);  // last_played_act
        out.varint_field(10, 0); // highest_unlocked_act
        out.fixed32_field(13, 87700); // last_played_quest: Act I opening quest
        out.varint_field(14, 1); // last_played_quest_step: -1, not started (zigzag)
        out.varint_field(15, 0); // time_played
        return out.take();
    }

    static void put32(std::ofstream& out, uint32_t value) {
        for (int i = 0; i < 4; ++i) out.put(static_cast<char>(value >> (8 * i)));
    }
    static uint32_t get32(std::ifstream& in) {
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            int c = in.get();
            if (c < 0) throw std::runtime_error("invalid hero store");
            value |= static_cast<uint32_t>(c) << (8 * i);
        }
        return value;
    }
    void load() {
        if (!std::filesystem::exists(path_)) return;
        std::ifstream in(path_, std::ios::binary);
        if (!in || get32(in) != 0x31483344) throw std::runtime_error("invalid hero store");
        auto count = get32(in);
        if (count > 10) throw std::runtime_error("invalid hero store");
        while (count--) {
            Hero hero;
            hero.id = get32(in);
            hero.gbid_class = get32(in);
            auto flags = get32(in);
            auto size = get32(in);
            if (!hero.id || flags > 15 || !size || size > 32)
                throw std::runtime_error("invalid hero store");
            hero.name.resize(size);
            if (!in.read(hero.name.data(), size)) throw std::runtime_error("invalid hero store");
            hero.hardcore = flags & 1; hero.female = flags & 2;
            hero.season = flags & 4; hero.solo = flags & 8;
            next_id_ = std::max(next_id_, hero.id + 1);
            heroes_.push_back(std::move(hero));
        }
        if (in.peek() != std::char_traits<char>::eof()) throw std::runtime_error("invalid hero store");
    }
    void save() const {
        if (path_.empty()) return;
        auto temp = path_;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("hero store unavailable");
            put32(out, 0x31483344); put32(out, static_cast<uint32_t>(heroes_.size()));
            for (const auto& hero : heroes_) {
                put32(out, static_cast<uint32_t>(hero.id));
                put32(out, hero.gbid_class);
                put32(out, static_cast<uint32_t>(hero.hardcore) |
                    (static_cast<uint32_t>(hero.female) << 1) |
                    (static_cast<uint32_t>(hero.season) << 2) |
                    (static_cast<uint32_t>(hero.solo) << 3));
                put32(out, static_cast<uint32_t>(hero.name.size()));
                out.write(hero.name.data(), hero.name.size());
            }
            out.flush();
            if (!out) throw std::runtime_error("hero store write failed");
        }
        std::filesystem::rename(temp, path_);
    }

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::vector<Hero> heroes_;
    uint64_t next_id_ = 1;
};

} // namespace bgs
