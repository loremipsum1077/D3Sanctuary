"""List the asset ids and the GameBalance row names of both games, for ids.py.

    asset_names.py CPK_FOLDER MPQ_FOLDER OUTPUT.json

CPK_FOLDER is the PS3 game's USRDIR/CPKs, MPQ_FOLDER the PC game's Data_D3/PC/MPQs.
The output is made from game files: keep it out of the repository.
{"ps3": {"sno": {group: {id: name}}, "gbid": {table: [row name, ...]}}, "pc": {the same}}
"""
import hashlib
import json
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import cpk  # noqa: E402
from mpq import MPQ  # noqa: E402

GAME_BALANCE = 20
DELETED = 0x2000000
# PC GameBalance tables with a name in each row: table type -> row size. Names start 4 bytes
# into a row, except in type 36, and rows start at 0x3D8.
ROWS = {1: 320, 2: 1528, 4: 836, 7: 880, 8: 664, 11: 264, 16: 272, 18: 792, 19: 392, 21: 1416,
        23: 696, 32: 332, 33: 464, 36: 1328}
FIRST_ROW, NAME = 0x3D8, re.compile(rb"[\x20-\x7e]+")


def unpack_zeros(data, size):
    """Blizzard's run-length code for patches: runs of zeros and literal bytes."""
    out, at = bytearray(), 4
    while at < len(data) and len(out) < size:
        code, at = data[at], at + 1
        if code & 0x80:
            count = (code & 0x7F) + 1
            out += data[at:at + count]
            at += count
        else:
            out += bytes(code + 1)
    return bytes(out[:size]).ljust(size, b"\0")


def apply_patch(old, patch):
    """Apply one PTCH file (whole copy or BSDIFF40) and check both MD5 sums."""
    before, = struct.unpack_from("<I", patch, 8)
    size, kind = struct.unpack_from("<I4s", patch, 60)
    data = patch[68:56 + size]
    if kind == b"COPY":
        new = data
    else:
        if kind != b"BSD0" or len(old) != before or hashlib.md5(old).digest() != patch[24:40]:
            raise ValueError("the patch does not fit the file")
        if data[:8] != b"BSDIFF40":
            data = unpack_zeros(data, struct.unpack_from("<I", data)[0])
        control, diff, _ = struct.unpack_from("<QQQ", data, 8)
        steps, new, at = struct.iter_unpack("<III", data[32:32 + control]), bytearray(), 0
        diff_at, extra_at = 32 + control, 32 + control + diff
        for add, copy, seek in steps:
            part = old[at:at + add].ljust(add, b"\0")
            new += bytes((a + b) & 255 for a, b in zip(data[diff_at:diff_at + add], part))
            new += data[extra_at:extra_at + copy]
            diff_at, extra_at = diff_at + add, extra_at + copy
            at += add - (seek & 0x7FFFFFFF) if seek & 0x80000000 else add + seek
        new = bytes(new)
    if hashlib.md5(new).digest() != patch[40:56]:
        raise ValueError("the patched file has a wrong MD5")
    return new


class PcFiles:
    def __init__(self, folder):
        updates = sorted(folder.glob("Cache/base/patch-base-*.mpq"), key=lambda p: int(p.stem.rsplit("-", 1)[1]))
        self.archives = [MPQ(str(p)) for p in [folder / "CoreData.mpq", *updates]]

    def read(self, name):
        data = None
        for archive in self.archives:
            entry = archive.entry(name)
            if entry is None:
                continue
            if entry[3] & DELETED:
                data = None
                continue
            new = archive.read(name)
            data = apply_patch(data, new) if new[:4] == b"PTCH" else new
        return data

    def folders(self):
        out = defaultdict(set)
        for archive in self.archives:
            try:
                lines = (archive.read("(listfile)") or b"").decode("latin1").splitlines()
            except (ValueError, struct.error):      # some updates have an empty list
                continue
            for line in lines:
                folder, _, name = line.partition("\\")
                out[folder].add(name.lower().rsplit(".", 1)[0])
        return out


def pc_rows(data):
    kind, = struct.unpack_from("<I", data, 0x1C)
    out = []
    if kind in ROWS:
        for at in range(FIRST_ROW + (0 if kind == 36 else 4), len(data) - 255, ROWS[kind]):
            name = data[at:at + 256].split(b"\0")[0]
            if not NAME.fullmatch(name):
                break
            out.append(name.decode())
    return out


def ps3_rows(data):
    """The PS3 rows point at their names: offset + 16, always after all rows."""
    found = {}
    for (word,) in struct.iter_unpack(">I", data[0x3E8:len(data) & ~3]):
        at = word + 16
        if 0x3E8 < at < len(data) and data[at - 1] == 0 and at not in found:
            name = data[at:at + 256].split(b"\0")[0]
            if len(name) > 2 and NAME.fullmatch(name) and re.search(rb"[A-Za-z]{2}", name):
                found[at] = name.decode()
    return [found[at] for at in sorted(found)]


def group_names(rows, folders):
    """Folder names say what the group numbers are."""
    groups, names, most = defaultdict(set), {}, {}
    for group, _, name in rows:
        groups[group].add(name.lower())
    for folder, files in folders.items():
        best = max(groups, key=lambda g: len(groups[g] & files))
        common = len(groups[best] & files)
        if common > max(0.5 * len(files), most.get(best, 0)):
            names[best], most[best] = folder, common
    return names


def by_group(rows, names):
    out = defaultdict(dict)
    for group, sno, name in rows:
        out[names.get(group, f"group {group}")][str(sno)] = name
    return out


def main():
    cpks, mpqs, output = map(Path, sys.argv[1:4])
    pc = PcFiles(mpqs)
    toc = pc.read("CoreTOC.dat")
    count, = struct.unpack_from("<I", toc)
    if len(toc) != 4 + 136 * count:
        raise ValueError("unexpected CoreTOC.dat layout")
    pc_toc = [(g, s, n.split(b"\0")[0].decode("latin1")) for g, s, n in struct.iter_unpack("<II128s", toc[4:])]
    folders = pc.folders()
    pc_tables = {n: pc_rows(pc.read(f"GameBalance\\{n}.gam") or bytes(64)) for g, _, n in pc_toc if g == GAME_BALANCE}

    ps3_toc, ps3_tables, spelling = None, {}, {f.lower(): f for f in folders}
    for path in (cpks / "CacheCommon.cpk", cpks / "Common.cpk"):
        archive = cpk.CPK(str(path))
        for name in archive.names:
            folder, _, file = name.replace("/", "\\").partition("\\")
            folders[spelling.setdefault(folder.lower(), folder)].add(file.lower().rsplit(".", 1)[0])
            if name.lower().endswith("coretoc.dat"):
                ps3_toc = cpk.read_toc(archive.find(name))
            elif name.lower().endswith(".gam"):
                table = re.split(r"[\\/]", name)[-1][:-4]      # 1xx_AffixList is the PC's AffixList
                ps3_tables[re.sub("^1xx_", "", table, flags=re.I)] = ps3_rows(archive.find(name))
    names = group_names(pc_toc + ps3_toc, folders)
    result = {"ps3": {"sno": by_group(ps3_toc, names), "gbid": {k: v for k, v in ps3_tables.items() if v}},
              "pc": {"sno": by_group(pc_toc, names), "gbid": {k: v for k, v in pc_tables.items() if v}}}
    output.write_text(json.dumps(result), encoding="utf-8")
    for side, part in result.items():
        print(side, {k: len(v) for k, v in part["sno"].items()}, {k: len(v) for k, v in part["gbid"].items()})


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main()
