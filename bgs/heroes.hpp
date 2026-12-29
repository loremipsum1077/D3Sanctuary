#pragma once
#include "bgs.hpp"
#include "challenge.hpp"
#include "game_request.hpp"
#include "../src/play/settings.hpp"
#include "../src/storage/storage.hpp"
#include <cstdint>
#include <filesystem>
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

// Heroes of the local account, kept in the data folder's databases (see
// docs/DATABASES.md). Without a folder they live in memory, for tests.
class HeroStore {
public:
    explicit HeroStore(const std::filesystem::path& data_dir = {})
        : saves_(data_dir), local_(saves_.local_account()), data_dir_(data_dir) {}

    // The data folder's settings (docs/SETTINGS.md). None when there is no folder
    // or the file cannot be read: the defaults then apply.
    sanctuary::settings::Values settings() const {
        if (data_dir_.empty()) return {};
        try {
            return sanctuary::settings::load(data_dir_);
        } catch (const std::exception&) {
            return {};
        }
    }

    // The running season, or 0 when none is running. The client only offers
    // seasonal heroes during one.
    uint32_t season() const {
        const auto values = settings();
        auto value = [&](const char* id) {
            const auto found = values.find(id);
            return found != values.end() ? found->second : sanctuary::settings::find(id)->fallback;
        };
        return value("seasonState") == 1 ? static_cast<uint32_t>(value("season")) : 0;
    }

    // Leave the game the client asked for to the game server. False without a folder.
    bool save_game_request(const GameRequest& request) const { return bgs::save_game_request(data_dir_, request); }

    // The settings the client reads as well, for the initial login data, and this
    // week's Challenge Rift when the data folder has challenge files.
    std::string synced_vars() const {
        auto vars = sanctuary::settings::client_vars(settings());
        const auto week = challenge();
        vars += vars.empty() ? "" : " ";
        vars += week ? "ChallengeRift.ChallengeRiftEnabled=1 ChallengeRift.ChallengeNumber=" + std::to_string(week->number)
                     : std::string("ChallengeRift.ChallengeRiftEnabled=0");
        return vars;
    }

    // This week's Challenge Rift from <data>/rift_data, if any (bgs/challenge.hpp).
    std::optional<challenge::Challenge> challenge() const { return challenge::current(data_dir_); }

    // The account that plays when no login named another one.
    int64_t local_account() const { return local_; }

    // Each call takes the account it is for; 0 means the local account.
    std::vector<Hero> list(int64_t account = 0) {
        std::vector<Hero> result;
        for (const auto& stored : saves_.heroes(account ? account : local_)) result.push_back(to_hero(stored));
        return result;
    }

    uint64_t create(const std::vector<uint8_t>& payload, int64_t account = 0) {
        sanctuary::storage::Hero hero;
        hero.account = account ? account : local_;
        bool name = false, klass = false, hardcore = false, female = false, season = false;
        ProtoReader in(payload);
        while (!in.done()) {
            WireType type;
            auto field = in.tag(type);
            if (field == 1 && type == WireType::Bytes) {
                hero.name = in.str(); name = true;
            } else if (field == 2 && type == WireType::Fixed32) {
                hero.class_gbid = in.fixed32(); klass = true;
            } else if (field >= 3 && field <= 6 && type == WireType::Varint) {
                auto value = in.varint();
                if (value > 1) throw std::runtime_error("invalid hero flags");
                if (field == 3) { hero.hardcore = value; hardcore = true; }
                if (field == 4) { hero.female = value; female = true; }
                if (field == 5) { hero.seasonal = value; season = true; }
                if (field == 6) hero.solo = value;
            } else in.skip(type);
        }
        if (!name || !klass || !hardcore || !female || !season ||
            hero.name.empty() || hero.name.size() > 32)
            throw std::runtime_error("invalid hero request");
        for (unsigned char c : hero.name)
            if (c < 0x20 || c == 0x7f) throw std::runtime_error("invalid hero name");
        // The database refuses a duplicate name and a hero past the limit.
        return static_cast<uint64_t>(saves_.create_hero(hero));
    }

    // The list shows a saved hero's own digest, with its level, quest and
    // equipment. The console and PC formats give its fields the same numbers.
    std::vector<uint8_t> digest_list(int64_t account = 0) {
        ProtoWriter out;
        for (const auto& stored : saves_.heroes(account ? account : local_, true)) {
            auto saved = saved_digest(stored.progress);
            out.message_field(1, saved.empty() ? digest(to_hero(stored), season()) : saved);
        }
        return out.take();
    }

    sanctuary::storage::Saves& saves() { return saves_; }

private:
    static Hero to_hero(const sanctuary::storage::Hero& stored) {
        Hero hero;
        hero.id = static_cast<uint64_t>(stored.id);
        hero.name = stored.name;
        hero.gbid_class = stored.class_gbid;
        hero.hardcore = stored.hardcore;
        hero.female = stored.female;
        hero.season = stored.seasonal;
        hero.solo = stored.solo;
        return hero;
    }

    static std::vector<uint8_t> saved_digest(const std::string& progress) {
        try {
            ProtoReader in(reinterpret_cast<const uint8_t*>(progress.data()), progress.size());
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

    static std::vector<uint8_t> digest(const Hero& hero, uint32_t season) {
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
        // A seasonal hero shows as seasonal while its season matches the account's.
        if (hero.season && season) out.varint_field(22, season); // season_created (PC numbering)
        return out.take();
    }

    sanctuary::storage::Saves saves_;
    int64_t local_;
    std::filesystem::path data_dir_;
};

} // namespace bgs
