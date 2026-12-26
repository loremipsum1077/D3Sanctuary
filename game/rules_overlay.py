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
