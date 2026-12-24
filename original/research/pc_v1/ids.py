"""Ids that differ between the two games, matched by name.

    ids.py make NAMES.json TABLES     add the pairs to the tables of codec.py

Asset ids (SNO) are plain numbers, and many assets of the same name have another one
in the other game. Balance ids (GBID) are a hash of the row's name, and the console
version renamed rows. NAMES.json, from asset_names.py, holds for "ps3" and "pc":
    "sno":  {group: {id: name}}
    "gbid": {table: [name, ...]}
Both files hold game data: keep them out of the repository.
"""
import json
import pickle
import re
import sys

# The console's one health potion, which has no counterpart by name. The PC's weakest can be
# used at level 1. And the helmet of the console's two promotion items, which match_rows
# shows as the PC's Helm_002. The last two are not meant to be seen: the PC uses the same
# model under these names. The cylinder there is a little narrower (radius 13, not 18),
# so the PC never stops the hero where the server lets them walk. No invisible cylinder of
# the PC is closer: the next ones have 25 and more.
ASSETS = {304315: 4440,         # healthPotion_Console, healthPotion_Minor
          297918: 4447,         # Helm_norm_promo_01, Helm_norm_base_02
          292006: 215351,       # a3dun_crater_st_..._Azmodan_Blocker, invisCylinderCollisionSmall
          258437: 4176}         # Belial_Arms_Proxy, Generic_Proxy
ROWS = {"HealthPotionConsole": "HealthPotionMinor"}
# Things on the ground that only the console has, shown as the nearest thing the PC has.
GLOBE = re.compile(r"(?:Console_)?(?:Shrine|Power|PowerUp)Globe(?:Geo|_(?:Fortune|Blessed|Frenzied|Enlightened))?$", re.I)
# Creatures that only the console has, and what brings them in. Each has the model, the
# animations and the size of the plain one.
OWN_CREATURE = re.compile(r"_(?:(?:TM|QA)Unique_\d+|SiegeBreaker)$", re.I)
OWN_ROW = re.compile(r"_alt$", re.I)        # a second plan for the same thing
PC_GLOBE, PC_GLOBE_ITEM = "healthglobe", "healthglobe1"
# Scenery that only the console has, and the PC actor of the closest size.
SCENERY = [(re.compile(pattern + "_con$", re.I), pc) for pattern, pc in (
    (r"trOut_?(?:Old)?Tristram_BushB2?|BushK_trOut_Highlands", "bush_l_trout_wilderness"),
    (r"trOutTristram_BushC|BushB_trOut_Highlands", "wildernessbusha_trout_foliage"),
    (r"trOutTristram_BushD", "busha_highlands_trout"),
    (r"Bush_B_caOut_OasisPlants", "bush_large_a_caout_foliage"),
    (r"BushClumpA_caOut_OasisPlants", "bush_large_b_caout_foliage"),
    (r".*(?:bush|fern|plant).*", "brambles_trout_tristramfield"),
    (r"a3_battlefield_Barricade_Solid_Long_metal_ServerProp", "a3_battlefield_barricade_solid_metal_serverprop"),
    (r"a3_battlefield_Barricade", "a3_battlefield_barricade_solid"),
    (r"sandStormBig_caOut_Sandstorm", "sandstormbig_caout_caldext_sandstorm"),
    (r"CloudsBig_trOut_Highlands", "cloudssmall_trout_highlands"),
    (r".*", "markerlocation"),      # nothing like it: show nothing
)]
AFFIXES, NO_AFFIX = "AffixList", 0xFFFFFFFF
TIER = re.compile(r"(.*?)[ _](\d+(?:\.\d+)?|[ivx]+)((?: .*)?)$")
CONSOLE_PART = re.compile(r"_?(?:console|con)(?=[_ ]|$)|_1xx(?=_|$)|(?:^|(?<=_))1xx_", re.I)


def gbid(name):
    value = 0
    for letter in name.lower():
        value = value * 33 + ord(letter) & 0xFFFFFFFF
    return value


def names_to_try(name):
    return name.lower(), CONSOLE_PART.sub("", name).lower()


def tier(name):
    """("kings", 11, " secondary") for "kings xi secondary", or None."""
    found = TIER.match(name)
    if not found:
        return None
    stem, number, rest = found.groups()
    if number[0].isdigit():
        return stem, float(number), rest
    digits = [{"i": 1, "v": 5, "x": 10}[letter] for letter in number]
    following = digits[1:] + [0]
    return stem, float(sum(-a if a < b else a for a, b in zip(digits, following))), rest


def nearest_affix(name, theirs):
    """The console added higher tiers: use the PC's highest one that is not above it."""
    wanted = tier(name)
    if not wanted:
        return None
    known = [(tier(other), other) for other in theirs]
    for rest in (wanted[2], ""):
        same = [(t[1], other) for t, other in known if t and (t[0], t[2]) == (wanted[0], rest)]
        if same:
            return max([s for s in same if s[0] <= wanted[1]] or [min(same)])[1]
    return None


def scenery(name, theirs):
    """The PC name to show for the console's own scenery, or None."""
    return next((pc for pattern, pc in SCENERY if pattern.match(name) and pc in theirs), None)


def match_assets(ps3, pc):
    """Pairs (PS3 id, PC id, both ways) where they differ. The same id and name stays as it is.

    A pair works both ways unless the PS3 has the plain name as well as the console's own."""
    out = []
    for group, assets in ps3.items():
        theirs = {int(key): name.lower() for key, name in pc.get(group, {}).items()}
        by_name = {name: key for key, name in theirs.items()}
        ours = {name.lower() for name in assets.values()}
        for key, name in assets.items():
            exact, plain = names_to_try(name)
            if theirs.get(int(key)) == exact:
                continue
            if exact in by_name:
                out.append((int(key), by_name[exact], True))
            elif plain in by_name and by_name[plain] != int(key):
                out.append((int(key), by_name[plain], plain not in ours))
            elif GLOBE.match(name) and PC_GLOBE in by_name:
                out.append((int(key), by_name[PC_GLOBE], False))
            elif (like := OWN_CREATURE.sub("", name).lower()) in by_name:
                out.append((int(key), by_name[like], False))
            elif like := scenery(name, by_name):
                out.append((int(key), by_name[like], False))
    return out


def similar_item(name, items):
    """A plain item of the same sort. The PC client quits when it shows an item it does not know."""
    sort, same = name.split("_")[0].rstrip("s"), []
    while not same and len(sort) > 3:       # "shoulderpad" finds "shoulders"
        same = sorted(other for other in items if other.startswith(sort))
        sort = sort[:-1]
    return next((other for other in same if other.endswith("_001")), same[0] if same else None)


def match_rows(ps3, pc):
    out = []
    items = {name.lower() for table, rows in pc.items() if table.startswith("Items") for name in rows}
    for table, rows in ps3.items():
        theirs = {name.lower() for name in pc.get(table, ())}
        for name in rows:
            exact, plain = names_to_try(name)
            if exact in theirs:
                continue
            if plain in theirs:
                out.append((gbid(exact), gbid(plain), True))
            elif table == AFFIXES:
                near = nearest_affix(plain, theirs)
                out.append((gbid(exact), gbid(near) if near else NO_AFFIX, False))
            elif GLOBE.match(name) and PC_GLOBE_ITEM in theirs:
                out.append((gbid(exact), gbid(PC_GLOBE_ITEM), False))
            elif (like := OWN_ROW.sub("", plain)) in theirs:
                out.append((gbid(exact), gbid(like), False))
            elif table.startswith("Items") and (like := similar_item(plain, items)):
                out.append((gbid(exact), gbid(like), False))
    return out


def both_ways(assets=(), rows=()):
    """What to replace on the way to the PC, and on the way to the PS3."""
    to_pc, to_ps3 = {}, {}
    by_hand = {"sno": [(a, b, False) for a, b in ASSETS.items()],
               "gbid": [(gbid(a), gbid(b), True) for a, b in ROWS.items()]}
    for kind, pairs in ("sno", assets), ("gbid", rows):
        pairs = by_hand[kind] + list(pairs)
        to_pc[kind], to_ps3[kind] = {}, {}
        for ps3, pc, back in pairs:
            to_pc[kind].setdefault(ps3, pc)
            if back:
                to_ps3[kind].setdefault(pc, ps3)
    return to_pc, to_ps3


def make(names, tables):
    with open(names, encoding="utf-8") as file:
        names = json.load(file)
    ps3, pc = names["ps3"], names["pc"]
    ids = both_ways(match_assets(ps3["sno"], pc["sno"]), match_rows(ps3["gbid"], pc["gbid"]))
    with open(tables, "rb") as file:
        content = pickle.load(file)
    content["ids"] = ids
    with open(tables, "wb") as file:
        pickle.dump(content, file)
    print({kind: len(pairs) for kind, pairs in ids[0].items()})


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] != "make":
        sys.exit(__doc__)
    make(*sys.argv[2:])
