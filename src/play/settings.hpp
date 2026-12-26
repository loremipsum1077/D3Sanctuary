#pragma once
// Seasons and events: the game's own settings that Blizzard's servers used to
// switch, kept per data folder in settings.json and handed to the game server
// at start (D3_SETTINGS). Only the settings listed here can be changed, each
// with its range, so a typo or an unknown name never reaches the game.
#include "../data_json.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

namespace sanctuary::settings {

namespace fs = std::filesystem;

enum class Kind { Toggle, Number, Percent };

struct Setting {
    const char* id;     // The name TownPortal and the command line use.
    const char* game;   // The game's own name for it.
    Kind kind;
    int fallback, low, high;
    const char* group;
    const char* label;
};

// Percent settings are whole percents here and fractions in the game (50 is 0.5).
inline const Setting kSettings[] = {
    {"season", "OnlineService.Season.Num", Kind::Number, 1, 1, 99, "season", "Season number"},
    {"seasonState", "OnlineService.Season.State", Kind::Number, 0, 0, 2, "season",
     "Season state: 0 not started, 1 running, 2 ended"},
    {"darkening", "OnlineService.AnniversaryEvent.Status", Kind::Number, -1, -1, 1, "event",
     "Darkening of Tristram: -1 by the calendar (January), 0 announced, 1 running"},
    {"anniversaryBuff", "Perk.AnniversaryEnabled", Kind::Toggle, 0, 0, 1, "event",
     "Anniversary buff (the experience and magic find bonus of the Darkening of Tristram)"},
    // Off in the game itself, which Blizzard's servers switched on. The Altar of Rites and
    // the Visions of Enmity need it, so here it is on unless the player turns it off.
    {"communityEvent", "Perk.CommunityEventEnabled", Kind::Toggle, 1, 0, 1, "event",
     "Community buffs and season themes: needed for everything in those two groups"},
    {"communityEventSeasonOnly", "Perk.CommunityEventSeasonOnly", Kind::Toggle, 0, 0, 1, "event",
     "Community event buffs for seasonal heroes only"},
    {"bonusExperience", "Perk.CommunityEventXP", Kind::Percent, 0, 0, 1000, "buff", "Bonus experience (%)"},
    {"bonusGold", "Perk.CommunityEventGoldFind", Kind::Percent, 0, 0, 1000, "buff", "Bonus gold find (%)"},
    {"bonusLegendary", "Perk.CommunityEventLegendaryFind", Kind::Percent, 0, 0, 1000, "buff",
     "Bonus legendary find (%)"},
    {"doubleGoblins", "Perk.CommunityEventDoubleTreasureGoblins", Kind::Toggle, 0, 0, 1, "buff",
     "Double treasure goblins"},
    {"doubleBountyBags", "Perk.CommunityEventDoubleBountyBags", Kind::Toggle, 0, 0, 1, "buff", "Double bounty bags"},
    {"doubleBloodShards", "Perk.CommunityEventDoubleBloodShards", Kind::Toggle, 0, 0, 1, "buff",
     "Double blood shards"},
    {"doubleRiftKeystones", "Perk.CommunityEventDoubleRiftKeystones", Kind::Toggle, 0, 0, 1, "buff",
     "Double rift keystones"},
    {"royalGrandeur", "Perk.CommunityEventRoyalGrandeur", Kind::Toggle, 0, 0, 1, "buff",
     "Ring of Royal Grandeur for everyone"},
    {"legacyOfNightmares", "Perk.CommunityEventLegacyOfNightmares", Kind::Toggle, 0, 0, 1, "buff",
     "Legacy of Nightmares for everyone"},
    {"triunesWill", "Perk.CommunityEventTriunesWill", Kind::Toggle, 0, 0, 1, "theme", "Triune's Will"},
    {"pandemonium", "Perk.CommunityEventPandemonium", Kind::Toggle, 0, 0, 1, "theme", "Pandemonium"},
    {"kanaiPowers", "Perk.CommunityEventKanaiPowers", Kind::Toggle, 0, 0, 1, "theme", "Kanai's Cube powers"},
    {"trialsOfTempests", "Perk.CommunityEventTrialsOfTempests", Kind::Toggle, 0, 0, 1, "theme", "Trials of Tempests"},
    {"shadowClones", "Perk.CommunityEventShadowClones", Kind::Toggle, 0, 0, 1, "theme", "Shadow clones"},
    {"fourthCubeSlot", "Perk.CommunityEventFourthKanaisCubeSlot", Kind::Toggle, 0, 0, 1, "theme",
     "Fourth Kanai's Cube slot"},
    {"etherealItems", "Perk.CommunityEventEthrealItems", Kind::Toggle, 0, 0, 1, "theme", "Ethereal items"},
    {"soulShards", "Perk.CommunityEventSoulShards", Kind::Toggle, 0, 0, 1, "theme", "Soul shards"},
    {"swarmRifts", "Perk.CommunityEventSwarmRifts", Kind::Toggle, 0, 0, 1, "theme", "Swarm rifts"},
    {"sanctifiedItems", "Perk.CommunityEventSanctifiedItems", Kind::Toggle, 0, 0, 1, "theme", "Sanctified items"},
    {"darkAlchemy", "Perk.CommunityEventDarkAlchemy", Kind::Toggle, 1, 0, 1, "theme",
     "Altar of Rites, in New Tristram in Adventure Mode"},
    {"paragonCap", "Perk.CommunityEventParagonCap", Kind::Toggle, 0, 0, 1, "theme", "Paragon cap"},
    {"nestedRifts", "Perk.CommunityEventNestingPortals", Kind::Toggle, 1, 0, 1, "theme",
     "Visions of Enmity (portals that monsters sometimes leave behind)"},
    // Server rules: our own settings, not the game's. The game server defines them
    // (game/full_rules.cpp) and the rule changes in game/rules_overlay.py read them.
    {"experienceRate", "Sanctuary.ExperienceRate", Kind::Percent, 100, 0, 10000, "rules",
     "Experience rate (%): 0 turns experience off"},
    {"legendaryDropRate", "Sanctuary.LegendaryDropRate", Kind::Percent, 100, 0, 10000, "rules",
     "Legendary and set item drop rate (%)"},
    {"itemDropRate", "Sanctuary.ItemDropRate", Kind::Percent, 100, 100, 10000, "rules",
     "Drop rate (%): how often monsters and chests drop items, gold and potions"},
    {"weeklyChallengeCache", "Sanctuary.WeeklyChallengeCache", Kind::Toggle, 1, 0, 1, "rules",
     "A free Challenge Rift cache every week in Adventure Mode, for heroes of any level"},
    {"allFollowers", "Sanctuary.AllFollowers", Kind::Toggle, 0, 0, 1, "followers",
     "All followers at once: the Templar, Scoundrel and Enchantress you have met come out together"},
};

inline const Setting* find(const std::string& id) {
    for (const auto& setting : kSettings)
        if (id == setting.id) return &setting;
    return nullptr;
}

// Whole numbers only, in the setting's range.
inline std::optional<int> parse_value(const Setting& setting, const std::string& text) {
    if (text.empty() || text.size() > 6) return std::nullopt;
    size_t at = text[0] == '-' ? 1 : 0;
    if (at == text.size()) return std::nullopt;
    for (size_t i = at; i < text.size(); ++i)
        if (text[i] < '0' || text[i] > '9') return std::nullopt;
    const int value = std::stoi(text);
    if (value < setting.low || value > setting.high) return std::nullopt;
    return value;
}

// The chosen values, by id. A setting that is missing keeps the game's default.
using Values = std::map<std::string, int>;

class Invalid : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

inline fs::path file(const fs::path& root) { return root / "settings.json"; }

inline Values load(const fs::path& root) {
    Values values;
    if (!fs::is_regular_file(file(root))) return values;
    std::string bytes;
    data::Json json;
    try {
        bytes = data::read_file(fs::absolute(file(root)), 1 << 16);
        json = data::JsonParser(bytes).parse();
        if (json.id("Schema", 0) != 1) throw Invalid("schema");
        if (!json.has("Values")) return values;
        for (const auto& [id, value] : json.at("Values").object()) {
            const Setting* setting = find(id);
            if (!setting) continue;  // Settings an older build does not know are left alone.
            const auto parsed = parse_value(*setting, std::string(value.raw));
            if (!parsed) throw Invalid(id);
            values[id] = *parsed;
        }
    } catch (const Invalid&) {
        throw;
    } catch (const std::exception& error) {
        throw Invalid(error.what());
    }
    return values;
}

inline void save(const fs::path& root, const Values& values) {
    std::string text = "{\n  \"Schema\": 1,\n  \"Values\": {";
    bool first = true;
    for (const auto& [id, value] : values) {
        text += first ? "\n" : ",\n";
        text += "    \"" + id + "\": " + std::to_string(value);
        first = false;
    }
    text += first ? "}\n}\n" : "\n  }\n}\n";
    const auto target = file(root), temporary = root / "settings.json.tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) throw std::runtime_error("cannot write settings");
    }
    fs::rename(temporary, target);
}

inline std::string game_value(const Setting& setting, int value) {
    if (setting.kind != Kind::Percent) return std::to_string(value);
    // Two decimals are enough for whole percents.
    std::string text = std::to_string(value / 100) + ".";
    const int rest = value % 100;
    text += (rest < 10 ? "0" : "") + std::to_string(rest);
    return text;
}

// The game server's D3_SETTINGS: "Name=value" pairs separated by spaces.
inline std::string environment(const Values& values) {
    std::string out;
    for (const auto& setting : kSettings) {
        const auto found = values.find(setting.id);
        // The game's own default differs for this one, so it is always handed over.
        if (found == values.end() && std::string(setting.id) != "communityEvent") continue;
        if (!out.empty()) out += ' ';
        out += std::string(setting.game) + "=" +
               game_value(setting, found != values.end() ? found->second : setting.fallback);
    }
    return out;
}

// The settings the client reads too, which the login server sends in its initial
// login data (synced_vars) in the same "Name=value" form. The season is always
// sent, so the client never keeps a season of its own.
inline std::string client_vars(const Values& values) {
    std::string out;
    for (const char* id : {"season", "seasonState", "darkening"}) {
        const Setting* setting = find(id);
        const auto found = values.find(id);
        if (found == values.end() && std::string(id) == "darkening") continue;
        if (!out.empty()) out += ' ';
        out += std::string(setting->game) + "=" +
               game_value(*setting, found != values.end() ? found->second : setting->fallback);
    }
    return out;
}

}  // namespace sanctuary::settings
