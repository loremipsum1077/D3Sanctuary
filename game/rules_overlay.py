"""Server rules (game/full_rules.cpp) and fixes for the PC client: compile-only changes to the
original server units.

Each change finds one exact spot and fails the build if the spot is missing or
appears more than once, so a different source checkout never gets a half-applied
rule. With every rule at its default the changed code does what the original did, apart
from the PC bag grid and the PC skill requests, which the console game handles differently.
"""
import re

# The places where every follower counts, not only the chosen one: levelling up,
# saving their skills, gear and skill changes, being dismissed, revived with the
# hero, sent off for a Greater Rift or a closing world, standing aside in town,
# their items leaving with the hero, and the follower search near an actor.
# (unit, first statement of the block, the hero expression in it)
FOLLOWER_BLOCKS = (
    ("X/Server/Experience.cpp", "ACDID idACDHireling = PlayerGetHireling(tACD.id);", "tACD.id"),
    ("X/Server/SHireling.cpp", "ACDID idACDHireling = PlayerGetHireling(tPlayer.idPlayerACD);\n"
     "    if (idACDHireling != ACDID_INVALID)", "tPlayer.idPlayerACD"),
    ("X/Server/SHireling.cpp", "ACDID idACDHireling = PlayerGetHireling(ptPlayer->idPlayerACD);",
     "ptPlayer->idPlayerACD"),
    ("X/Server/SNPC.cpp", "ACDID idACDHireling = PlayerGetHireling(tACDPlayer.id);", "tACDPlayer.id"),
    ("X/Server/SNPC.cpp", "ACDID idACDCurrentHireling = PlayerGetHireling(ptPlayer->idPlayerACD);",
     "ptPlayer->idPlayerACD"),
    ("X/Server/SHero.cpp", "ACDID idACDHireling = PlayerGetHireling(ptPlayer->idPlayerACD);",
     "ptPlayer->idPlayerACD"),
    ("X/Server/SWorld.cpp", "ACDID idACDHireling = PlayerGetHireling(ptPlayer->idPlayerACD);",
     "ptPlayer->idPlayerACD"),
    ("X/Server/AI/BrainComponents.cpp", "ACDID idACDHireling = PlayerGetHireling(idACD);", "idACD"),
    ("X/Server/System/SNephalemRift.cpp", "ACDID idACDHireling = PlayerGetHireling(ptPlayer->idPlayerACD);",
     "ptPlayer->idPlayerACD"),
    ("X/Common/Hireling.cpp", "ACDID idACDHireling = PlayerGetHireling(tPlayer.idPlayerACD);", "tPlayer.idPlayerACD"),
    ("X/Common/ActorInventory.cpp", "ACDID idACDHireling = PlayerGetHireling(tPlayer.idPlayerACD);\n"
     "        ActorCommonData * ptACDHireling", "tPlayer.idPlayerACD"),
)

# (unit, exact text, replacement)
EDITS = (
    # Experience rate: every grant goes through ExperienceGrantDirectly.
    ("X/Server/Experience.cpp",
     "BOOL fAwardedToPlayer = sExperienceGrantToACD(tACDPlayer, nExpGranted, bNotifyClient, TRUE);",
     "uint64 SanctuaryRuleExperience(uint64); "
     "BOOL fAwardedToPlayer = sExperienceGrantToACD(tACDPlayer, SanctuaryRuleExperience(nExpGranted), bNotifyClient, TRUE);"),
    # Drop rates: one roll of a treasure class entry.
    ("X/Server/Loot/Loot.cpp",
     "BOOL bIsLegendary = sLootModifierIsLegendary(tLootDropModifier);",
     "BOOL bIsLegendary = sLootModifierIsLegendary(tLootDropModifier); "
     "float SanctuaryRuleDropChance(float, int32, BOOL); "
     "flChance = SanctuaryRuleDropChance(flChance, (int32)tLootDropModifier.eDropType, bIsLegendary);"),
    # The chance that a loot table drops anything at all (its "no drop" roll).
    ("X/Server/Loot/Loot.cpp",
     "        bNoDrop = flRoll < flNoDropChance;",
     "        float SanctuaryRuleNoDropChance(float); bNoDrop = flRoll < SanctuaryRuleNoDropChance(flNoDropChance);"),
    # The legendary entry of a "one of" treasure class.
    ("X/Server/Loot/Loot.cpp",
     "float flChance = flNaturalChance;",
     "float flChance = flNaturalChance; float SanctuaryRuleLegendaryChance(float); "
     "flChance = SanctuaryRuleLegendaryChance(flChance);"),
    # The globe of Nephalem Glory that elites drop. The console's own has an actor that the
    # PC game lacks, which it draws as "BAD DATA" shapes; its twin is in both games.
    ("X/Server/Loot/Loot.cpp",
     'StringToGBID("PowerGlobe_v2_x1")',
     'StringToGBID("PowerGlobe_v2_x1_NoFlippy")'),
    # Achievements: a network server leaves them to Battle.net. This one has to load the
    # player's progress on joining, save it with the account and write pending changes.
    *((unit, "!GameIsBattleNetServer() && " + interface, interface) for unit, interface in (
        ("X/Server/SGame.cpp", "tSGameGlobals.ptAchievementsInterface"),
        ("X/Server/SPlayer.cpp", "tSGameGlobals.ptAchievementsInterface"),
        ("X/Server/SHero.cpp", "SGameGlobalsGet().ptAchievementsInterface"))),
    # The achievements a hero's account has. The console server has no answer, because the
    # console reads them from its own save; the PC client asks the server.
    ("X/Server/Network/ServerMessageReceive.cpp",
     "!tSGameGlobals.ptAchievementsInterface->GetSnapshot(tSnapshotRequest.game_account_id(), *tResult.mutable_snapshot())",
     "!SanctuaryAchievements(tPlayerFrom, *tResult.mutable_snapshot())"),
    ("X/Server/Network/ServerMessageReceive.cpp",
     "            D3::GameMessage::AchievementsGetSnapshot tSnapshotRequest;",
     "            BOOL SanctuaryAchievements(const Player&, D3::Achievements::Snapshot&); "
     "D3::GameMessage::AchievementsGetSnapshot tSnapshotRequest;"),
    # Once per game update.
    ("X/Server/SGame.cpp",
     "\n        LuaScriptUpdate();\n",
     "\n        LuaScriptUpdate(); { void SanctuaryRulesUpdate(); SanctuaryRulesUpdate(); }\n"),
    # The PC bag is a grid where most gear is two squares tall. The console gives every item one square.
    ("X/Common/Items.cpp",
     "BOOL ItemIsLargeSlotItem(GBID gbidItem)\n{\n    return FALSE;\n}",
     "BOOL gfSanctuaryOneSquare = FALSE; BOOL ItemIsDrawnAsLargeSlotItem(const GBID gbidItem);\n"
     "BOOL ItemIsLargeSlotItem(GBID gbidItem)\n{\n"
     "    return !gfSanctuaryOneSquare && ItemIsDrawnAsLargeSlotItem(gbidItem);\n}"),
    # Saved items that cover each other move to free squares instead of being deleted.
    ("X/Common/ActorInventory.cpp",
     "static ACDID sRestoreItem(\n    ActorCommonData & tACDRestoreTo,\n",
     '#include "rules_items.inc"\n'
     "static ACDID sRestoreItem(\n    ActorCommonData & tACDRestoreTo,\n"),
    ("X/Common/ActorInventory.cpp",
     "BOOL bFailedDueToSlotOccupied = FALSE;\n",
     "BOOL bFailedDueToSlotOccupied = FALSE; SanctuaryRestoreSquares tSquares(tACDItem, tLocation.tInvLocation);\n"),
    # The PC stash comes in whole tabs of 70 squares, and the PC game shows its button to buy one only
    # then. The console starts with 20 squares and sells 20 more at a time.
    ("X/Server/SHero.cpp",
     "tACD.AttributesSetInt(ATTRIBUTE_SHARED_STASH_SLOTS, 20);",
     "::SanctuaryStashSize(tACD);"),
    ("X/Server/SHero.cpp",
     "    AccountDefinition_RestoreAttributes(tACD, attributes);\n",
     "    AccountDefinition_RestoreAttributes(tACD, attributes);\n"
     "    ::SanctuaryStashSize(tACD);\n"),
    ("X/Server/SHero.cpp",
     "void HeroDefinitionRestoreAttributes(ActorCommonData & tACDPlayer, ",
     "void SanctuaryStashSize(ActorCommonData &);\n"
     "void HeroDefinitionRestoreAttributes(ActorCommonData & tACDPlayer, "),
    ("X/Common/ActorInventory.cpp",
     "int32 ACDInventoryGetStashUpgradeCost(ActorCommonData & tACDPlayer)\n{\n",
     "int32 SanctuaryStashTabPrice(const ActorCommonData &);\n"
     "int32 ACDInventoryGetStashUpgradeCost(ActorCommonData & tACDPlayer)\n{\n"
     "    return SanctuaryStashTabPrice(tACDPlayer);\n"),
    ("X/Common/ActorInventory.cpp",
     "    tACDPlayer.AttributesSetInt(ATTRIBUTE_SHARED_STASH_SLOTS, nSlotCount);\n",
     "    void SanctuaryStashTabBought(ActorCommonData &); SanctuaryStashTabBought(tACDPlayer);\n"),
    # Skills that the PC game starts in another way than the console data says. The server drops the
    # PC's request unless both agree. Compared in the powers of PC 2.8.0 and Switch 2.7.7.
    ("X/Common/Powers/PowersCommon.cpp",
     "    return PowerGeneralTagGetInt(pdefPower, TAG_POWER_TEMPLATE);",
     "    switch (snoPower)\n    {\n"
     "    case 102573:  // Summon Zombie Dogs\n"
     "    case 117402:  // Big Bad Voodoo\n"
     "    case 72785:   // Fetish Army\n"
     "    case 77113:   // Energy Twister\n"
     "    case 462089:  // Raise Dead\n"
     "    case 462239:  // Revive\n"
     "        return ANIMATION_POWER;\n"
     "    case 273941:  // Consecration\n"
     "    case 453801:  // Command Skeletons\n"
     "    case 465839:  // Land of the Dead\n"
     "    case 79607:   // Wrath of the Berserker\n"
     "        return SECONDARY_ANIMATION_POWER;\n    }\n"
     "    return PowerGeneralTagGetInt(pdefPower, TAG_POWER_TEMPLATE);"),
    # Three places are built from a scene that only the console has, so the PC game draws nothing there.
    # The scene that it does have, with the same ground, stands in. Compared in both games' own files.
    ("X/Common/Definitions/WorldDefinition.cpp",
     "            tSceneChunk.tSceneSpec.tCachedValues.dwCachedValuesValid = 0;\n",
     "            tSceneChunk.tSceneSpec.tCachedValues.dwCachedValuesValid = 0;\n"
     "            if (tSceneChunk.snoname.snoGroup == SCENE_SNO)\n            {\n"
     "                switch (tSceneChunk.snoname.snoHandle)\n                {\n"
     "                case 303877: tSceneChunk.snoname.snoHandle = 31365; break;  // Stinging Winds, outside Caldeum\n"
     "                case 304009: tSceneChunk.snoname.snoHandle = 83416; break;  // The Mass Grave\n"
     "                case 318284: tSceneChunk.snoname.snoHandle = 61843; break;  // Belial's room\n"
     "                }\n            }\n"),
    # The console rolls the Cube, Kadala, enchanting and reforging from seeds that its client keeps in
    # the save, so that reloading changes nothing. No PC client keeps them: every session began with the
    # same seeds, and so the same items. Rolls use the game's own random numbers, as on PC.
    ("X/Server/SGame.h",
     "        SGameGlobalsGet().rng.dwSeed = dwSeed;  // line 755\n"
     "        SGameGlobalsGet().rng.dwCarry = dwCarry;  // line 756\n",
     "        (void)dwSeed; (void)dwCarry;\n"),
    ("X/Server/SGame.h",
     "        SGameGlobalsGet().rng = m_tSavedRNG;  // line 772\n",
     ""),
    # The PC game can put a gem from the open stash into an item. The console allows it at the Jeweler only.
    ("X/Server/Network/ClientValidation.cpp",
     "eSlot == 15 && !CValidatePlayerNearCrafter(tPlayer, 1))",
     "eSlot == 15 && !CValidatePlayerNearCrafter(tPlayer, 1) && !CValidatePlayerNearStash(tPlayer))"),
    # On the console the Blacksmith forges rings and amulets, on PC the Jeweler. The PC game sends
    # these recipes and plans at the Jeweler, where the console data has them refused or learned
    # by the Blacksmith. Recipes are read through this one function, so the owner is set here.
    ("X/Common/Definitions/GameBalanceDefinition.cpp",
     "const void * GBLockR(const GBHandle & hGB, const GameBalanceDefinition *& pDef, const BOOL & bDisplayMissing) {\n",
     "static BOOL sSanctuaryIsJewelryRecipe(GBID gbidRecipe) {\n"
     "    static const LPCSTR arNames[] = {\n"
     "        \"Jeweler_ShardRing_Red\", \"Jeweler_ShardRing_Green\", \"Jeweler_ShardRing_Yellow\",\n"
     "        \"Jeweler_ShardRing_Purple\", \"T12_Legendary_Hellfire_Ring_x1\",\n"
     "        \"T12_Legendary_Hellfire_Amulet_Str_x1\", \"T12_Legendary_Hellfire_Amulet_Dex_x1\",\n"
     "        \"T12_Legendary_Hellfire_Amulet_Int_x1\" };\n"
     "    for (int32 i = 0; i < (int32)(sizeof(arNames) / sizeof(arNames[0])); ++i)\n"
     "        if (StringToGBID(arNames[i]) == gbidRecipe) return TRUE;\n"
     "    for (int32 nTier = 1; nTier <= 12; ++nTier)\n"
     "        if (StringToGBID(CRefString().Format(\"T%02d_Jeweler_Ring\", nTier)) == gbidRecipe ||\n"
     "            StringToGBID(CRefString().Format(\"T%02d_Jeweler_Amulet\", nTier)) == gbidRecipe) return TRUE;\n"
     "    return FALSE;\n}\n"
     "const void * GBLockR(const GBHandle & hGB, const GameBalanceDefinition *& pDef, const BOOL & bDisplayMissing) {\n"),
    ("X/Common/Definitions/GameBalanceDefinition.cpp",
     "    void * pRetval = (uint8 *)sGetGBTablePointer(pDef) + sGetGBSize(hGB.eType) * tEntry.nIndex;\n"
     "    return pRetval;\n",
     "    void * pRetval = (uint8 *)sGetGBTablePointer(pDef) + sGetGBSize(hGB.eType) * tEntry.nIndex;\n"
     "    if (hGB.eType == GB_RECIPES && bRetval) {\n"
     "        RecipeEntry * ptRecipe = (RecipeEntry *)pRetval;\n"
     "        if (ptRecipe->eCrafterType == 0 && sSanctuaryIsJewelryRecipe(hGB.gbid)) ptRecipe->eCrafterType = 1;\n"
     "    }\n"
     "    return pRetval;\n"),
    # Jewelry plans learned before that change are in the Blacksmith's list: hand them to the Jeweler.
    ("X/Common/Crafting/ItemCrafting.cpp",
     "    tCrafterData[CRAFTER_TYPE_JEWEL_UPGRADE].nLevel = 1;\n",
     "    tCrafterData[CRAFTER_TYPE_JEWEL_UPGRADE].nLevel = 1;\n"
     "    {\n        CrafterData & tFrom = tCrafterData[0];\n        CrafterData & tTo = tCrafterData[1];\n"
     "        int32 nKept = 0;\n"
     "        for (int32 i = 0; i < tFrom.nNumRecipes; ++i)\n        {\n"
     "            const GBID gbidRecipe = tFrom.gbidRecipes[i];\n"
     "            ScopedRecipeEntryLockR pdefRecipeEntry(gbidRecipe);\n"
     "            if (pdefRecipeEntry == NULL || pdefRecipeEntry->eCrafterType != 1)\n            {\n"
     "                tFrom.gbidRecipes[nKept++] = gbidRecipe;\n                continue;\n            }\n"
     "            int32 nAt = 0;\n"
     "            while (nAt < tTo.nNumRecipes && tTo.gbidRecipes[nAt] != gbidRecipe) ++nAt;\n"
     "            if (nAt == tTo.nNumRecipes && nAt < MAX_RECIPES_PER_CRAFTER) tTo.gbidRecipes[tTo.nNumRecipes++] = gbidRecipe;\n"
     "        }\n        tFrom.nNumRecipes = nKept;\n    }\n"),
    # The chosen follower, when several are out.
    ("X/Common/Player.cpp",
     "return PlayerGetFirstPet(idACDPlayer, PETTYPE_HIRELING, nPos);",
     "ACDID SanctuaryChosenFollower(ACDID, ACDID); "
     "return SanctuaryChosenFollower(idACDPlayer, PlayerGetFirstPet(idACDPlayer, PETTYPE_HIRELING, nPos));"),
    # Hiring a follower that is already out makes it the chosen one instead of a second copy.
    ("X/Server/SHireling.cpp",
     "    if (eClass == eHirelingClass)\n        return idACDCurrentHireling;",
     "    if (eClass == eHirelingClass)\n        return idACDCurrentHireling;\n"
     "    if (eType == HT_NORMAL)\n    {\n"
     "        ACDID SanctuaryFollowerOfClass(ACDID, int);\n"
     "        const ACDID idSanctuaryOut = SanctuaryFollowerOfClass(tACDPlayer.id, (int)eHirelingClass);\n"
     "        if (idSanctuaryOut != ACDID_INVALID)\n        {\n"
     "            SHirelingSetActive(tACDPlayer.id, eHirelingClass, TRUE);\n"
     "            return idSanctuaryOut;\n        }\n    }"),
    # The nearby search keeps room for four.
    ("X/Server/SHireling.cpp",
     "idValidHirelings[nCount++] = ptACDHireling->id;",
     "if (nCount < 4) idValidHirelings[nCount++] = ptACDHireling->id;"),
)

# Appended: the follower spawn, which uses the unit's own declarations.
APPEND = {"X/Server/SHireling.cpp": '\n#include "rules_followers.inc"\n'}


def _once(data, text, relative):
    if data.count(text) != 1:
        raise ValueError(f"Review the server rules change in {relative}: {text.splitlines()[0]!r}")
    return data.index(text)


def wrap_followers(data, relative, anchor, owner):
    """Run the block that starts at anchor once for each follower SanctuaryFollowers lists."""
    at = _once(data, anchor, relative)
    start = data.rindex("\n", 0, at) + 1
    indent = data[start:at]
    opening = data.index("{", at)
    depth, end = 0, opening
    for end in range(opening, len(data)):
        depth += {"{": 1, "}": -1}.get(data[end], 0)
        if depth == 0:
            break
    else:
        raise ValueError(f"Review the follower block in {relative}")
    block = data[start:end + 1]
    call = f"PlayerGetHireling({owner})"
    if block.count(call) != 1:
        raise ValueError(f"Review the follower block in {relative}")
    block = block.replace(call, "arSanctuaryFollowers[iSanctuaryFollower]")
    wrapped = (f"{indent}{{ ACDID arSanctuaryFollowers[8];\n"
               f"{indent}const int nSanctuaryFollowers = ::SanctuaryFollowers({owner}, arSanctuaryFollowers, 8);\n"
               f"{indent}for (int iSanctuaryFollower = 0; iSanctuaryFollower < nSanctuaryFollowers; ++iSanctuaryFollower)\n"
               f"{indent}{{\n{block}\n{indent}}} }}")
    data = data[:start] + wrapped + data[end + 1:]
    # Declared at the top of the file: inside a namespace it would name another, missing function.
    declaration = "int SanctuaryFollowers(ACDID, ACDID *, int);\n"
    if declaration in data:
        return data
    line = data.index("\n", data.rindex("\n#include ", 0, start) + 1) + 1
    return data[:line] + declaration + data[line:]


def apply_rules(read, write):
    """read(relative) gives a unit's current text; write(relative, text) replaces it."""
    units = {}

    def unit(relative):
        if relative not in units:
            units[relative] = read(relative)
        return units[relative]

    for relative, old, new in EDITS:
        data = unit(relative)
        _once(data, old, relative)
        units[relative] = data.replace(old, new)
    for relative, anchor, owner in FOLLOWER_BLOCKS:
        units[relative] = wrap_followers(unit(relative), relative, anchor, owner)
    for relative, tail in APPEND.items():
        units[relative] = unit(relative) + tail
    for relative, data in units.items():
        if re.search(r"\bPlayerGetHireling\(\s*arSanctuary", data):
            raise ValueError(f"Review the follower blocks in {relative}")
        write(relative, data)
