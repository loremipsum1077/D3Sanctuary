// Server rules: experience rate, drop rates and all followers at once.
//
// These are our own settings, not the game's. They are defined here as game
// settings (XVars) in a "Sanctuary" scope, so `d3sanctuary play` hands them over
// in D3_SETTINGS like the season and event settings (src/play/settings.hpp), and
// the server prints and checks them the same way. The game code reads them
// through the small changes in game/rules_overlay.py, which call the functions
// below. With every rule at its default the game behaves exactly as before.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iterator>
#include <vector>
#include "full_challenge.hpp"
#include "full_guest.hpp"
#include "X/Common/Achievements/Console/ConsoleAchievements.h"
#include "X/Common/ActorCommonData.h"
#include "X/Common/ActorInventory.h"
#include "X/Common/CosmeticItems.h"
#include "X/Common/GameCommonData.h"
#include "X/Common/GameTemplate.h"
#include "X/Common/Hireling.h"
#include "X/Common/HirelingSwig.h"
#include "X/Common/Player.h"
#include "X/Common/Powers/PowerAPISwig.h"
#include "X/Common/Protobuf/Account.pb.h"
#include "X/Server/LuaScript/ScriptUtil.h"
#include "X/Server/SCosmeticItems.h"
#include "X/Server/SGame.h"
#include "X/Sigma/DataStructures/XVar.h"

// From the original server units.
BOOL SHirelingCanHire(const Player& tPlayer);
void SHirelingSetActive(ACDID idACDPlayer, HirelingClass eClass, BOOL bSave);
ACDID PlayerGetHirelingProxy(ACDID idACDPlayer, HirelingClass eClass);
void NPCHandleDismissal(ActorCommonData& tACDHireling, BOOL bPlayerDismissed, BOOL bDisplayChatMessage);
BOOL SPlayerInScriptedSequence(const Player& tPlayer);
BOOL GameIsWeeklyChallenge();
BOOL GameTypeIsPvP();
// Appended to the server's hireling unit (game/rules_followers.inc).
ACDID SanctuaryFollowerSpawn(ActorCommonData& tACDPlayer, HirelingClass eClass);

namespace {
XVarScope scope("Sanctuary", NULL);
// Fractions: 1.0 is the game's own rate.
XVarFloat experience_rate(scope, "ExperienceRate", 1.0f);
XVarFloat legendary_rate(scope, "LegendaryDropRate", 1.0f);
XVarFloat item_rate(scope, "ItemDropRate", 1.0f);
XVarBool all_followers(scope, "AllFollowers", false);
XVarBool weekly_cache(scope, "WeeklyChallengeCache", true);

// Whether the player supplied challenge files (docs/SETTINGS.md): then the cache is won by playing.
bool has_challenge_files() {
    static const bool found = [] {
        const char* data = std::getenv("D3_DATA_DIR");
        std::error_code error;
        if (!data) return false;
        for (const auto& entry : std::filesystem::directory_iterator(
                 std::filesystem::u8path(data) / "rift_data", error))
            if (entry.path().filename().u8string().rfind("challengerift_", 0) == 0 &&
                entry.path().filename() != "challengerift_config.dat") return true;
        return false;
    }();
    return found;
}

// Once a week, the cache that a won Challenge Rift gives, straight into the bag.
// The weeks are those of bgs/challenge.hpp, so adding challenge files later fits in.
void give_weekly_cache(const Player& player, const ActorCommonData& hero) {
    constexpr long long kFirstWeek = 1767571200, kWeek = 7 * 24 * 60 * 60;
    if (!weekly_cache.Get() || challenge_loaded() || has_challenge_files() || !GameIsAdventureMode()) return;
    const long long now = std::time(nullptr);
    if (now < kFirstWeek) return;
    const auto week = static_cast<uint32_t>((now - kFirstWeek) / kWeek + 1);
    if (!challenge_reward_due(player.nPlayerIndex, week) ||
        ACDInventoryGetNumEmptySlots(hero, SLOT_PLAYER_BACKPACK) < 2)
        return;  // A full bag: it comes as soon as there is room.
    if (ItemGiveToPlayer(player.idPlayerACD, "ChallengeRiftRewardBag", "", "", "", "", "", "") == ACDID_INVALID) return;
    challenge_reward_given(player.nPlayerIndex, week);
    std::printf("rules: the weekly Challenge Rift cache, week %u\n", week);
    std::fflush(stdout);
}

constexpr int kMaxFollowers = 8;

float rate(const XVarFloat& var) {
    const float value = var.Get();
    return value > 0.0f ? (value < 100.0f ? value : 100.0f) : 0.0f;
}

HirelingClass class_of(ACDID id) {
    ActorCommonData* acd = ACDTryToGet(id);
    return acd ? HirelingGetClass(*acd) : HC_NONE;
}

// Every follower (a hireling pet) the hero has out, in the order the game keeps them.
int live_followers(ACDID player, ACDID* out, int max) {
    int count = 0;
    int32 position = 0;
    for (ACDID id = PlayerGetFirstPet(player, PETTYPE_HIRELING, position); id != ACDID_INVALID && count < max;
         id = PlayerGetNextPet(player, PETTYPE_HIRELING, position))
        out[count++] = id;
    return count;
}

ACDID out_of_class(ACDID player, HirelingClass wanted) {
    ACDID followers[kMaxFollowers];
    const int count = live_followers(player, followers, kMaxFollowers);
    for (int i = 0; i < count; ++i)
        if (class_of(followers[i]) == wanted) return followers[i];
    return ACDID_INVALID;
}

const char* class_name(HirelingClass value) {
    switch (value) {
    case HC_TEMPLAR: return "Templar";
    case HC_SCOUNDREL: return "Scoundrel";
    case HC_ENCHANTRESS: return "Enchantress";
    default: return "follower";
    }
}
}  // namespace

// Every grant of experience goes through ExperienceGrantDirectly.
uint64 SanctuaryRuleExperience(uint64 amount) {
    const float scale = rate(experience_rate);
    if (scale == 1.0f) return amount;
    const double scaled = static_cast<double>(amount) * scale;
    return scaled >= 1.8e19 ? ~0ull : static_cast<uint64>(scaled);
}

// One treasure class roll. Nested treasure classes keep their chance, so a rate
// counts once however deep the tables go.
float SanctuaryRuleDropChance(float chance, int32 drop_type, BOOL legendary) {
    if (legendary) return chance * rate(legendary_rate);
    if (drop_type == 0) return chance;  // LDT_TREASURECLASS
    return chance * rate(item_rate);
}

float SanctuaryRuleLegendaryChance(float chance) { return chance * rate(legendary_rate); }

// The "no drop" roll of a loot table, which ordinary monsters fail most of the
// time before any item rolls. The rate raises the chance of dropping anything:
// a 92% chance of nothing at 1000% becomes a 20% chance of nothing. The rate is
// never below 100%, so quest items and anything sure to drop still drop.
float SanctuaryRuleNoDropChance(float no_drop) {
    const float scale = rate(item_rate);
    if (scale <= 1.0f) return no_drop;
    const float drop = (1.0f - no_drop) * scale;
    return drop >= 1.0f ? 0.0f : 1.0f - drop;
}

// The followers a game rule applies to. With the rule off this is the game's
// own one follower (also when there is none), so the loops in the overlay do
// exactly what the original did.
int SanctuaryFollowers(ACDID player, ACDID* out, int max) {
    if (max < 1) return 0;
    if (!all_followers.Get()) {
        out[0] = PlayerGetHireling(player);
        return 1;
    }
    const int count = live_followers(player, out, max);
    if (count == 0) out[0] = ACDID_INVALID;
    return count ? count : 1;
}

// PlayerGetHireling: the follower the hero chose (the saved active one), not
// whichever of several came out first.
ACDID SanctuaryChosenFollower(ACDID player, ACDID first) {
    if (first == ACDID_INVALID || !all_followers.Get()) return first;
    const Player* owner = PlayerGetByACD(player);
    if (!owner || owner->tHirelingStable.eActiveHireling == HC_NONE) return first;
    const ACDID chosen = out_of_class(player, owner->tHirelingStable.eActiveHireling);
    return chosen != ACDID_INVALID ? chosen : first;
}

// Hiring a follower that is already out beside the chosen one only makes it the chosen one.
ACDID SanctuaryFollowerOfClass(ACDID player, int wanted) {
    return all_followers.Get() ? out_of_class(player, static_cast<HirelingClass>(wanted)) : ACDID_INVALID;
}

// The achievements and progress the server keeps for a player's account.
BOOL SanctuaryAchievements(const Player& player, D3::Achievements::Snapshot& out) {
    auto* achievements = static_cast<Console::ServerAchievementsInterface*>(SGameGlobalsGet().ptAchievementsInterface);
    D3::Account::SavedDefinition saved;
    if (!achievements || !achievements->PopulateAccountAchievementSnapshot(player.tAccount.tHandle, saved)) return FALSE;
    out = saved.console_data().achievement_snapshot();
    return TRUE;
}

// Items that only the console game has. The PC game cannot show them, so they
// block a square of the stash or bag that looks empty, and dropping something
// there swaps the unseen item into the hero's bag. The console puts its amiibo
// device in every new stash; the gifts are for sending to console friends.
static void remove_console_items(ActorCommonData& hero) {
    static const GBID kItems[] = {StringToGBID("AmiiboPortalDevice"), StringToGBID("ConsoleFriendGift"),
                                  StringToGBID("ConsoleAvengerGift")};
    for (const auto slot : {SLOT_PLAYER_BACKPACK, SLOT_PLAYER_SHARED_STASH}) {
        std::vector<ACDID> found;
        ACDInventoryIterateItems(hero, static_cast<InventorySlotType>(slot), 0, [](ACDID item, InventorySlotType, void* out) {
            const ActorCommonData* data = ACDTryToGet(item);
            if (data && std::find(std::begin(kItems), std::end(kItems), data->hGB.gbid) != std::end(kItems))
                static_cast<std::vector<ACDID>*>(out)->push_back(item);
        }, &found);
        for (const ACDID item : found)
            if (ActorCommonData* data = ACDTryToGet(item)) {
                std::printf("rules: removed a console-only item from slot %d\n", static_cast<int>(slot));
                SACDInventoryDeleteItem(*data, 1, TRUE, FALSE);
            }
    }
}

// Wings, pets, pennants and portrait frames that Blizzard gave away outside the
// game (other games, Collector's Editions, BlizzCon, pre-orders, one-time
// events) or in Seasons 3 and 4 only. Nothing in the game awards them any more,
// so every hero gets them. All others stay to be earned: the rewards of the
// later seasons come round again every twelve seasons. A name the data does not
// have is skipped.
static void give_retired_cosmetics(const Player& player, ACDID hero) {
    static const LPCSTR kWingsFramesPennants[] = {
        "Cosmetic_Wings_Red", "Cosmetic_Wings_Blue", "Cosmetic_Wings_Imperius", "Cosmetic_Wings_Bug",
        "Cosmetic_Wings_Illidan", "Cosmetic_Wings_Mercy", "P6_Cosmetic_Wings_twitch", "P6_Cosmetic_Wings_Necro",
        "P6_Cosmetic_Wings_GhostKerrigan", "P7_Cosmetic_Wings_Promo", "p67_Cosmetic_Wings_Lilith",
        "p7_Cosmetic_Wings_Baal", "p8_Cosmetic_Wings_Wanderer", "p81_Cosmetic_Wings_Mephisto",
        "p73_Cosmetic_Wings_Countess", "p75_Cosmetic_Wings_Inarius",
        "Cosmetic_Portrait_Frame_14", "Cosmetic_Portrait_Frame_15", "Cosmetic_Portrait_Frame_Bcon_2015",
        "Cosmetic_Portrait_Frame_S4_T0", "Cosmetic_Portrait_Frame_S4_T1", "Cosmetic_Portrait_Frame_S4_T2",
        "Cosmetic_Portrait_Frame_S4_T3", "Cosmetic_Portrait_Frame_S4_T4", "Cosmetic_Portrait_Frame_S4_T5",
        "Cosmetic_PortraitFrame_Overwatch", "Cosmetic_PortraitFrame_Twitch", "Cosmetic_PortraitFrame_Necro",
        "Cosmetic_PortraitFrame_BFA", "Cosmetic_PortraitFrame_Triforce", "Cosmetic_PortraitFrame_Wanderer",
        "Cosmetic_WoD_Flag", "cos_pennant_p2_Anniversary", "cos_pennant_p2_Heroes", "cos_pennant_bcon_2015",
        "cos_pennant_p6_necro"};
    static const LPCSTR kPets[] = {
        "Cosmetic_Pet_FallenHound_Skeletal", "Cosmetic_Pet_fallenHound_02", "Cosmetic_Pet_ProtossProbe",
        "Cosmetic_Pet_TaldarimProbe", "Cosmetic_Pet_Murkgoblin_01", "Cosmetic_Pet_Murkromancer",
        "Cosmetic_Pet_Diablo", "Cosmetic_Pet_Bloodling", "Cosmetic_Pet_Battlecruiser", "Cosmetic_Pet_Azmodan",
        "Cosmetic_Pet_Chicken", "Cosmetic_Pet_MalGanis", "Cosmetic_Pet_Wanderer", "Cosmetic_Pet_Mephisto",
        "Cosmetic_Pet_BloodRose", "Cosmetic_Pet_MurlocInarius"};
    static ACDID done[8] = {ACDID_INVALID, ACDID_INVALID, ACDID_INVALID, ACDID_INVALID,
                            ACDID_INVALID, ACDID_INVALID, ACDID_INVALID, ACDID_INVALID};
    const auto index = static_cast<size_t>(player.nPlayerIndex);
    if (index >= std::size(done) || done[index] == hero) return;
    done[index] = hero;
    int given = 0;
    for (const LPCSTR name : kWingsFramesPennants) {
        const GBID item = StringToGBID(name);
        given += SCosmeticItems_LearnCosmeticItem(hero, item, CosmeticItems_GetCosmeticItemTypeFromGBID(item), false);
    }
    for (const LPCSTR name : kPets) given += SCosmeticItems_LearnPet(hero, StringToGBID(name), false);
    if (given) std::printf("rules: gave %d cosmetics that can no longer be earned\n", given);
    std::fflush(stdout);
}

// Once a second, from the game update: brings the hero's other followers out
// beside the chosen one, one at a time, or sends them back when the rule is off.
// The game's rules stay: followers only alone, not in a Greater Rift, a boss
// fight, PvP, the Challenge Rift or a scripted scene.
void SanctuaryRulesUpdate() {
    static unsigned ticks = 0;
    if (++ticks % 30 != 0) return;
    const bool on = all_followers.Get();
    for (Player* player = PlayerGetFirstInGame(); player; player = PlayerGetNextInGame(player)) {
        const ACDID id = player->idPlayerACD;
        ActorCommonData* hero = ACDTryToGet(id);
        if (!hero) continue;
        remove_console_items(*hero);
        give_retired_cosmetics(*player, id);
        give_weekly_cache(*player, *hero);
        const HirelingClass chosen = player->tHirelingStable.eActiveHireling;
        ACDID followers[kMaxFollowers];
        const int count = live_followers(id, followers, kMaxFollowers);
        if (!on) {
            if (count < 2) continue;  // The game alone never has two.
            for (int i = 0; i < count; ++i) {
                ActorCommonData* follower = ACDTryToGet(followers[i]);
                const HirelingClass kind = class_of(followers[i]);
                if (follower && kind != chosen) {
                    std::printf("rules: the %s goes back to the stable\n", class_name(kind));
                    NPCHandleDismissal(*follower, FALSE, FALSE);
                }
            }
            continue;
        }
        if (count > 1 && (chosen == HC_NONE || out_of_class(id, chosen) == ACDID_INVALID)) {
            // The chosen follower was dismissed or sent away: the others leave with it.
            for (int i = 0; i < count; ++i) {
                ActorCommonData* follower = ACDTryToGet(followers[i]);
                if (follower) {
                    std::printf("rules: the %s leaves with the others\n", class_name(class_of(followers[i])));
                    NPCHandleDismissal(*follower, FALSE, FALSE);
                }
            }
            std::fflush(stdout);
            continue;
        }
        if (chosen == HC_NONE || out_of_class(id, chosen) == ACDID_INVALID || !hero->IsAlive() ||
            !SHirelingCanHire(*player) || GameIsWeeklyChallenge() || GameTypeIsPvP() ||
            SPlayerInScriptedSequence(*player))
            continue;
        for (int value = HC_FIRST; value < NUM_HIRELING_CLASSES; ++value) {
            const auto kind = static_cast<HirelingClass>(value);
            if (out_of_class(id, kind) != ACDID_INVALID || !HirelingTestValid(id, kind) ||
                PlayerGetHirelingProxy(id, kind) != ACDID_INVALID)
                continue;
            const ACDID joined = SanctuaryFollowerSpawn(*hero, kind);
            if (player->tHirelingStable.eActiveHireling != chosen) SHirelingSetActive(id, chosen, TRUE);
            if (joined != ACDID_INVALID) std::printf("rules: the %s joins\n", class_name(kind));
            std::fflush(stdout);
            break;  // One a second.
        }
    }
}

// --- The PC stash: called from the changes in game/rules_overlay.py ---
// The PC game counts its stash in whole tabs of 7 by 10 squares: the first one,
// two more by licence, those bought with gold (five at most) and season rewards.
// The login server grants the licences: see kContentLicenses in bgs/bgs.hpp.
static int32 stash_tabs_bought(const ActorCommonData& hero) {
    return hero.AttributesGetInt(ATTRIBUTE_STASH_TABS_PURCHASED_WITH_GOLD);
}

void SanctuaryStashSize(ActorCommonData& hero) {
    constexpr int kSquares = 7 * 10, kFreeTabs = 1 + 2, kMostTabs = 13;
    const int rewards = hero.AttributesGetInt(ATTRIBUTE_STASH_TABS_REWARDED_FROM_SEASONS) & 0xffff;
    const int tabs = kFreeTabs + stash_tabs_bought(hero) + rewards;
    hero.AttributesSetInt(ATTRIBUTE_SHARED_STASH_SLOTS, kSquares * (tabs < kMostTabs ? tabs : kMostTabs));
}

// The prices that the PC game shows. The console's are lower. 0: none left to buy.
int32 SanctuaryStashTabPrice(const ActorCommonData& hero) {
    const int bought = stash_tabs_bought(hero);
    return bought < 5 ? (bought + 1) * 100000 : 0;
}

void SanctuaryStashTabBought(ActorCommonData& hero) {
    hero.AttributesSetInt(ATTRIBUTE_STASH_TABS_PURCHASED_WITH_GOLD, stash_tabs_bought(hero) + 1);
    SanctuaryStashSize(hero);
}
