#include "../../src/definitions/balance.hpp"
#include "X/Common/Crafting/Salvage.h"
#include "X/Common/Definitions/GameBalanceDefinition.h"
#include "X/Common/Game.h"
#include "X/Common/GlobalSNO.h"
#include "X/Common/Items.h"
#include <stdexcept>

namespace {
// The fixture indexes only item rows. The other tables use GlobalSNO.
size_t sGetGBTableOffset(GameBalanceType type) {
    if (type != GB_ITEMS) throw std::logic_error("unexpected balance table");
    return offsetof(GameBalanceDefinition, tItemTable.ptItems);
}
int32 sGetGBSize(GameBalanceType type) {
    if (type != GB_ITEMS) throw std::logic_error("unexpected balance row");
    return sizeof(ItemDefinition);
}
}
#include "balance_access.inc"

#ifdef D3_OFFLINE_FIXTURE
namespace {
struct ItemRecord : GameBalanceDefinition {
    ItemDefinition items[2]{};
    ItemRecord(SNO id) : GameBalanceDefinition{} {
        tHeader.Initialize(id, FALSE, FALSE, FALSE, TRUE);
        eGameBalanceType = GB_ITEMS;
        tItemTable.ptItems = items;
        tItemTable.serItems.dwSize = sizeof(items);
        for (int i = 0; i < 2; ++i) {
            auto& item = items[i];
            item.tHeader.gbid = 1101 + i;
            item.nNormalRequiredLevel = 30;
            item.snoSalvageTreasureClassNormal = SNO_NONE;
            item.snoSalvageTreasureClassMagic = SNO_NONE;
            item.snoSalvageTreasureClassRare = i ? 205 : SNO_NONE;
        }
    }
};
struct Registry {
    GameBalanceAppGlobals globals{};
    GBIDMap maps[52];
    Registry() {
        globals.pmapGameBalanceDefs = maps;
        sgtAppGlobals.ptGBAppGlobals = &globals;
    }
    ~Registry() { sgtAppGlobals.ptGBAppGlobals = nullptr; }
};
const ActorCommonData* testItem = nullptr;
ItemQualityLevel testQuality;
}

// Only the test item enters the offline salvage query. No inventory or affixes.
ItemQualityLevel ItemGetQualityLevel(const ActorCommonData& item) {
    if (&item != testItem) throw std::logic_error("unexpected item");
    return testQuality;
}
int32 ItemGetLevelRequirement(GBID id, const ActorCommonData* item, BOOL ignoreReduction) {
    if (!item || id != item->hGB.gbid || !ignoreReduction) throw std::logic_error("unexpected level query");
    const GameBalanceDefinition* owner = nullptr;
    auto* def = static_cast<const ItemDefinition*>(GBLockR(item->hGB, owner, TRUE));
    if (!def) throw std::logic_error("unknown item");
    auto level = ItemGetLevelRequirement(def, FALSE);
    GBUnlockR(owner);
    return level;
}

void check_salvage(SNO id) {
    Registry registry;
    if (!gptGroupDefGameBalance->pin(std::make_shared<ItemRecord>(id)))
        throw std::logic_error("duplicate item table");
    ScopedGameBalanceDefinitionLockR definition(id);
    const auto& table = definition->tItemTable;
    auto count = table.serItems.ElementCount(sizeof(ItemDefinition));
    if (definition->eGameBalanceType != GB_ITEMS || count != 2) throw std::logic_error("item table");
    for (uint32 i = 0; i < count; ++i)
        registry.maps[GB_ITEMS].SetAt_Tracked(table.ptItems[i].tHeader.gbid, GBEntry{id, int(i)});
    const GameBalanceDefinition* owner = nullptr;
    if (GBTryLockR(GBHandle(GB_ITEMS, 9999), owner) || owner) throw std::logic_error("unknown GBID");
    ActorCommonData item{};
    testItem = &item;
    using sanctuary::definitions::Quality;
    const sanctuary::definitions::Salvage levels{{101, 102, 103, 104}};
    sanctuary::definitions::Items items;
    for (uint32 i = 0; i < count; ++i) {
        const auto& row = table.ptItems[i];
        auto id = static_cast<sanctuary::definitions::Id>(row.tHeader.gbid);
        items.emplace(id, sanctuary::definitions::Item{id, row.nNormalRequiredLevel,
            {row.snoSalvageTreasureClassNormal, row.snoSalvageTreasureClassMagic,
             row.snoSalvageTreasureClassRare, -1}});
    }
    auto check = [&](GBID gbid, ItemQualityLevel quality, Quality column) {
        auto* row = sanctuary::definitions::item_by_gbid(items, gbid);
        if (!row) throw std::logic_error("missing balance row");
        auto expected = sanctuary::definitions::salvage_class(levels, *row, column);
        item.hGB = GBHandle(GB_ITEMS, gbid);
        testQuality = quality;
        if (SalvageCommon::GetTreasureClass(item) != expected)
            throw std::logic_error("salvage treasure class");
    };
    check(1101, IQL_NORMAL, Quality::normal);
    check(1101, IQL_MAGIC_AFFIX_START, Quality::magic);
    check(1101, IQL_RARE_AFFIX_START, Quality::rare);
    check(1101, IQL_LEGENDARY, Quality::legendary);
    check(1102, IQL_RARE_AFFIX_START, Quality::rare);
    testItem = nullptr;
}
#endif
