"""Server rules (game/full_rules.cpp): compile-only changes to the original server units.

Each change finds one exact spot and fails the build if the spot is missing or
appears more than once, so a different source checkout never gets a half-applied
rule. With every rule at its default the changed code does what the original did.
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
    # The legendary entry of a "one of" treasure class.
    ("X/Server/Loot/Loot.cpp",
     "float flChance = flNaturalChance;",
     "float flChance = flNaturalChance; float SanctuaryRuleLegendaryChance(float); "
     "flChance = SanctuaryRuleLegendaryChance(flChance);"),
    # Once per game update.
    ("X/Server/SGame.cpp",
     "\n        LuaScriptUpdate();\n",
     "\n        LuaScriptUpdate(); { void SanctuaryRulesUpdate(); SanctuaryRulesUpdate(); }\n"),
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
    # Dismissing on the follower screen sends them all away.
    ("X/Server/SNPC.cpp",
     "PowerStart(tACDPet.id, GlobalSNOGet(GLOBALSNO_POWERS_HIRELING_DISMISS), tTarget);",
     "PowerStart(tACDPet.id, GlobalSNOGet(GLOBALSNO_POWERS_HIRELING_DISMISS), tTarget);\n"
     "                {\n"
     "                    int SanctuaryFollowers(ACDID, ACDID *, int);\n"
     "                    ACDID arSanctuaryFollowers[8];\n"
     "                    const int nSanctuaryFollowers = SanctuaryFollowers(tACDPlayer.id, arSanctuaryFollowers, 8);\n"
     "                    for (int i = 0; i < nSanctuaryFollowers; ++i)\n"
     "                    {\n"
     "                        if (arSanctuaryFollowers[i] == tACDPet.id || !ACDTryToGet(arSanctuaryFollowers[i]))\n"
     "                            continue;\n"
     "                        Target tSanctuaryTarget;\n"
     "                        tSanctuaryTarget.InitializeFromACD(arSanctuaryFollowers[i], FALSE, FALSE);\n"
     "                        PowerStart(arSanctuaryFollowers[i], GlobalSNOGet(GLOBALSNO_POWERS_HIRELING_DISMISS), tSanctuaryTarget);\n"
     "                    }\n"
     "                }"),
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
    wrapped = (f"{indent}{{ int SanctuaryFollowers(ACDID, ACDID *, int); ACDID arSanctuaryFollowers[8];\n"
               f"{indent}const int nSanctuaryFollowers = SanctuaryFollowers({owner}, arSanctuaryFollowers, 8);\n"
               f"{indent}for (int iSanctuaryFollower = 0; iSanctuaryFollower < nSanctuaryFollowers; ++iSanctuaryFollower)\n"
               f"{indent}{{\n{block}\n{indent}}} }}")
    return data[:start] + wrapped + data[end + 1:]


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
