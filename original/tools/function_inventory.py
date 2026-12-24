#!/usr/bin/env python3
"""List every PPU function found in the reference ELF, with its decompilation status.

Starts come from four kinds of evidence, strongest first:

  opd       a function descriptor points here
  call      a direct bl targets this address
  tail      an unconditional branch leaves its own function and lands here
  prologue  unreached code whose first instruction allocates a stack frame

Sizes come from following control flow, so literal pools and padding between
functions are left out. Import stubs are listed by library and NID.
"""
import argparse
import bisect
import csv
import hashlib
import io
import json
import struct
from pathlib import Path

from analyze_elf import REFERENCE, ROOT, find_opd, parse_elf

STATUS = ROOT / "config" / "function_status.csv"
NAMES = ROOT / "analysis" / "names.csv"
OUTPUT = ROOT / "analysis" / "functions.csv"
FIELDS = ["address", "size", "status", "evidence", "codegen", "name", "source", "name_from", "switch_file"]
STATUSES = {"O": "matching", "M": "written, not matching", "U": "not written", "L": "import stub"}
NOP, BLR, BCTR = 0x60000000, 0x4E800020, 0x4E800420


def signed(value, bits):
    return value - (1 << bits) if value >> (bits - 1) else value


def is_prologue(word):
    """stdu r1,-N(r1)"""
    return word >> 16 == 0xF821 and word & 3 == 1 and word & 0x8000


class Image:
    """Words of one code section, plus file-backed memory for tables."""

    def __init__(self, base, code, toc=0, read32=None):
        self.base, self.end, self.toc = base, base + len(code), toc
        self.words = struct.unpack(f">{len(code) // 4}I", code)
        self.read32 = read32 or (lambda va: self.word(va) if self.has(va) else None)

    def has(self, va):
        return self.base <= va < self.end and va % 4 == 0

    def word(self, va):
        return self.words[(va - self.base) >> 2]

    def branch(self, va):
        """(target, is_call, is_conditional) for b, bl, bc and bcl, else None."""
        word = self.word(va)
        op = word >> 26
        if op == 18:
            disp = signed(word & 0x03FFFFFC, 26)
        elif op == 16:
            disp = signed(word & 0xFFFC, 16)
        else:
            return None
        return (disp if word & 2 else va + disp), bool(word & 1), op == 16

    def jump_table(self, va, start):
        """Decode the GCC form: lwz rB,d(r2) ... bctr with rB-relative words."""
        base = count = None
        for back in range(va - 4, max(start, va - 64) - 4, -4):
            word = self.word(back)
            if base is None and word & 0xFC1F0000 == 0x80020000:
                base = self.read32(self.toc + signed(word & 0xFFFF, 16))
            if word >> 26 == 10 and count is None:  # cmplwi
                count = (word & 0xFFFF) + 1
        if base is None or not self.has(base):
            return None
        targets, entry, first = [], base, self.end
        while entry < first and (count is None or len(targets) < count) and self.has(entry):
            target = base + signed(self.word(entry), 32)
            if not start <= target < self.end or target % 4:
                break
            targets.append(target)
            if target > base:
                first = min(first, target)
            entry += 4
        return (base, entry, targets) if targets else None


def trace(image, start, limit):
    """Follow one function. Returns (reached addresses, end, tail targets, table count)."""
    reached, tails, tables = set(), set(), 0
    end, work = start, [start]
    while work:
        va = work.pop()
        while start <= va < limit and va not in reached:
            word = image.word(va)
            if word == 0:  # never a valid instruction
                break
            reached.add(va)
            end = max(end, va + 4)
            found = image.branch(va)
            if found and not found[1]:
                target, _, conditional = found
                inside = start <= target < limit
                # A frame is allocated once, so branching to a prologue leaves the function.
                leaves = (not inside or target != start and not conditional
                          and image.has(target) and is_prologue(image.word(target)))
                if leaves:
                    if image.has(target) and target != start:
                        tails.add(target)
                elif target not in reached:
                    work.append(target)
                if not conditional or word & 0x02800000 == 0x02800000:
                    break
            elif word == BLR:
                break
            elif word == BCTR:
                table = image.jump_table(va, start)
                if table:
                    tables += 1
                    if start <= table[0] < limit:
                        end = max(end, table[1])
                    work.extend(t for t in table[2] if t < limit)
                break
            va += 4
    return reached, end, tails, tables


def before_frame(image, va, floor):
    """GCC may schedule compares, loads or mflr ahead of stdu. Step back over them.
    Float pools can look like addi or a load, so those only count next to mflr."""
    start, linked = va, False
    for back in range(va - 4, max(floor, va - 32) - 4, -4):
        word = image.word(back)
        linked = linked or word == 0x7C0802A6  # mflr r0
        op = word >> 26
        if op not in (10, 11, 14, 31) and not 32 <= op <= 47:
            break
        if op in (10, 11, 31) or linked:
            start = back
    return start


def discover(image, seeds):
    """Grow the seed set until tail calls and unreached prologues add nothing."""
    evidence = {va: kind for va, kind in seeds.items() if image.has(va)}
    traced = {}
    while True:
        starts = sorted(evidence)
        fresh = {}
        for index, start in enumerate(starts):
            limit = starts[index + 1] if index + 1 < len(starts) else image.end
            if start not in traced or traced[start][0] != limit:
                traced[start] = (limit, *trace(image, start, limit))
            _, reached, end, tails, _ = traced[start]
            for target in tails:
                owner = starts[bisect.bisect_right(starts, target) - 1]
                # A target inside a known body is a shared block, not a new function.
                if target not in evidence and (owner not in traced or target not in traced[owner][1]):
                    fresh[target] = "tail"  # outranks a prologue found in this pass
            for va in range(end, limit, 4):
                if is_prologue(image.word(va)):
                    fresh.setdefault(before_frame(image, va, end), "prologue")
                    break
        if not fresh:
            return evidence, traced
        evidence.update(fresh)


def codegen(image, reached):
    """Which of the image's two code styles a function shows, or '' if neither.

    gcc    copies registers with mr and reaches data through r2
    other  copies registers with ori rA,rS,0
    """
    mr = ori = toc = 0
    for va in reached:
        word = image.word(va)
        op, source, base = word >> 26, (word >> 21) & 31, (word >> 16) & 31
        if source != base:
            ori += word & 0xFC00FFFF == 0x60000000
            mr += word & 0xFC0007FF == 0x7C000378 and (word >> 11) & 31 == source
        toc += base == 2 and (32 <= op <= 55 or op in (14, 15, 58, 62))
    if ori > mr + toc:
        return "other"
    return "gcc" if mr + toc else ""


def imports(data, programs, read32):
    """Import stubs from the process PRX parameters (segment type 0x60000002)."""
    param = next(p for p in programs if p["type"] == 0x60000002)
    offset = int(param["offset"], 16)
    size, magic = struct.unpack_from(">II", data, offset)
    if magic != 0x1B434CEC or size < 32:
        raise ValueError("Unexpected PRX parameter header")
    start, end = struct.unpack_from(">II", data, offset + 24)
    rows = []
    while start < end:
        head = read32(start)
        length = head >> 24
        functions = read32(start + 4) & 0xFFFF
        name_va, nids, stubs = (read32(start + n) for n in (16, 20, 24))
        if length < 28:
            raise ValueError(f"Unexpected import record at {start:#x}")
        name = b""
        while not name.endswith(b"\0"):
            name += struct.pack(">I", read32(name_va + len(name)))
            if b"\0" in name:
                name = name[:name.index(b"\0") + 1]
        for index in range(functions):
            rows.append((read32(stubs + 4 * index), name[:-1].decode("ascii"),
                         read32(nids + 4 * index)))
        start += length
    return rows


def load_status(path):
    rows = {}
    if not path.is_file():          # Town Portal's copy has none, and needs none
        return rows
    with path.open(newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            address = int(row["address"], 16)
            if address in rows:
                raise ValueError(f"Duplicate status for {address:#x}")
            if row["status"] not in ("O", "M", "U") or not row["name"]:
                raise ValueError(f"Bad status row for {address:#x}")
            if row["status"] != "U" and not (ROOT / row["source"]).is_file():
                raise ValueError(f"Missing source for {address:#x}")
            rows[address] = row
    return rows


def load_names(path):
    """Suggested names from tools/name_functions.py, if it has run."""
    if not path.is_file():
        return {}
    with path.open(newline="", encoding="utf-8") as stream:
        return {int(row["address"], 16): row for row in csv.DictReader(stream)}


def inventory(data, status, names=None):
    entry, programs, sections = parse_elf(data)
    loads = [(int(p["vaddr"], 16), int(p["offset"], 16), p["filesz"])
             for p in programs if p["type"] == 1 and p["filesz"]]

    def read32(va):
        for base, offset, size in loads:
            if base <= va and va + 4 <= base + size:
                return struct.unpack_from(">I", data, offset + va - base)[0]
        return None

    _, descriptors = find_opd(data, programs, sections)
    opd = {int(row["code_va"], 16) for row in descriptors}
    tocs = {int(row["toc_va"], 16) for row in descriptors}
    if len(tocs) != 1:
        raise ValueError("Expected one TOC")
    text = max((s for s in sections if s["type"] == 1 and s["flags"] & 4), key=lambda s: s["size"])
    base, offset = int(text["vaddr"], 16), int(text["offset"], 16)
    image = Image(base, data[offset:offset + text["size"]], tocs.pop(), read32)

    seeds = {}
    for va in range(image.base, image.end, 4):
        if image.word(va) >> 26 == 18:
            target, call, _ = image.branch(va)
            if call and image.has(target):
                seeds[target] = "call"
    seeds.update(dict.fromkeys(opd, "opd"))
    evidence, traced = discover(image, seeds)

    unknown = set(status) - set(evidence)
    if unknown:
        raise ValueError("Status rows are not function starts: " + ", ".join(map(hex, sorted(unknown))))
    rows = []
    for start in sorted(evidence):
        _, reached, end, _, _ = traced[start]
        known, guess = status.get(start, {}), (names or {}).get(start, {})
        rows.append(dict(address=f"0x{start:08X}", size=end - start,
                         status=known.get("status", "U"), evidence=evidence[start],
                         codegen=codegen(image, reached),
                         name=known.get("name") or guess.get("name", ""), source=known.get("source", ""),
                         name_from="reviewed" if known else guess.get("evidence", ""),
                         switch_file=guess.get("switch_file", "")))
    for stub, library, nid in sorted(imports(data, programs, read32)):
        # Eight-instruction stubs. The import table holds each stub's address.
        rows.append(dict(address=f"0x{stub:08X}", size=32, status="L", evidence="import",
                         codegen="", name=f"{library}:0x{nid:08X}", source="", name_from="", switch_file=""))
    return rows, image, traced


def render(rows):
    stream = io.StringIO()
    writer = csv.DictWriter(stream, fieldnames=FIELDS, lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
    return stream.getvalue()


def summary(rows):
    lines = []
    for key, label in STATUSES.items():
        chosen = [r for r in rows if r["status"] == key]
        lines.append(f"{key} {label}: {len(chosen):,} functions, {sum(int(r['size']) for r in chosen):,} bytes")
    named = [r for r in rows if r["name"] and r["status"] != "L"]
    lines.append(f"Named: {len(named):,} functions, {sum(int(r['size']) for r in named):,} bytes")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--elf", type=Path, help="local decrypted EBOOT.ELF")
    parser.add_argument("--check", action="store_true", help="fail if the tracked list is out of date")
    parser.add_argument("--progress", action="store_true", help="summarise the tracked list, no ELF needed")
    args = parser.parse_args()
    if args.progress:
        with OUTPUT.open(newline="", encoding="utf-8") as stream:
            print(summary(list(csv.DictReader(stream))))
        return
    if not args.elf:
        parser.error("--elf is required unless --progress is given")
    data = args.elf.read_bytes()
    if hashlib.sha256(data).hexdigest() != json.loads(REFERENCE.read_text(encoding="utf-8"))["sha256"]:
        raise SystemExit("Input ELF does not match config/reference.json")
    rows, _, _ = inventory(data, load_status(STATUS), load_names(NAMES))
    text = render(rows)
    if args.check:
        if not OUTPUT.is_file() or OUTPUT.read_text(encoding="utf-8") != text:
            raise SystemExit("analysis/functions.csv is out of date")
        print("analysis/functions.csv is up to date")
    else:
        OUTPUT.write_text(text, encoding="utf-8", newline="\n")
    print(summary(rows))


if __name__ == "__main__":
    main()
