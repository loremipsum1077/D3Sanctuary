"""Put PC values on top of console definitions, and log what was done with each.

Run the steps of compare_definitions.py first. This tool reads the same work
folder. It writes complete console files to work/merged and one line per file
to work/decisions.tsv. Both hold game data, so keep them below build.

A merged file is always the console file with single values exchanged. A file,
or a named row of a balance table, changes completely or not at all. The server
keeps the console version when a PC value refers to something that only PC has,
or when the PC file lacks a part that the server needs."""
import argparse
from collections import Counter
from pathlib import Path
import shutil
import struct

from casc_storage import StorageError
from compare_definitions import HEADER, Comparison, read_layouts, read_sizes

SIGNATURE = 0xDEADBEEF
POWER, GAME_BALANCE = 29, 20
FORMULA = 4  # A tag that holds a text and its compiled form.
ASSET_TAG = 2
NOTHING = (0, 0xFFFFFFFF)


class Keep(Exception):
    """The console version stays. The message is the reason."""


def name_hash(name):
    value = 0
    for byte in name.lower().encode("latin-1"):
        value = (value * 33 + byte) & 0xFFFFFFFF
    return value


def read_tags(data):
    """Return {tag: (kind, value, raw entry)} from a tag list."""
    tags, at = {}, 4
    for _ in range(struct.unpack_from("<I", data)[0]):
        start = at
        kind, tag = struct.unpack_from("<II", data, at)
        at += 8
        if kind == FORMULA:
            text, code = struct.unpack_from("<I4xI", data, at + 20)
            at += 32 + (text + 3 & ~3) + code
        else:
            at += 4
        tags[tag] = (kind, data[start + 8:at], data[start:at])
    if at != len(data):
        raise StorageError("unknown tag format")
    return tags


def write_tags(tags):
    return struct.pack("<I", len(tags)) + b"".join(raw for _, _, raw in tags.values())


class Merger(Comparison):
    """Walk both files like the comparison, and collect the PC values."""

    def __init__(self, types, sizes, assets, names):
        super().__init__(types, sizes)
        self.assets, self.names = assets, names
        self.reset()

    def merge(self, group, number, pc, console, skip=()):
        """Return the new body and the number of changed values."""
        self.reset(skip)
        self.walk(group, number, pc, 0, console, 0)
        out = bytearray(console)
        return out, self.apply(out)

    def reset(self, skip=()):
        self.wanted, self.added, self.loose, self.skip = {}, {}, [], skip

    def apply(self, out):
        changes = 0
        for at, value in self.wanted.items():
            if out[at:at + len(value)] != value:
                out[at:at + len(value)] = value
                changes += 1
        for at, (data, count) in self.added.items():
            out += bytes(-len(out) % 16)  # Other lists may share the old data, so add the new one at the end.
            struct.pack_into("<II", out, at, len(out), len(data))
            out += data
            changes += count
        return changes

    def walk_data(self, group, where, field, what, pc, pc_at, console, console_at):
        if what == "DT_TAGMAP" and where not in self.skip:
            self.merge_tags(where, pc, pc_at, console, console_at)
        else:
            super().walk_data(group, where, field, what, pc, pc_at, console, console_at)

    def merge_tags(self, where, pc, pc_at, console, console_at):
        first, size = struct.unpack_from("<II", pc, pc_at)
        other, other_size = struct.unpack_from("<II", console, console_at)
        new = read_tags(pc[first:first + size]) if size else {}
        old = read_tags(console[other:other + other_size]) if other_size else {}
        # PC also writes tags with their default value. Those change nothing.
        self.loose += [(tag, new[tag][1]) for tag in sorted(new.keys() - old.keys())]
        changed = [tag for tag in new.keys() & old.keys() if new[tag][:2] != old[tag][:2]]
        if not changed:
            return
        for tag in changed:
            if new[tag][0] == ASSET_TAG:
                self.check(f"{where} tag {tag:#x}", "DT_SNO", new[tag][1])
        self.added[console_at] = write_tags({tag: new.get(tag, entry) for tag, entry in old.items()}), len(changed)

    def note(self, group, where):
        if where in self.skip:
            return
        raise Keep(f"{where} has another size or text")

    def want(self, at, value):
        # Two fields can share stored data on the console. They must agree.
        if self.wanted.setdefault(at, value) != value:
            raise Keep("fields that share data on the console differ on PC")

    def value(self, group, where, number, pc, pc_at, console, console_at):
        kind = self.types[number]
        if kind["size"] > 0:
            self.walk(group, number, pc, pc_at, console, console_at)
            return
        size = self.size(number)
        new, old = pc[pc_at:pc_at + size], console[console_at:console_at + size]
        if len(new) != size or len(old) != size:
            raise StorageError("the layouts do not fit the data")
        if new == old:
            self.want(console_at, old)
            return
        if kind["name"] == "DT_FLOAT":
            a, b = struct.unpack("<f", new)[0], struct.unpack("<f", old)[0]
            if abs(a - b) <= 1e-3 * max(1, abs(b)):
                self.want(console_at, old)
                return
        self.check(where, kind["name"], new)
        self.want(console_at, new)

    def check(self, where, kind, value):
        numbers = struct.unpack(f"<{len(value) // 4}I", value) if len(value) % 4 == 0 else ()
        if kind == "DT_SNO" and numbers[0] not in NOTHING and numbers[0] not in self.assets:
            raise Keep(f"{where} refers to an asset that the console lacks")
        if kind == "DT_SNONAME_HANDLE" and numbers[-1] not in NOTHING and numbers[-1] not in self.assets:
            raise Keep(f"{where} refers to an asset that the console lacks")
        if kind == "DT_GBID" and numbers[0] not in NOTHING and numbers[0] not in self.names:
            raise Keep(f"{where} refers to a balance row that the console lacks")


class Tables:
    """Find the rows of a balance table in both files."""

    def __init__(self, merger, number):
        self.merger, self.fields = merger, []
        for field in merger.types[number]["fields"]:
            for part in merger.types[field["type"]]["fields"]:
                if merger.types[part["type"]]["name"] == "DT_VARIABLEARRAY":
                    self.fields.append((field["offset"], part["element"]))

    def rows(self, pc, console):
        for at, element in self.fields:
            first, size = struct.unpack_from("<II", pc, at)
            other, other_size = struct.unpack_from("<II", console, at)
            step, other_step = self.merger.match(element)[0], self.merger.size(element)
            if size % step or other_size % other_step:
                raise Keep("a table has an unknown row size")
            if size or other_size:
                yield (element, [first + step * row for row in range(size // step)],
                       [other + other_step * row for row in range(other_size // other_step)])

    def named(self, element):
        fields = self.merger.types[element]["fields"]
        return (len(fields) > 1 and fields[0]["offset"] == 0 and fields[0]["flags"] & 0x700000 and
                self.merger.types[fields[0]["type"]]["name"] == "SerializeData")


def text_at(data, at, size=256):
    return data[at:at + size].split(b"\0")[0].decode("latin-1")


def console_name(console, at):
    first, size = struct.unpack_from("<II", console, at)
    return text_at(console, first, size)


def pair_rows(merger, tables, element, pc, left, console, right):
    """Return [(PC row, console row, name)] and the rows that only PC has."""
    if tables.named(element):
        places = {text_at(pc, at).lower(): at for at in left}
        names = [console_name(console, at) for at in right]
        if len(places) != len(left):
            raise Keep("a table repeats a name")
        pairs = [(places.pop(name.lower()), at, name) for name, at in zip(names, right) if name.lower() in places]
        return pairs, len(places)
    if merger.types[element]["name"] == "HandicapLevel":
        return pair_difficulties(pc, left, console, right), 0
    if len(left) != len(right):
        raise Keep("a table without names has another length")
    return [(a, b, str(row)) for row, (a, b) in enumerate(zip(left, right))], 0


def pair_difficulties(pc, left, console, right):
    """PC starts this table with one more unused row, so its rows sit one lower.

    The row for Normal is empty on PC. The console row stays, as its zeros would
    leave monsters without health. Prove the shift with the highest levels."""
    def health(data, rows, row):
        return struct.unpack_from("<2f", data, rows[row])

    shifted = len(left) == len(right) == 21 and not any(health(pc, left, 0) + health(pc, left, 1))
    if not shifted or any(health(pc, left, row + 1) != health(console, right, row) for row in range(10, 20)):
        raise Keep("the difficulty levels do not line up")
    return [(left[row + 1], right[row], f"level {row}") for row in range(1, 20)]


def merge_tables(merger, kind, pc, console, log):
    tables, out, changes, kept = Tables(merger, kind["type"]), bytearray(console), 0, 0
    for element, left, right in tables.rows(pc, console):
        pairs, extra = pair_rows(merger, tables, element, pc, left, console, right)
        name = merger.types[element]["name"]
        if extra:
            log(f"{name}: {extra} rows that only PC has", "left out")
        for a, b, row in pairs:
            merger.reset()
            try:
                merger.walk(name, element, pc, a, console, b)
            except Keep as reason:
                log(f"{name}: {row}", f"kept console: {reason}")
                kept += 1
                continue
            changes += merger.apply(out)
    return out, changes, kept


def merge_power(merger, kind, pc, console):
    """Use the PC settings only if the server needs no script for this power."""
    number = kind["type"]
    fields = merger.types[number]["fields"]
    script = next(at for at, field in enumerate(fields)
                  if merger.types[field["type"]]["name"] == "DT_VARIABLEARRAY")
    out, changes = merger.merge(kind["name"], number, pc, console, {f"{merger.types[number]['name']}#{script}"})
    if changes and struct.unpack_from("<II", console, fields[script - 1]["offset"])[1]:
        raise Keep(f"{changes} settings differ, but the PC file lacks the script")
    return out, changes


def collect_names(merger, kind, folder):
    """Return the hash of every row name in the console balance tables."""
    names, tables = set(), Tables(merger, kind["type"])
    for path in folder.glob(f"{GAME_BALANCE}_*.bin"):
        data = path.read_bytes()
        for at, element in tables.fields:
            first, size = struct.unpack_from("<II", data, at)
            if tables.named(element):
                names.update(name_hash(console_name(data, row))
                             for row in range(first, first + size, merger.size(element)))
    return names


def merge_all(work):
    lines = (work / "layouts.tsv").read_text(encoding="utf-8").splitlines()
    groups, types = read_layouts(lines)
    versions = {int(p[1]): int(p[8]) for p in (line.split("\t") for line in lines) if p[0] == "group"}
    assets = {int(p[2]) for p in (line.split("\t") for line in lines) if p[0] == "asset"}
    if not assets:
        raise StorageError("write the layouts again: they do not list the console assets")
    merger = Merger(types, read_sizes((work / "sizes.dat").read_bytes()), assets, set())
    merger.names = collect_names(merger, groups[GAME_BALANCE], work / "console")
    if (work / "merged").exists():
        shutil.rmtree(work / "merged")
    (work / "merged").mkdir()
    totals, decisions, extra = {}, [], {}
    for path in sorted((work / "pc").glob("*.bin"), key=lambda path: tuple(map(int, path.stem.split("_")))):
        group, number = map(int, path.stem.split("_"))
        kind, count = groups[group], totals.setdefault(group, Counter())

        def log(part, decision):
            decisions.append(f"{kind['name']}\t{number}\t{part}\t{decision}\n")

        other = work / "console" / path.name
        if not other.exists():
            count["PC only"] += 1
            log("file", "left out: only PC has it")
            continue
        pc, console = path.read_bytes()[HEADER:], other.read_bytes()
        try:
            if struct.unpack_from("<I", path.read_bytes(), 4)[0] != kind["pc_version"]:
                raise Keep("unknown PC format version")
            if group == GAME_BALANCE:
                out, changes, kept = merge_tables(merger, kind, pc, console, log)
                count["rows kept"] += kept
            elif group == POWER:
                out, changes = merge_power(merger, kind, pc, console)
            else:
                out, changes = merger.merge(kind["name"], kind["type"], pc, console)
        except Keep as reason:
            count["console kept"] += 1
            log("file", f"kept console: {reason}")
            continue
        # A tag that only PC writes nearly always has one value, its default.
        for tag, value in merger.loose:
            extra.setdefault((group, tag), {}).setdefault(value, set()).add(number)
        note = f", {len(merger.loose)} tags only written on PC" if merger.loose else ""
        if not changes:
            count["same"] += 1
            log("file", "kept console: no difference found" + note)
            continue
        count["PC values"] += 1
        count["values"] += changes
        log("file", f"PC values: {changes}" + note)
        header = struct.pack("<4I", SIGNATURE, versions[group], 0, 0)
        (work / "merged" / path.name).write_bytes(header + out)
    for (group, tag), values in sorted(extra.items()):
        usual = max(values, key=lambda value: len(values[value]))
        for number in sorted(set().union(*(files for value, files in values.items() if value != usual))):
            decisions.append(f"{groups[group]['name']}\t{number}\ttag {tag:#x}\tnot merged: only PC has it, with a rare value\n")
            totals[group]["tags not merged"] += 1
    (work / "decisions.tsv").write_text("".join(decisions), encoding="utf-8")
    return {groups[group]["name"]: count for group, count in sorted(totals.items())}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("work", type=Path, help="the folder that compare_definitions.py filled, below build")
    for name, count in merge_all(parser.parse_args().work).items():
        print(f"{name}: " + ", ".join(f"{key} {value}" for key, value in count.items() if value))
