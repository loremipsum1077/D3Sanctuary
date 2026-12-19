"""Compare definitions of a local PC installation with console ones, field by field.

Work in three steps. Keep every output below build, which git ignores.

  list     copy the PC definitions and write the list of their numbers
  (export) run the full server with D3_WRITE_LAYOUTS, then with D3_EXPORT_LIST
           and D3_EXPORT_FOLDER to write the layouts and console definitions
  report   compare both folders and print counts

The report holds type names, field positions and counts. It prints no values."""
import argparse
from collections import Counter, defaultdict
from pathlib import Path
import struct

from casc_storage import Storage, StorageError

GROUPS = 70
HEADER = 16  # Signature, version and two fields that the loader removes.
CONSOLE_ONLY = 0x700000  # Field flags for the three console platforms.
SERVER_ONLY = 0x400
SIZES = {"DT_BYTE": 1, "DT_WORD": 2, "DT_INT64": 8}
BLOBS = ("DT_CSTRING", "DT_TAGMAP", "DT_FORMULA", "DT_STRING_FORMULA")
# The groups that a server reads for the world, quests, monsters and balance.
SERVER_GROUPS = (2, 15, 17, 20, 21, 22, 24, 25, 28, 29, 31, 33, 34, 39, 43, 48, 49, 51, 56, 58, 64)


def read_contents(data):
    """Return {group: [definition numbers]} and the full count per group."""
    present = struct.unpack_from(f"<{GROUPS}I", data)
    offsets = struct.unpack_from(f"<{GROUPS}I", data, 4 * GROUPS)
    complete = struct.unpack_from(f"<{GROUPS}I", data, 8 * GROUPS)
    start = 12 * GROUPS + 4
    return ({group: [struct.unpack_from("<iiI", data, start + offsets[group] + 12 * at)[1]
                     for at in range(present[group])] for group in range(GROUPS)}, complete)


def read_sizes(data):
    """Return {type name: (size, field offsets)} from the PC size table."""
    sizes = {}
    for at in range(4, len(data) - 1091, 1092):
        name = data[at:at + 64].split(b"\0")[0].decode("ascii")
        values = struct.unpack_from("<257I", data, at + 64)
        sizes.setdefault(name, (values[0], values[1:]))
    return sizes


def read_layouts(lines):
    groups, types, fields = {}, {}, None
    for line in lines:
        kind, *rest = line.rstrip("\n").split("\t")
        if kind == "group":
            groups[int(rest[0])] = {"name": rest[1], "type": int(rest[2]), "pc_version": int(rest[3])}
        elif kind == "type":
            fields = []
            types[int(rest[0])] = {"name": rest[1], "size": int(rest[2]), "selector": int(rest[3]), "fields": fields}
        elif kind == "field":
            names = ("type", "element", "offset", "data", "count", "flags", "variant", "used")
            fields.append(dict(zip(names, map(int, rest))))
    return groups, types


class Comparison:
    def __init__(self, types, sizes):
        self.types, self.sizes, self.cache = types, sizes, {}
        self.differences, self.rounding, self.partial = Counter(), Counter(), set()

    def size(self, number):
        kind = self.types[number]
        return kind["size"] if kind["size"] > 0 else SIZES.get(kind["name"], 4)

    def match(self, number):
        """Return (PC size, [(field number, PC offset)]) for one type."""
        if number not in self.cache:
            self.cache[number] = self.find_match(self.types[number])
        return self.cache[number]

    def find_match(self, kind):
        fields, name = kind["fields"], kind["name"]
        if kind["size"] < 0:
            return SIZES.get(name, 4), []
        if name.startswith("DT_"):
            return kind["size"], [(at, field["offset"]) for at, field in enumerate(fields)]
        shared = [at for at, field in enumerate(fields) if not field["flags"] & CONSOLE_ONLY]
        size, offsets = self.sizes.get(name, (kind["size"], ()))
        known = max((at for at, value in enumerate(offsets) if value), default=-1) + 1
        special = {
            # PC keeps formula text between the numbers and the compiled script.
            "Power": [(0, 1), (1, 2), (2, 3), (3, 5), (4, 8), (5, 9), (6, 10)],
            "MarkerLink": [],  # Two names on PC, two hashes on console.
            "BossEncounter": [(at, at) for at in shared],  # Three more fields at the end.
            "NavMeshDef": [(at, at) for at in shared],  # Console packs the squares.
        }
        if name in special:
            if name in ("NavMeshDef", "MarkerLink", "Power"):
                self.partial.add(name)
            return size, [(at, offsets[place]) for at, place in special[name]]
        if name == "Item":
            self.partial.add(name)
            # Later fields of an item are ordered differently.
            return size, [(at, offsets[place + 1]) for place, at in enumerate(shared) if at <= 90]
        if known == len(shared) + 1 and fields and fields[0]["flags"] & CONSOLE_ONLY and not offsets[0]:
            # PC starts with a readable name. Console stores its hash.
            return size, [(at, offsets[place + 1]) for place, at in enumerate(shared)]
        if known <= len(shared) and (known >= len(shared) - 2 or size == kind["size"]):
            return size, [(at, offsets[place]) for place, at in enumerate(shared)]
        # The table knows another type of this name. Assume the console layout.
        return kind["size"], [(at, fields[at]["offset"]) for at in shared]

    def note(self, group, where):
        self.differences[group, where] += 1

    def walk(self, group, number, pc, pc_at, console, console_at):
        kind = self.types[number]
        name = kind["name"]
        _, fields = self.match(number)
        starts = {kind["fields"][at]["offset"]: place for at, place in fields
                  if self.types[kind["fields"][at]["type"]]["name"] == "SerializeData"}
        variant = struct.unpack_from("<i", console, console_at + kind["selector"])[0] if kind["selector"] >= 0 else None
        for at, place in fields:
            field = kind["fields"][at]
            what = self.types[field["type"]]["name"]
            where = f"{name}#{at}"
            if variant is not None and field["variant"] not in (-1, variant):
                continue
            if field["flags"] & SERVER_ONLY or what in ("SerializeData", "DT_VARIABLEARRAY_COUNT", "DT_FLAG"):
                continue
            here, there = pc_at + place, console_at + field["offset"]
            if what in ("DT_VARIABLEARRAY",) + BLOBS and field["data"]:
                start = starts.get(field["offset"] + field["data"])
                if start is None:
                    self.partial.add(name)
                    continue
                self.walk_data(group, where, field, what, pc, pc_at + start, console, there + field["data"])
            elif what == "DT_FIXEDARRAY":
                for entry in range(field["count"]):
                    self.value(group, where, field["element"], pc, here + entry * self.match(field["element"])[0],
                               console, there + entry * self.size(field["element"]))
            elif what == "DT_CHARARRAY":
                if (pc[here:here + field["count"]].split(b"\0")[0] !=
                        console[there:there + field["count"]].split(b"\0")[0]):
                    self.note(group, where)
            else:
                self.value(group, where, field["type"], pc, here, console, there)

    def walk_data(self, group, where, field, what, pc, pc_at, console, console_at):
        first, length = struct.unpack_from("<II", pc, pc_at)
        other, other_length = struct.unpack_from("<II", console, console_at)
        element = field["element"]
        if what != "DT_VARIABLEARRAY" or self.types[element]["name"] in ("DT_NULL", "DT_BYTE"):
            if pc[first:first + length] != console[other:other + other_length]:
                self.note(group, where)
            return
        step, other_step = self.match(element)[0], self.size(element)
        if length % step or other_length % other_step or length // step != other_length // other_step:
            self.note(group, where + " count")
            return
        for entry in range(length // step):
            self.value(group, where, element, pc, first + entry * step, console, other + entry * other_step)

    def value(self, group, where, number, pc, pc_at, console, console_at):
        if self.types[number]["size"] > 0:
            self.walk(group, number, pc, pc_at, console, console_at)
            return
        size = self.size(number)
        left, right = pc[pc_at:pc_at + size], console[console_at:console_at + size]
        if len(left) != size or len(right) != size:
            raise StorageError("the layouts do not fit the data")
        if left == right:
            return
        if self.types[number]["name"] == "DT_FLOAT":
            a, b = struct.unpack("<f", left)[0], struct.unpack("<f", right)[0]
            if abs(a - b) <= 1e-3 * max(1, abs(b)):
                self.rounding[group] += 1
                return
        self.note(group, where)


def write_list(install, work):
    storage = Storage(install)
    assets, _, files = storage.folder("Base")
    contents, complete = read_contents(storage.read(files["CoreTOC.dat"]))
    (work / "pc").mkdir(parents=True, exist_ok=True)
    (work / "console").mkdir(exist_ok=True)
    (work / "sizes.dat").write_bytes(storage.read(files["ComplexTypeDescriptorSizes.dat"]))
    lines = []
    for group, numbers in contents.items():
        if len(numbers) != complete[group]:
            print(f"group {group}: the client has {len(numbers)} of {complete[group]} definitions")
        for number in numbers if group in SERVER_GROUPS else ():
            (work / "pc" / f"{group}_{number}.bin").write_bytes(storage.read(assets[number]))
            lines.append(f"{group} {number}\n")
    (work / "list.txt").write_text("".join(lines), encoding="ascii")
    print(f"release {storage.version}: listed {len(lines)} definitions")


def report(work):
    groups, types = read_layouts((work / "layouts.tsv").read_text(encoding="utf-8").splitlines())
    comparison = Comparison(types, read_sizes((work / "sizes.dat").read_bytes()))
    totals, versions = defaultdict(Counter), Counter()
    for path in sorted((work / "pc").glob("*.bin")):
        group = int(path.stem.split("_")[0])
        data, count = path.read_bytes(), totals[group]
        count["files"] += 1
        versions[struct.unpack_from("<I", data, 4)[0] == groups[group]["pc_version"]] += 1
        other = work / "console" / path.name
        if not other.exists():
            count["absent"] += 1
            continue
        before = comparison.differences.total()
        comparison.walk(groups[group]["name"], groups[group]["type"], data[HEADER:], 0, other.read_bytes(), 0)
        count["same" if comparison.differences.total() == before else "different"] += 1
    print(f"format version matches the recovered PC number: {versions[True]} of {versions.total()}")
    print("kind: files, absent on console, no difference found, different")
    for group, count in sorted(totals.items()):
        print(f"{groups[group]['name']}: {count['files']}, {count['absent']}, {count['same']}, {count['different']}")
    print("compared in part:", ", ".join(sorted(comparison.partial)) or "none")
    print("float rounding only:", dict(comparison.rounding))
    for (group, where), count in comparison.differences.most_common(40):
        print(f"{count} {group} {where}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("step", choices=("list", "report"))
    parser.add_argument("work", type=Path, help="an ignored folder below build")
    parser.add_argument("--install", type=Path, help="the PC game folder, for the first step")
    options = parser.parse_args()
    if options.step == "list":
        if not options.install:
            parser.error("the first step needs --install")
        write_list(options.install, options.work)
    else:
        report(options.work)
