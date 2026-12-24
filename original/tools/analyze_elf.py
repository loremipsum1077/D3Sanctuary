#!/usr/bin/env python3
"""Inventory the reference PS3 ELF without copying it into the repository."""

import argparse
import csv
import hashlib
import json
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REFERENCE = ROOT / "config" / "reference.json"


def hexaddr(value):
    return f"0x{value:08X}"


def parse_elf(data):
    if len(data) < 64 or data[:6] != b"\x7fELF\x02\x02":
        raise ValueError("Expected a big-endian ELF64 file")

    header = struct.unpack_from(">HHIQQQIHHHHHH", data, 16)
    machine, entry, phoff, shoff = header[1], header[3], header[4], header[5]
    phentsize, phnum, shentsize, shnum = header[8], header[9], header[10], header[11]
    if machine != 21:
        raise ValueError(f"Expected PowerPC64 machine 21, got {machine}")
    if phentsize < 56 or shentsize < 64:
        raise ValueError("Invalid ELF header entry size")
    if phoff + phentsize * phnum > len(data) or shoff + shentsize * shnum > len(data):
        raise ValueError("ELF header table extends beyond file")

    programs = []
    for index in range(phnum):
        fields = struct.unpack_from(">IIQQQQQQ", data, phoff + index * phentsize)
        kind, flags, offset, vaddr, _, filesz, memsz, align = fields
        programs.append(dict(index=index, type=kind, flags=flags, offset=hexaddr(offset),
                             vaddr=hexaddr(vaddr), filesz=filesz, memsz=memsz,
                             align=align))

    sections = []
    for index in range(shnum):
        fields = struct.unpack_from(">IIQQQQIIQQ", data, shoff + index * shentsize)
        name_offset, kind, flags, vaddr, offset, size, link, info, align, entsize = fields
        if kind != 8 and offset + size > len(data):
            raise ValueError(f"Section {index} extends beyond file")
        sections.append(dict(index=index, name_offset=name_offset, type=kind,
                             flags=flags, vaddr=hexaddr(vaddr), offset=hexaddr(offset),
                             size=size, link=link, info=info, align=align,
                             entsize=entsize))

    return entry, programs, sections


def in_range(value, ranges):
    return any(start <= value < end for start, end in ranges)


def find_opd(data, programs, sections):
    executable = [(int(p["vaddr"], 16), int(p["vaddr"], 16) + p["filesz"])
                  for p in programs if p["type"] == 1 and p["flags"] & 1]
    writable = [(int(p["vaddr"], 16), int(p["vaddr"], 16) + p["memsz"])
                for p in programs if p["type"] == 1 and p["flags"] & 2]
    candidates = []
    for section in sections:
        if section["type"] != 1 or section["size"] < 128 or section["size"] % 8:
            continue
        offset = int(section["offset"], 16)
        pairs = [struct.unpack_from(">II", data, offset + i)
                 for i in range(0, section["size"], 8)]
        valid = sum(in_range(code, executable) and in_range(toc, writable)
                    for code, toc in pairs)
        if valid >= 16 and valid / len(pairs) >= 0.8:
            candidates.append((valid, section, pairs))
    if not candidates:
        raise ValueError("No plausible 8-byte PPU function descriptor section found")
    _, section, pairs = max(candidates, key=lambda item: item[0])
    rows = []
    base = int(section["vaddr"], 16)
    for index, (code, toc) in enumerate(pairs):
        if in_range(code, executable) and in_range(toc, writable):
            rows.append(dict(descriptor_va=hexaddr(base + index * 8),
                             code_va=hexaddr(code), toc_va=hexaddr(toc)))
    return section, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", type=Path, required=True, help="local decrypted EBOOT.ELF")
    parser.add_argument("--out", type=Path, default=ROOT / "analysis")
    args = parser.parse_args()

    data = args.elf.read_bytes()
    reference = json.loads(REFERENCE.read_text(encoding="utf-8"))
    digest = hashlib.sha256(data).hexdigest()
    if digest != reference["sha256"] or len(data) != reference["size"]:
        raise SystemExit("Input ELF does not match config/reference.json")

    entry, programs, sections = parse_elf(data)
    opd, rows = find_opd(data, programs, sections)
    result = dict(sha256=digest, size=len(data), architecture="PowerPC64 big endian",
                  entry=hexaddr(entry), program_headers=programs, sections=sections,
                  opd_candidate=dict(section=opd["index"], vaddr=opd["vaddr"],
                                     size=opd["size"], descriptors=len(rows),
                                     unique_code_addresses=len({r["code_va"] for r in rows})))
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "elf.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    with (args.out / "opd.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=["descriptor_va", "code_va", "toc_va"])
        writer.writeheader()
        writer.writerows(rows)
    print(f"Wrote {len(rows)} candidate descriptors from section {opd['index']} to {args.out}")


if __name__ == "__main__":
    main()
