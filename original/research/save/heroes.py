#!/usr/bin/env python3
"""Start a save without a console: an empty one, and new heroes in it.

  python heroes.py ELF list SAVE                         the heroes, as JSON
  python heroes.py ELF delete NEW NUMBER --from SAVE     NEW is SAVE without this hero
  python heroes.py ELF new NEW NAME CLASS [--female] [--hardcore] [--from SAVE]

"new" writes the folder NEW with one more hero than SAVE has, or with only that one. CLASS
is one of barbarian, demonhunter, monk, witchdoctor and wizard. The files are the same as
the console writes when it makes a hero, byte for byte; see docs/hero-save.md.
"""
import argparse
import json
import re
import secrets
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from savefile import (ACCOUNT, CLASSES, DELETED, FILES, HARDCORE, HERO, BadSave, Format, Message, Save,  # noqa: E402
                      gbid, update_entry)

FEMALE = 2                              # in a hero's flags
MOST = 13                               # heroes the console's menu has room for
NAME = re.compile(r"[A-Za-z][A-Za-z0-9]{1,11}")
ACCOUNT_VERSION, HERO_VERSION = 108, 903
PARTITIONS, CRAFTERS, OLD_CRAFTERS = 4, 3, 12
CLASS_TABLE = 7                         # the balance table that a hero's attributes belong to
NOBODY = -1
# What a new account's banner looks like on the console.
BANNER = {"banner_shape": 0, "sigil_main": 0, "sigil_accent": 0, "pattern_color": 1797588777,
          "background_color": 1797588777, "sigil_color": 3948365221, "sigil_placement": 2670482216,
          "pattern": 0, "use_sigil_variant": True}


def append(message, name, value):
    """One more entry of a list of messages."""
    field = message.field(name)
    at = max((i + 1 for i, f in enumerate(message.fields) if f[0] <= field.number), default=0)
    message.fields.insert(at, (field.number, 2, value))


def part(message, name):
    """An empty message of the type that a field holds."""
    return Message(message.types, message.field(name).type_name)


def attributes(message, name, table, row):
    handle = message.open(name).open("gb_handle")
    handle["game_balance_type"], handle["gbid"] = table, row


def crafters(message, name, count):
    owner = message.open(name)
    for _ in range(count):
        crafter = part(owner, "crafter_data")
        crafter["level"], crafter["cooldown_end"] = 0, 0
        append(owner, "crafter_data", crafter)


def empty(form):
    """The save of a player who has made no hero yet."""
    account = Message(form.types, ACCOUNT)
    account["version"] = ACCOUNT_VERSION
    digest = account.open("digest")
    digest["version"] = ACCOUNT_VERSION
    identity = digest.open("last_played_hero_id")
    identity["id_high"], identity["id_low"] = 0, 0
    banner = digest.open("banner_configuration")
    for name, value in BANNER.items():
        banner[name] = value
    digest["flags"] = 0
    for number in range(PARTITIONS):
        partition = part(account, "partitions")
        partition["partition_id"] = number
        attributes(partition, "saved_attributes", NOBODY, NOBODY)
        crafters(partition, "crafter_data", CRAFTERS)
        append(account, "partitions", partition)
    attributes(account, "deprecated_saved_attributes", NOBODY, NOBODY)
    crafters(account, "deprecated_crafter_normal_data", OLD_CRAFTERS)
    crafters(account, "deprecated_crafter_hardcore_data", OLD_CRAFTERS)
    account.open("console_data")["version_required"] = 2
    profile = Message(form.types, FILES["PROFILE.DAT"][0])
    profile.open("account_profile")
    return Save(form, {"ACCOUNT.DAT": account, "PROFILE.DAT": profile,
                       "HEROES.IDX": Message(form.types, FILES["HEROES.IDX"][0])}, {})


def heroes(save):
    """The heroes that can be played: (number, digest). The number names one in later calls."""
    out = []
    for info in save.messages["HEROES.IDX"].all("heroes"):
        hero = save.messages.get(info["filename"])
        if hero and not hero["digest"]["player_flags"] & DELETED:
            out.append((info["filename"].removesuffix(".HRO"), hero["digest"]))
    return out


def select(save, number):
    """A copy of the save in which this hero was played last, so that the next game is with it."""
    if number not in [known for known, _ in heroes(save)]:
        raise BadSave(f"there is no hero {number} in this save")
    new = save.copy()
    identity = new.messages[f"{number}.HRO"]["digest"]["hero_id"]
    new.messages["ACCOUNT.DAT"].open("digest")["last_played_hero_id"] = identity
    return new


def delete(save, number):
    """A copy of the save without this hero. The game marks a deleted hero and keeps the file."""
    new = select(save, number)
    for flags in new.messages[f"{number}.HRO"].open("digest"), new.entry(new.messages[f"{number}.HRO"]["digest"]["hero_id"]):
        flags["player_flags"] = flags["player_flags"] | DELETED
    left = heroes(new)
    return select(new, left[-1][0]) if left else new


def add(save, name, kind, female=False, hardcore=False, now=None, identity=None):
    """A copy of the save with a new hero of level 1, who is played next."""
    if not NAME.fullmatch(name):
        raise BadSave("A hero's name has 2 to 12 letters or digits and starts with a letter. Spaces and accents do not work.")
    if kind not in CLASSES:
        raise BadSave(f"There is no class {kind}.")
    new = save.copy()
    index = new.messages["HEROES.IDX"]
    if len(heroes(save)) >= MOST:
        raise BadSave(f"There is no room for more than {MOST} heroes.")
    high, low = identity or (secrets.randbits(63) | 1, 0)
    taken = {info["filename"] for info in index.all("heroes")}
    while not identity and (not low & 0xFFFFFFFF or f"{low & 0xFFFFFFFF:08X}.HRO" in taken):
        low = secrets.randbits(63)
    filename = f"{low & 0xFFFFFFFF:08X}.HRO"

    hero = Message(save.form.types, HERO)
    hero["version"] = HERO_VERSION
    digest = hero.open("digest")
    digest["version"] = HERO_VERSION
    number = digest.open("hero_id")
    number["id_high"], number["id_low"] = high, low
    digest["hero_name"], digest["gbid_class"], digest["level"] = name, gbid(kind), 1
    digest["player_flags"] = (FEMALE if female else 0) | (HARDCORE if hardcore else 0)
    worn = digest.open("visual_equipment")
    for _ in range(8):
        item = part(worn, "visual_item")
        item["effect_level"] = 0
        append(worn, "visual_item", item)
    for field, value in (("last_played_act", 0), ("highest_unlocked_act", 0), ("last_played_difficulty", 0),
                         ("highest_unlocked_difficulty", 0), ("last_played_quest", -1),
                         ("last_played_quest_step", -1), ("time_played", 0),
                         ("highest_completed_difficulty", -1),
                         ("create_time", int(time.time()) if now is None else now), ("alt_level", 0)):
        digest[field] = value
    attributes(hero, "saved_attributes", CLASS_TABLE, gbid(kind))

    entry = part(index, "heroes")
    entry["filename"] = filename
    update_entry(entry, hero)
    append(index, "heroes", entry)
    new.messages[filename] = hero
    return select(new, filename.removesuffix(".HRO"))


def describe(number, digest):
    kinds = {gbid(name): name for name in CLASSES}
    return {"id": number, "name": digest["hero_name"].split("\0")[0], "class": kinds.get(digest["gbid_class"], ""),
            "level": digest["level"], "hardcore": bool(digest["player_flags"] & HARDCORE)}


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("elf", type=Path)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list").add_argument("save", type=Path)
    remove = commands.add_parser("delete")
    remove.add_argument("folder", type=Path)
    remove.add_argument("number")
    remove.add_argument("--from", dest="source", type=Path, required=True)
    make = commands.add_parser("new")
    make.add_argument("folder", type=Path)
    make.add_argument("name")
    make.add_argument("kind", choices=CLASSES)
    make.add_argument("--female", action="store_true")
    make.add_argument("--hardcore", action="store_true")
    make.add_argument("--from", dest="source", type=Path)
    options = parser.parse_args(arguments)
    form = Format.from_elf(options.elf.read_bytes())
    if options.command == "list":
        print(json.dumps([describe(*hero) for hero in heroes(Save.read(form, options.save))]))
    elif options.command == "delete":
        delete(Save.read(form, options.source), options.number).write(options.folder)
        print(f"Wrote {options.folder}")
    else:
        save = Save.read(form, options.source) if options.source else empty(form)
        add(save, options.name, options.kind, options.female, options.hardcore).write(options.folder)
        print(f"Wrote {options.folder}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
