#!/usr/bin/env python3
"""Read and write PS3 Diablo III saves, and turn a play session back into one.

  python savefile.py ELF check SAVE          every file must come back byte for byte
  python savefile.py ELF show SAVE [FILE]    print what the files hold
  python savefile.py ELF copy SAVE NEW       read SAVE, write it to the new folder NEW

SAVE is a copy of the folder BLES01921-AUTOSAVE. The key and the message formats
are read from the game's own program, so neither is stored here. A save is only
ever written to a folder that does not exist yet. See docs/hero-save.md.
"""
import argparse
import hashlib
import json
import shutil
import struct
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from analyze_elf import REFERENCE  # noqa: E402

BASE = 0x10000                      # address of the program's first byte
KEY = 0x30858                       # the save code keeps its start value here
FORMATS = (                         # address and size of each format description
    (0xCEDD9C, 91), (0xCEF8C8, 854), (0xCEC3FC, 235), (0xCEF1E4, 1481), (0xCEEFC4, 217),
    (0xCEEDDC, 298), (0xCEFE4C, 2605), (0xCEDFF4, 3361), (0xCDC4A0, 388), (0xCEBA7C, 2229),
    (0xCDC6F0, 873))

HERO, ACCOUNT = "D3.Hero.SavedDefinition", "D3.Account.SavedDefinition"
FILES = {"ACCOUNT.DAT": (ACCOUNT, 0x8000), "PROFILE.DAT": ("D3.Console.Profile", 0x8000),
         "HEROES.IDX": ("D3.Console.HeroInfoList", 0x1000)}
MOVE_WAITS = (0.1, 0.2, 0.4, 0.8, 1.6)      # seconds between tries to rename a new save
HERO_LIMIT = 0x10000                # the game's buffer sizes: larger files do not load

MASK = (1 << 64) - 1
DELETED, HARDCORE = 8, 1            # bits of a hero's player_flags
# The server never sets these when it composes a hero (69ACC8), and
# storing its hero clears the old one first, so they would be lost.
KEPT = ("season_created", "console_data")
KEPT_DIGEST = ("create_time", "last_played_time", "delete_time")
CLASSES = {name: f"class_{name}" for name in
           ("barbarian", "demonhunter", "monk", "witchdoctor", "wizard")}
COUNTERS = ("monsters_killed", "elites_killed", "gold_collected")  # messages 351 to 353


class BadSave(ValueError):
    """The files are not a save this code can keep intact."""


def scramble(data, key, reading=False):
    """The game's file scrambling. Each stored byte becomes part of the key."""
    out = bytearray()
    for byte in data:
        result = byte ^ key & 255
        out.append(result)
        key = key >> 8 | (byte if reading else result) << 56
    return bytes(out)


# -- messages ---------------------------------------------------------------
def read_varint(data, at):
    value = shift = 0
    while True:
        if at >= len(data) or shift > 63:
            raise BadSave("a number runs past its end")
        byte = data[at]
        value |= (byte & 127) << shift
        at, shift = at + 1, shift + 7
        if byte < 128:
            return value & MASK, at


def varint(value):
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    return bytes(out + bytes([value]))


def split(data):
    """The fields of one message as (number, wire type, value)."""
    at = 0
    while at < len(data):
        tag, at = read_varint(data, at)
        number, wire = tag >> 3, tag & 7
        if wire == 0:
            value, at = read_varint(data, at)
        else:
            if wire == 2:
                size, at = read_varint(data, at)
            elif wire in (1, 5):
                size = 8 if wire == 1 else 4
            else:
                raise BadSave(f"unknown wire type {wire}")
            value, at = data[at:at + size], at + size
            if at > len(data):
                raise BadSave("a field runs past its end")
        yield number, wire, value


SIGNED = {"sint32", "sint64"}
FIXED = {"double": "<d", "float": "<f", "fixed64": "<Q", "fixed32": "<I",
         "sfixed32": "<i", "sfixed64": "<q"}
TYPES = {1: "double", 2: "float", 3: "int64", 4: "uint64", 5: "int32", 6: "fixed64",
         7: "fixed32", 8: "bool", 9: "string", 11: "message", 12: "bytes", 13: "uint32",
         14: "enum", 15: "sfixed32", 16: "sfixed64", 17: "sint32", 18: "sint64"}


class Field:
    def __init__(self, number, kind, repeated, type_name, default, packed=False):
        self.number, self.kind, self.repeated = number, kind, repeated
        self.type_name, self.default, self.packed = type_name, default, packed

    @property
    def wire(self):
        if self.kind in FIXED:
            return 1 if struct.calcsize(FIXED[self.kind]) == 8 else 5
        return 2 if self.kind in ("string", "bytes", "message") else 0

    def decode(self, raw):
        if self.kind in FIXED:
            return struct.unpack(FIXED[self.kind], raw)[0]
        if self.kind in SIGNED:
            return raw >> 1 ^ -(raw & 1)
        if self.kind in ("int32", "int64", "enum"):
            return raw - (1 << 64) if raw >> 63 else raw
        return raw.decode("utf-8", "surrogateescape") if self.kind == "string" else \
            bool(raw) if self.kind == "bool" else raw

    def encode(self, value):
        if self.kind in FIXED:
            return struct.pack(FIXED[self.kind], value)
        if self.kind in SIGNED:
            return (value << 1 ^ value >> 63) & MASK
        if self.kind == "string":
            return value.encode("utf-8", "surrogateescape")
        return value if self.kind in ("bytes", "message") else int(value) & MASK


class Message:
    """One message. Every field keeps its place, known or not, so nothing is lost."""

    def __init__(self, types, name, data=b""):
        self.types, self.name, self.fields = types, name, []
        by_number = {f.number: f for f in types[name].values()}
        for number, wire, value in split(data):
            field = by_number.get(number)
            if field and field.kind == "message" and wire == 2:
                value = Message(types, field.type_name, value)
            self.fields.append((number, wire, value))

    def __bytes__(self):
        out = bytearray()
        for number, wire, value in self.fields:
            out += varint(number << 3 | wire)
            if wire == 0:
                out += varint(value)
            else:
                value = bytes(value)
                out += varint(len(value)) + value if wire == 2 else value
        return bytes(out)

    def __eq__(self, other):
        return isinstance(other, Message) and self.name == other.name and bytes(self) == bytes(other)

    def field(self, name):
        return self.types[self.name][name]

    def __contains__(self, name):
        number = self.field(name).number
        return any(n == number for n, *_ in self.fields)

    def all(self, name):
        """Every value of a repeated field, packed or not."""
        field, out = self.field(name), []
        for number, wire, value in self.fields:
            if number != field.number:
                continue
            if wire == 2 and field.wire != 2:  # packed
                at = 0
                while at < len(value):
                    if field.wire == 0:
                        item, at = read_varint(value, at)
                    else:
                        size = 8 if field.wire == 1 else 4
                        item, at = value[at:at + size], at + size
                    out.append(field.decode(item))
            else:
                out.append(field.decode(value))
        return out

    def __getitem__(self, name):
        """The value, or the default if it is not there. Reading adds nothing."""
        field, values = self.field(name), self.all(name)
        if values:
            return values[-1]
        return Message(self.types, field.type_name) if field.kind == "message" else field.default

    def __delitem__(self, name):
        number = self.field(name).number
        self.fields = [f for f in self.fields if f[0] != number]

    def __setitem__(self, name, value):
        """Set a single value, in the place the game would write it."""
        field = self.field(name)
        if field.repeated:
            raise TypeError(f"{name} is a list")
        places = [i for i, f in enumerate(self.fields) if f[0] == field.number]
        if isinstance(value, Message):  # never share one between two places
            value = Message(value.types, value.name, bytes(value))
        entry = field.number, field.wire, field.encode(value)
        if places:
            self.fields[places[0]] = entry
            self.fields = [f for i, f in enumerate(self.fields) if i not in places[1:]]
        else:
            at = next((i for i, f in enumerate(self.fields) if f[0] > field.number), len(self.fields))
            self.fields.insert(at, entry)

    def extend(self, name, values):
        """Add to a list, in the place and form the game would write it."""
        field = self.field(name)
        new = [(field.number, field.wire, field.encode(value)) for value in values]
        if field.packed and new:
            new = [(field.number, 2, b"".join(varint(v) if field.wire == 0 else v for *_, v in new))]
        at = next((i for i, f in enumerate(self.fields) if f[0] > field.number), len(self.fields))
        self.fields[at:at] = new

    def open(self, name):
        """The message in a field, added if it is not there yet."""
        if name not in self:
            self[name] = Message(self.types, self.field(name).type_name)
        return self[name]

    def raw(self, name, other):
        """Make a field the same as in another message of this type."""
        del self[name]
        number = self.field(name).number
        same = Message(self.types, self.name, bytes(other)).fields
        same = [f for f in same if f[0] == number]
        at = next((i for i, f in enumerate(self.fields) if f[0] > number), len(self.fields))
        self.fields[at:at] = same

    def unknown(self, path=""):
        """Fields the format does not name, here and below."""
        known = {f.number for f in self.types[self.name].values()}
        for number, _, value in self.fields:
            if number not in known:
                yield f"{path}{self.name} field {number}"
            elif isinstance(value, Message):
                yield from value.unknown(path)

    def lines(self, indent=""):
        for name, field in self.types[self.name].items():
            for value in self.all(name) if name in self else ():
                if field.kind == "message":
                    yield f"{indent}{name}:"
                    yield from value.lines(indent + "  ")
                else:
                    yield f"{indent}{name}: {value!r}"


def plain(data):
    fields = {}
    for number, _, value in split(data):
        fields.setdefault(number, []).append(value)
    return fields


def default(kind, text):
    if kind in ("string", "bytes"):
        return "" if kind == "string" else b""
    if kind == "bool":
        return text == b"true"
    return float(text or 0) if kind in ("float", "double") else int(text or 0) if kind != "enum" else 0


def formats(files):
    """Message types from the descriptions the game's message library keeps."""
    types = {}

    def add(prefix, data):
        message = plain(data)
        name, found = f"{prefix}.{message[1][0].decode()}", {}
        for item in message.get(2, []):
            f = plain(item)
            kind = TYPES[f[5][0]]
            found[f[1][0].decode()] = Field(
                f[3][0], kind, f[4][0] == 3, f.get(6, [b"."])[0].decode()[1:],
                default(kind, f.get(7, [b""])[0]), plain(f.get(8, [b""])[0]).get(2) == [1])
        types[name] = found
        for nested in message.get(3, []):
            add(name, nested)

    for data in files:
        file = plain(data)
        for message in file.get(4, []):
            add(file[2][0].decode(), message)
    return types


class Format:
    """What this build's saves look like."""

    def __init__(self, key, types):
        self.key, self.types = key, types

    @classmethod
    def from_elf(cls, elf):
        if hashlib.sha256(elf).hexdigest() != json.loads(REFERENCE.read_text())["sha256"]:
            raise ValueError("Wrong reference ELF")
        key, = struct.unpack_from(">Q", elf, KEY - BASE)
        return cls(key, formats(elf[a - BASE:a - BASE + size] for a, size in FORMATS))

    def parse(self, name, data):
        message = Message(self.types, name, data)
        if bytes(message) != data:
            raise BadSave(f"{name} would not be written back the same")
        return message


def move(made, folder):
    """Rename a finished save. Windows can refuse that for a moment, so try for a while."""
    for wait in (*MOVE_WAITS, None):
        try:
            return made.rename(folder)
        except PermissionError as error:
            if wait is None:
                raise PermissionError(
                    f"{error}. The save is finished, but could not be moved to {folder}. "
                    f"It is in {made}") from error
        time.sleep(wait)


# -- the save folder --------------------------------------------------------
class Save:
    """All files of one save. Files this code does not change are kept as bytes."""

    def __init__(self, form, messages, others):
        self.form, self.messages, self.others = form, messages, others

    @staticmethod
    def kind(name):
        if name in FILES:
            return FILES[name]
        return (HERO, HERO_LIMIT) if name.endswith(".HRO") else None

    @classmethod
    def read(cls, form, folder):
        messages, others = {}, {}
        for path in sorted(Path(folder).iterdir()):
            if not path.is_file():
                raise BadSave(f"unexpected folder {path.name}")
            data, kind = path.read_bytes(), cls.kind(path.name)
            if not kind:
                others[path.name] = data
                continue
            if len(data) > kind[1]:
                raise BadSave(f"{path.name} is larger than the game reads")
            try:
                messages[path.name] = form.parse(kind[0], scramble(data, form.key, True))
            except BadSave as error:
                raise BadSave(f"{path.name}: {error}") from error
        missing = FILES.keys() - messages.keys()
        if missing:
            raise BadSave(f"missing {', '.join(sorted(missing))}")
        return cls(form, messages, others)

    def files(self):
        out = dict(self.others)
        for name, message in self.messages.items():
            data = scramble(bytes(message), self.form.key)
            if len(data) > self.kind(name)[1]:
                raise BadSave(f"{name} became larger than the game reads")
            out[name] = data
        return out

    def write(self, folder):
        """Write a new folder. It appears complete or not at all."""
        folder = Path(folder)
        if folder.exists():
            raise FileExistsError(f"{folder} exists. A save is only written to a new folder")
        files = self.files()
        work = Path(tempfile.mkdtemp(dir=folder.parent, prefix=folder.name))
        made, complete = work / "save", False
        try:
            made.mkdir()
            for name, data in files.items():
                (made / name).write_bytes(data)
            complete = True
            move(made, folder)
        finally:
            if not (complete and made.exists()):  # a finished save that did not move stays
                shutil.rmtree(work, ignore_errors=True)

    def copy(self):
        return Save(self.form, {n: self.form.parse(m.name, bytes(m)) for n, m in self.messages.items()},
                    dict(self.others))

    # -- heroes -------------------------------------------------------------
    def entry(self, identity):
        for info in self.messages["HEROES.IDX"].all("heroes"):
            if info["hero_id"] == identity:
                return info
        raise BadSave("the hero is not in HEROES.IDX")

    def hero_file(self, identity=None):
        """The file of a hero, by default the one last played."""
        identity = identity or self.messages["ACCOUNT.DAT"]["digest"]["last_played_hero_id"]
        name = self.entry(identity)["filename"]
        hero = self.messages.get(name)
        if not hero or hero["digest"]["hero_id"] != identity:
            raise BadSave(f"HEROES.IDX and {name} do not agree")
        return name

    def for_server(self, identity=None):
        """The hero and account a joining player needs, as the game's parser takes them."""
        hero = self.messages[self.hero_file(identity)]
        account = self.messages["ACCOUNT.DAT"]
        if hero["digest"]["player_flags"] & DELETED:
            raise BadSave("the hero is marked as deleted")
        if "digest" not in hero or "digest" not in account or len(account.all("partitions")) < 2:
            raise BadSave("the server would refuse this hero or account")
        return bytes(hero), bytes(account)

    def after_play(self, hero, account, now, counters=None, handicap=None):
        """A new Save with what the server composed.

        hero and account are the bytes of the server's messages. counters adds up
        what messages 351 to 353 reported. The rest is what the console's client
        does at 2461C and the server leaves out.
        """
        form, new = self.form, self.copy()
        hero, account = form.parse(HERO, hero), form.parse(ACCOUNT, account)
        name = self.hero_file(hero["digest"]["hero_id"])
        old, old_account = self.messages[name], self.messages["ACCOUNT.DAT"]
        strange = [*old.unknown(), *old_account.unknown()]
        if strange:
            raise BadSave(f"the save has fields this code does not know: {strange}")

        digest = hero.open("digest")
        for field in KEPT:
            hero.raw(field, old)
        for field in KEPT_DIGEST:
            digest.raw(field, old["digest"])
        # The server sends its whole name buffer: the name, a zero and what was behind it.
        digest["hero_name"] = digest["hero_name"].split("\0")[0]
        digest["last_played_time"] = now
        console = hero.open("console_data")
        if handicap is not None:
            console["last_played_handicap"] = handicap

        # The server also puts the attributes in a field older saves used.
        # The console leaves that field alone.
        account.raw("deprecated_saved_attributes", old_account)
        completed = digest["highest_completed_difficulty"]
        if completed > account["console_data"]["highest_completed_difficulty"]:
            account.open("console_data")["highest_completed_difficulty"] = completed

        profile = new.messages["PROFILE.DAT"].open("account_profile")
        for field, amount in (counters or {}).items():
            if field not in COUNTERS or amount < 0:
                raise ValueError(f"not a counter: {field} {amount}")
            for record in (console.open("hero_profile"), profile):
                record[field] = record[field] + amount
            if field == "monsters_killed" and digest["player_flags"] & HARDCORE:
                profile["hardcore_monsters_killed"] = profile["hardcore_monsters_killed"] + amount
        played = max(0, digest["time_played"] - old["digest"]["time_played"])
        update_profile(profile, hero, played)
        update_entry(new.entry(digest["hero_id"]), hero)

        new.messages[name], new.messages["ACCOUNT.DAT"] = hero, account
        return new


def raise_to(message, name, value):
    if name not in message or message[name] < value:
        message[name] = value


def gbid(name):
    """The game's number for a name in its balance data."""
    value = 0
    for char in name.lower():
        value = value * 33 + ord(char) & 0xFFFFFFFF
    return value - (1 << 32) if value >> 31 else value


def update_profile(profile, hero, played):
    """PROFILE.DAT as the client (2461C) leaves it, apart from the counters."""
    digest, bosses = hero["digest"], hero["saved_data"].all("boss_kill_flags")
    difficulty, level = digest["last_played_difficulty"], digest["level"]
    raise_to(profile, "highest_difficulty", difficulty)
    flags = bosses[difficulty] if 0 <= difficulty < len(bosses) else 0
    for act in range(1, 5):
        if flags >> act + 1 & 1:
            raise_to(profile, f"highest_boss_difficulty_{act}", difficulty)
    if digest["player_flags"] & HARDCORE:
        raise_to(profile, "highest_hardcore_level", level)
    for name, field in CLASSES.items():
        if digest["gbid_class"] == gbid(name):
            info = profile.open(field)
            info["playtime"] = info["playtime"] + played
            raise_to(info, "highest_level", level)
            raise_to(info, "highest_difficulty", difficulty)


def update_entry(entry, hero):
    """A hero's line in HEROES.IDX, made new as 36FBA0 and 370114 do."""
    digest, console = hero["digest"], hero["console_data"]
    if len(digest["visual_equipment"].all("visual_item")) != 8:
        raise BadSave("a hero needs eight visible items")
    filename, entry.fields = entry["filename"], []
    entry["filename"] = filename
    for field in ("hero_id", "hero_name", "gbid_class", "level", "alt_level", "player_flags",
                  "last_played_act", "last_played_difficulty", "highest_unlocked_difficulty",
                  "visual_equipment", "create_time", "time_played"):
        entry[field] = digest[field]
    profile = console["hero_profile"]
    for field in ("death_time", *COUNTERS):
        entry[field] = profile[field]
    killer, killed = entry.open("killer_info"), "killer_info" in profile
    killer["sno_killer"] = profile["killer_info"]["sno_killer"] if killed else -1
    killer["rarity"] = profile["killer_info"]["rarity"] if killed else 0xFFFFFFFF
    if killer["rarity"] == 2:  # only this kind of monster has a made-up name
        killer.raw("rare_name_gbids", profile["killer_info"])
    entry["killer_name"] = console["killer_name"] if killed else ""


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("elf", type=Path)
    parser.add_argument("command", choices=("check", "show", "copy"))
    parser.add_argument("save", type=Path)
    parser.add_argument("extra", nargs="?")
    args = parser.parse_args()
    save = Save.read(Format.from_elf(args.elf.read_bytes()), args.save)
    if args.command == "check":
        for name, data in save.files().items():
            if data != (args.save / name).read_bytes():
                raise SystemExit(f"{name} does not come back the same")
            message = save.messages.get(name)
            strange = list(message.unknown()) if message else []
            print(f"{name}: same, {len(data)} bytes" + ("" if message else ", not decoded")
                  + (f", unknown: {strange}" if strange else ""))
        save.for_server()
        print("The last played hero is ready for the server.")
    elif args.command == "show":
        for name in [args.extra] if args.extra else save.messages:
            print(f"== {name}", *save.messages[name].lines("  "), sep="\n")
    else:
        if not args.extra:
            parser.error("copy needs a new folder")
        save.write(args.extra)
        print(f"Wrote {args.extra}")


if __name__ == "__main__":
    main()
