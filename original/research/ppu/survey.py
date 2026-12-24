"""Local-only direct PPU closure. Run from the repository root."""
import csv
import hashlib
import json
import re
import struct
import sys
from collections import Counter, deque
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import function_inventory as inv

OUT = ROOT / "build" / "ppu"
ROOTS = (0x7FDE24, 0x80E8DC)


def load(path):
    data = Path(path).read_bytes()
    pin = json.loads((ROOT / "config/reference.json").read_text())
    if hashlib.sha256(data).hexdigest() != pin["sha256"]:
        raise ValueError("ELF hash mismatch")
    _, programs, sections = inv.parse_elf(data)
    # Both file-backed loads in this pinned build have the same VA bias.
    def read32(va):
        if 0x10000 <= va <= len(data) + 0x10000 - 4:
            return struct.unpack_from(">I", data, va - 0x10000)[0]

    text = max((s for s in sections if s["flags"] & 4 and s["type"] == 1),
               key=lambda s: s["size"])
    offset = int(text["offset"], 16)
    image = inv.Image(int(text["vaddr"], 16), data[offset:0xC9E904 - 0x10000],
                      0xE92780, read32)
    with inv.OUTPUT.open(encoding="utf8") as f:
        rows = {int(r["address"], 16): r for r in csv.DictReader(f)}
    # Adjacent executable shutdown section, absent from the main inventory.
    rows[0xC9E8E0] = dict(name="", size=36, status="U")
    for va, lib, nid in inv.imports(data, programs, read32):
        if rows[va]["name"] != f"{lib}:0x{nid:08X}":
            raise ValueError(f"import mismatch at {va:x}")
    OUT.mkdir(parents=True, exist_ok=True)
    # Embedded ELF32, big endian, e_machine = EM_SPU.
    starts = [m.start() for m in re.finditer(b"\x7fELF\x01\x02", data)
              if data[m.start()+18:m.start()+20] == b"\x00\x17"]
    audio = sum(b"SPUNAME\0fmod" in data[i:j]
                for i, j in zip(starts, starts[1:] + [len(data)]))
    print(len(starts), "SPU headers,", audio, "with FMOD tag before next header")
    for desc, entry in zip((0xE85188, 0xE851F0), ROOTS):
        if (read32(desc), read32(desc + 4)) != (entry, image.toc):
            raise ValueError(f"descriptor mismatch at {desc:x}")
    return image, rows


def edges(image, start, size):
    reached, _, tails, _ = inv.trace(image, start, start + size)
    for pc in sorted(reached):
        w = image.word(pc)
        branch = image.branch(pc)
        if branch:
            target, link, _ = branch
            if link or target in tails or not start <= target < start + size:
                yield pc, "call" if link else "tail", target
        elif w >> 26 == 17:
            # Nearest li r11 in a short window, manually checked for these two roots.
            prev = next((image.word(i) for i in range(pc-4, max(start-4, pc-48), -4)
                         if image.word(i) >> 16 == 0x3960), 0)
            number = str(inv.signed(prev & 65535, 16)) if prev >> 16 == 0x3960 else "?"
            yield pc, "sc", number
        elif w >> 26 == 19:
            xo = (w >> 1) & 1023
            if xo == 528:
                table = w == inv.BCTR and image.jump_table(pc, start)
                yield pc, ("table" if table else "ctr-call" if w & 1 else "ctr-jump"), "?"
            elif xo == 16 and w & 1:
                yield pc, "lr-call", "?"
        elif w >> 26 == 4:
            yield pc, "vmx4", ""
        elif w >> 26 == 31 and (w >> 1 & 1023) in (
                6, 7, 38, 39, 71, 103, 135, 167, 199, 231, 359, 487, 519, 551,
                647, 679, 775, 807, 903, 935):
            yield pc, "vector-memory", ""


def survey(image, rows, root):
    queue, seen, counts = deque([root]), set(), Counter()
    with (OUT / f"{root:x}.csv").open("w", newline="", encoding="utf8") as f:
        write = csv.writer(f).writerow
        write(["entry", "suggestion", "site", "kind", "target"])
        while queue:
            va = queue.popleft()
            if va in seen:
                continue
            seen.add(va)
            row = rows.get(va)
            kind = "unknown" if not row else "import" if row["status"] == "L" else "function"
            counts[kind] += 1
            write([f"{va:08X}", row["name"] if row else "", "", kind, ""])
            if kind != "function":
                continue
            for pc, kind, target in edges(image, va, int(row["size"])):
                if isinstance(target, int):
                    queue.append(target)
                    target = f"{target:08X}"
                counts[kind] += 1
                write([f"{va:08X}", "", f"{pc:08X}", kind, target])
    print(hex(root), counts)


def spurs(image, rows):
    stubs = {a for a, r in rows.items() if r["name"].startswith("cellSpurs:")}
    sites = 0
    with (OUT / "spurs.csv").open("w", newline="") as f:
        write = csv.writer(f).writerow
        write(["candidate_site", "stub", "import"])
        for pc in range(image.base, image.end, 4):
            if image.word(pc) >> 26 in (16, 18):
                target = image.branch(pc)[0]
                if target in stubs:
                    write([f"{pc:08X}", f"{target:08X}", rows[target]["name"]])
                    sites += 1
    print(len(stubs), "SPURS imports,", sites, "candidate direct branches in image")


if __name__ == "__main__":
    image, rows = load(sys.argv[1])
    spurs(image, rows)
    for root in ROOTS + (0x1DBEA8, 0x1DDAB0):
        survey(image, rows, root)
