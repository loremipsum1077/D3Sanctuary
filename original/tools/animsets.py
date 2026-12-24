#!/usr/bin/env python3
"""Make the animation sets missing from the PS3 archives out of the PC game's.

    python tools/animsets.py CPKS_FOLDER PC_MPQS_FOLDER [OUTPUT]

OUTPUT is a folder for Act1.cpk to Act4.cpk, or one .cpk file. Each act's file
holds every missing set, because the game closes the last act's file when it
opens the next one.

Without an output it only compares: every set that both games have is converted
and checked against the real PS3 file. Reads the game files only.
The output is made from game files, so never commit or share it.
"""
import collections
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "research" / "pc_v1"))
import cpk
import mpq
from asset_names import DELETED, apply_patch

ANIM, ANIMSET = 6, 8
PATCH = 0x100000
ACTS = ["Act1.cpk", "Act2.cpk", "Act3.cpk", "Act4.cpk"]
NONE = 0xFFFFFFFF
CONSOLE = "_con"


def convert(data, number=None, animations=None):
    """Swap the byte order and leave out empty entries, as the PS3 files do.

    A set is a header, 20 (offset, size, 0, 0) rows from 0x20, then 20 tables of
    a count and that many (type, tag, animation). Offsets start at byte 16. The
    PS3 header also has a hash of the source file at 0x0C, which is left 0.

    number is the set's own id on PS3. animations maps the PC's animation ids to
    the PS3's; an entry that it maps to nothing is left out too.
    """
    if len(data) % 4 or data[:4] != b"\xef\xbe\xad\xde":
        raise ValueError("not an animation set")
    words = struct.unpack(f"<{len(data) // 4}I", data)
    out = list(words[:0x160 // 4])
    out[1], out[2] = 0x15, 1
    if number is not None:
        out[4] = number
    for row in range(8, 0x160 // 4, 4):
        start = (words[row] + 16) // 4
        count = words[start]
        if words[row + 1] != 4 + 12 * count:
            raise ValueError("unexpected table size")
        table = [words[i:i + 3] for i in range(start + 1, start + 1 + 3 * count, 3)]
        if animations is not None:
            table = [(kind, tag, animations.get(anim, NONE)) for kind, tag, anim in table]
        table = [entry for entry in table if entry[2] != NONE]
        out[row], out[row + 1] = 4 * len(out) - 16, 4 + 12 * len(table)
        out.append(len(table))
        for entry in table:
            out += entry
    return struct.pack(f">{len(out)}I", *out)


def pc_files(folder):
    """The PC game's file list and animation sets, with all updates applied: {lower-case name: data}."""
    updates = sorted(folder.glob("base/d3-update-base-*.MPQ"),
                     key=lambda p: int(p.stem.rsplit("-", 1)[1]))
    files = {}
    for path in [folder / "CoreData.mpq"] + updates:
        archive = mpq.MPQ(str(path))
        names = {name.lower(): name for name in archive.read("(listfile)").decode("latin1").splitlines()}
        for key, name in ({"coretoc.dat": "CoreTOC.dat"} | names).items():
            if key != "coretoc.dat" and not key.startswith("animset\\"):
                continue
            entry = archive.entry(name)
            if not entry:
                continue
            if entry[3] & DELETED:
                files.pop(key, None)
                continue
            data = archive.read(name)
            if entry[3] & PATCH:
                files[key] = apply_patch(files[key], data)
            elif data:
                files[key] = data
    return files


def pc_toc(data):
    """The PC's CoreTOC.dat -> [(group, id, name)]. As cpk.read_toc(), with the other byte order."""
    count, = struct.unpack_from("<I", data)
    if len(data) != 4 + 136 * count:
        raise ValueError("unexpected CoreTOC.dat layout")
    return [(group, number, name.split(b"\0")[0].decode("latin1"))
            for group, number, name in struct.iter_unpack("<II128s", data[4:])]


def match_animations(pc_rows, ps3_rows):
    """{PC animation id: PS3 id}. Ids that both games have are kept, the rest go by name.

    The console's own version of an animation has _con after the name."""
    ids = {number for group, number, _ in ps3_rows if group == ANIM}
    names = {name.lower(): number for group, number, name in ps3_rows if group == ANIM}
    found = {}
    for group, number, name in pc_rows:
        if group == ANIM:
            match = names.get(name.lower(), names.get(name.lower() + CONSOLE))
            if match is not None:
                found[number] = match
    return found | {number: number for number in ids}


def animations_in(data):
    """The animation ids that a converted set names."""
    found = set()
    for row in range(0x20, 0x160, 16):
        start = struct.unpack_from(">I", data, row)[0] + 16
        count, = struct.unpack_from(">I", data, start)
        found.update(struct.unpack_from(">I", data, start + 12 + 12 * i)[0] for i in range(count))
    return found


def main():
    folder, mpqs = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    output = pathlib.Path(sys.argv[3]) if len(sys.argv) > 3 else None
    rows, ps3 = [], {}
    for path in sorted(folder.glob("*.cpk")):
        if path.name in ACTS:       # made by this tool: no disc has them
            continue
        with cpk.CPK(str(path)) as archive:
            for i, name in enumerate(archive.names):
                if name.lower().startswith("animset\\"):
                    ps3.setdefault(name.lower(), (archive.get(i), path.name, name))
                elif name.lower().endswith("coretoc.dat"):
                    rows = cpk.read_toc(archive.get(i))
    print("PS3 sets by archive:", dict(collections.Counter(a for _, a, _ in ps3.values())))
    print("example names:", [n for _, _, n in list(ps3.values())[:3]])
    pc = pc_files(mpqs)
    animations = match_animations(pc_toc(pc.pop("coretoc.dat")), rows)
    numbers = {name.lower(): number for group, number, name in rows if group == ANIMSET}
    print(f"{len(pc)} PC sets")

    def make(key):
        return convert(pc[key], numbers.get(key[8:-4]), animations)

    results, shown = collections.Counter(), 0
    for key in sorted(set(ps3) & set(pc)):
        real = ps3[key][0]
        try:
            made = make(key)
        except ValueError as error:
            results[str(error)] += 1
            continue
        real = real[:12] + bytes(4) + real[16:]  # the source file's hash
        a = struct.unpack(f">{len(real) // 4}I", real[:len(real) // 4 * 4])
        b = struct.unpack(f">{len(made) // 4}I", made)
        where = tuple(4 * i for i in range(min(len(a), len(b))) if a[i] != b[i])
        kind = "identical" if real == made else "other size" if len(real) != len(made) else \
            f"differs only at {where}" if len(where) < 4 else "differs in many places"
        results[kind] += 1
        if kind != "identical" and shown < 4:
            shown += 1
            print(f"{key}: PS3 {len(real)} bytes, made {len(made)} bytes, differs at {where[:12]}")
            for label, values in (("PS3 ", a), ("made", b)):
                print("  ", label, " ".join(f"{v:X}" for v in values[:44]))
    print("sets in both games:", dict(results))

    missing = [n for g, _, n in rows if g == ANIMSET and f"animset\\{n}.ans".lower() not in ps3]
    ready = [n for n in missing if f"animset\\{n}.ans".lower() in pc]
    print(f"{len(missing)} missing on PS3, {len(ready)} of them in the PC game")
    print("not in the PC game:", sorted(set(missing) - set(ready))[:40])
    if output:
        files = {}
        for name in ready:
            files[f"AnimSet\\{name}.ans"] = made = make(f"animset\\{name}.ans".lower())
            plain = animations_in(convert(pc[f"animset\\{name}.ans".lower()]))
            if plain - animations_in(made):
                gone = sum(animations.get(old) is None for old in plain)
                print(f"{name}: {len(plain - animations_in(made)) - gone} animations have another id on PS3, "
                      f"{gone} left out")
        data = cpk.build(files)
        if output.suffix.lower() == ".cpk":
            outputs = [output]
        else:
            output.mkdir(parents=True, exist_ok=True)
            outputs = [output / name for name in ACTS]
        for path in outputs:
            path.write_bytes(data)
            with cpk.CPK(str(path)) as made:
                assert all(made.find(name) == data for name, data in files.items())
            print(f"wrote {len(files)} sets to {path}")


if __name__ == "__main__":
    main()
