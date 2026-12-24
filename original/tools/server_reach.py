#!/usr/bin/env python3
"""List the client functions that server code can reach, and check research/game_start/allowed.inc.

  python3 tools/server_reach.py --elf ../eboot-unwrap/EBOOT.ELF          check the list
  python3 tools/server_reach.py --elf ../eboot-unwrap/EBOOT.ELF --write  write it again

Shared code asks which side it runs on, in 3FE0F4, 3FE12C or by reading the current game's
data itself. This follows each function's constants with those questions answered as on the
server, so calls on the client's side of a test are left out. It starts at the game start,
the update loops, the file threads and the 49 start-up rows.

It follows direct calls and the functions whose descriptors the code names. It does not
follow calls through objects' tables, so the traps in game_start.hpp still matter.
"""
import argparse
import csv
import hashlib
import json
import struct
from pathlib import Path

from analyze_elf import REFERENCE, ROOT, parse_elf

ALLOWED = ROOT / "research" / "game_start" / "allowed.inc"
TOC = 0xE92780
CLIENT = 0x1B000, 0x3AB000
PRELOAD = 0x313000, 0x32B000  # placed among client code, but loads the server's files too
CONTEXT = 0xF396F8            # the thread slot of the current game's data
GET_SLOT, NOT_SERVER, IS_SERVER = 0x19C68, 0x3FE0F4, 0x3FE12C

# Game start and its parts that the replacement for the client's start calls, the connection
# layer's start and update, the start of a game, the update loops and their worker, the
# world stages, and the two file threads.
ROOTS = (0x3FFA1C, 0x327950, 0x327978, 0x48D784, 0x80C920, 0x6839E0, 0x689528, 0x68864C, 0x6895D8,
         0x68D240, 0x68D628, 0x68B610, 0x80EC28, 0x803B60, 0x803C64, 0x80E8DC, 0x6CC040, 0x3275A4, 0x6166F4)
ROWS = (0xEA5F3C, 0xEA5F48), (0xEA5F4C, 0xEA6198)  # start-up tables and their lengths

# Not followed further, each with the reason that it is not entered on a server.
CLOSED = {
    0x1a7784: "no texture device on release",
    0x1aa5e0: "no index buffer handles on release", 0x1b99b4: "no vertex buffer handles on release",
    0x1a77f8: "no texture device", 0x1a782c: "no texture device", 0x1a7860: "no texture device",
    0x1b9830: "vertex buffers", 0x1aa45c: "index buffers",
    0x1b97dc: "vertex upload", 0x1aa380: "index upload",
    0x24ed98: "font display scale",
    0x18195c: "181D74 skips font upload with no renderer",
    0x18bbdc: "18DDB0 skips texture upload with no renderer",
    0x1b6b18: "replaced", 0x1b7278: "replaced",  # GPU shader objects only, see first_world.md
    0x1D9F8: "replaced", 0x211E4: "replaced", 0x40080: "stops with a network party",
    0x400D28: "stops with an error", 0x8D7FF4: "error report", 0x8D9FF0: "exit",
    0x200A8: "draws only after the client's start",
    0x23990: "1DBB8, after the client's start", 0x1CA14: "render thread, never made", 0x1A40FC: "as 23990",
    0x77DA4: "as 23990", 0x7A648: "as 23990", 0x221EEC: "as 23990", 0x93524: "as 23990",
    0x34BF90: "1DDDC, with loading parts set", 0x155D98: "as 34BF90",
    0x1CDA48: "801F1C, game parts without a network", 0x67EAB8: "replays, start flag 40",
    0x1EE410: "3E7200, walking to walking, only from client callers", 0x1EE9D8: "as 1EE410", 0x1EEA04: "as 1EE410",
    0x80C45C: "game advertising, off", 0x3F25B8: "archive decompression, replaced at start-up",
    0x8E5CB0: "first allocation, done at start-up",
}
CR = {257: lambda p, q: p & q, 449: lambda p, q: p | q, 193: lambda p, q: p ^ q, 225: lambda p, q: 1 - (p & q),
      33: lambda p, q: 1 - (p | q), 289: lambda p, q: 1 - (p ^ q), 129: lambda p, q: p & 1 - q,
      417: lambda p, q: p | 1 - q}
# Extended opcodes that write no general register, or write rA rather than rD.
NO_RESULT = {4, 6, 7, 38, 39, 54, 68, 71, 86, 103, 135, 149, 150, 151, 167, 199, 214, 215, 231, 246, 278, 359, 407,
             467, 487, 519, 535, 551, 598, 599, 662, 663, 727, 775, 807, 854, 918, 982, 983, 1014}
INTO_A = {24, 26, 27, 28, 58, 60, 124, 284, 316, 412, 444, 476, 536, 539, 792, 794, 824, 826, 827, 922, 954, 986}
UPDATES = {53, 55, 119, 181, 183, 247, 311, 439, 567, 631, 695, 759}


def signed(value, bits=32):
    return (value & (1 << bits) - 1 ^ 1 << bits - 1) - (1 << bits - 1)


def is_client(address):
    return CLIENT[0] <= address < CLIENT[1] and not PRELOAD[0] <= address < PRELOAD[1]


class Code:
    def __init__(self, data):
        if hashlib.sha256(data).hexdigest() != json.loads(REFERENCE.read_text())["sha256"]:
            raise SystemExit("Wrong reference ELF")
        self.data = data
        self.loads = [(int(p["vaddr"], 16), int(p["offset"], 16), p["filesz"])
                      for p in parse_elf(data)[1] if p["type"] == 1 and p["filesz"]]
        with open(ROOT / "analysis" / "functions.csv", newline="") as file:
            rows = list(csv.DictReader(file))
        self.sizes = {int(r["address"], 16): int(r["size"]) for r in rows}
        self.names = {int(r["address"], 16): r["name"] for r in rows}
        with open(ROOT / "analysis" / "opd.csv", newline="") as file:
            self.descriptors = {int(r["descriptor_va"], 16): int(r["code_va"], 16) for r in csv.DictReader(file)}

    def word(self, address):
        for base, offset, size in self.loads:
            if base <= address <= base + size - 4:
                return struct.unpack_from(">I", self.data, offset + address - base)[0]
        return 0

    def rows(self, table, count):
        return [self.descriptors[at] for i in range(self.word(count))
                if (at := self.word(table + 12 * i + 4)) in self.descriptors]

    def callees(self, start):
        """Functions that start calls or names, when it runs as the server.

        A register holds a known number, "context" (the current game's data) or "game" (that
        data's first pointer, whose +4 is 0 on the server), or is absent.
        """
        end, found = start + self.sizes[start], set()
        states, todo = {start: ({}, {})}, [start]
        while todo:
            address = todo.pop()
            regs, cr = map(dict, states[address])
            for after in self.step(address, start, end, regs, cr, found):
                if not start <= after < end:
                    continue
                if after not in states:
                    states[after] = dict(regs), dict(cr)
                    todo.append(after)
                    continue
                kept = [{k: v for k, v in old.items() if k in new and new[k] == v}
                        for old, new in zip(states[after], (regs, cr))]
                if any(len(k) != len(old) for k, old in zip(kept, states[after])):
                    states[after] = tuple(kept)
                    todo.append(after)
        return found

    def step(self, at, start, end, regs, cr, found):
        """Update regs and cr for one instruction. Returns the addresses that can follow."""
        x = self.word(at)
        op, d, a, b, extended = x >> 26, x >> 21 & 31, x >> 16 & 31, x >> 11 & 31, x >> 1 & 1023
        low, link, get = signed(x, 16), x & 1, regs.get

        def put(register, value):
            if value is None:
                regs.pop(register, None)
            else:
                regs[register] = value
                if value in self.descriptors:
                    found.add(self.descriptors[value])

        def plus(register, value):
            return get(register) + value & 0xFFFFFFFF if isinstance(get(register), int) else None

        def compared(field, left, right):
            cr[field] = 8 if left < right else 4 if left > right else 2

        def called(result=None):
            for register in (0, *range(3, 13)):
                regs.pop(register, None)
            for field in (0, 1, 5, 6, 7):
                cr.pop(field, None)
            put(3, result)

        if op == 18:
            target = at + signed(x & 0x3FFFFFC, 26) & 0xFFFFFFFF
            if not link and start <= target < end:
                return [target]
            found.add(target)
            if not link:
                return []
            slot = target == GET_SLOT and get(3) == CONTEXT
            called({NOT_SERVER: 0, IS_SERVER: 1}.get(target, "context" if slot else None))
        elif op == 16:
            target, taken = at + signed(x & 0xFFFC, 16) & 0xFFFFFFFF, None
            if d & 4:
                if d & 16:
                    taken = True
                elif a >> 2 in cr:
                    taken = cr[a >> 2] >> 3 - (a & 3) & 1 == d >> 3 & 1
            inside = start <= target < end and not link
            if not inside and taken is not False:
                found.add(target)
            return ([target] if inside and taken is not False else []) + ([at + 4] if taken is not True or link else [])
        elif op == 19 and extended in (16, 528):
            if link:
                called()
            elif d & 20 == 20:  # a return, or a switch, which can go to any later instruction
                return range(at + 4, end, 4) if extended == 528 else []
        elif op == 19 and extended == 0:
            cr.update({d >> 2: cr[a >> 2]} if a >> 2 in cr else {})
            if a >> 2 not in cr:
                cr.pop(d >> 2, None)
        elif op == 19 and extended != 150:
            if extended in CR and {a >> 2, b >> 2, d >> 2} <= cr.keys():
                bit = CR[extended](cr[a >> 2] >> 3 - (a & 3) & 1, cr[b >> 2] >> 3 - (b & 3) & 1)
                shift = 3 - (d & 3)
                cr[d >> 2] = cr[d >> 2] & ~(1 << shift) | bit << shift
            else:
                cr.pop(d >> 2, None)
        elif op in (10, 11):
            if isinstance(get(a), int):
                compared(d >> 2, *((get(a), x & 0xFFFF) if op == 10 else (signed(get(a)), low)))
            else:
                cr.pop(d >> 2, None)
        elif op in (12, 13, 14, 15):
            value = low << 16 if op == 15 else low
            put(d, value & 0xFFFFFFFF if op > 13 and not a else plus(a, value))
            if op == 13:
                cr.pop(0, None)
        elif 24 <= op <= 27:
            value = (x & 0xFFFF) << (16 if op & 1 else 0)
            old = get(d)
            put(a, old if not value else None if not isinstance(old, int) else old | value if op < 26 else old ^ value)
        elif op in (20, 21, 22, 23, 28, 29, 30):
            value = get(d)
            first, last, shift = x >> 6 & 31, x >> 1 & 31, b | (x & 2) << 4
            if op == 21 and isinstance(value, int) and first <= last:
                value = (value << b | value >> 32 - b) & 0xFFFFFFFF >> first & 0xFFFFFFFF << 31 - last & 0xFFFFFFFF
            elif op != 30 or shift or first | x & 32 != 32 or x >> 2 & 7:  # not a plain clear of the high half
                value = None
            put(a, value)
            if link or op in (28, 29):
                cr.pop(0, None)
        elif op == 32:
            value = {("context", 0): "game", ("game", 4): 0}.get((get(a), low))
            put(d, self.word(TOC + low) if a == 2 else value)
        elif op in (7, 8, 33, 34, 35, 40, 41, 42, 43, 58):
            put(d, None)
            if op in (33, 35, 41, 43) or op == 58 and link:
                put(a, None)
        elif op in (37, 39, 45, 49, 51, 53, 55) or op == 62 and link:
            put(a, None)
        elif op == 46:
            for register in range(d, 32):
                put(register, None)
        elif op == 31:
            self.step31(x, extended, get, put, cr, compared)
        elif op == 63 and extended in (0, 32):
            cr.pop(d >> 2, None)
        elif op == 4 and x & 1024:
            cr.pop(6, None)
        return [at + 4]

    @staticmethod
    def step31(x, extended, get, put, cr, compared):
        d, a, b = x >> 21 & 31, x >> 16 & 31, x >> 11 & 31
        if extended in (0, 32):
            left, right = get(a), get(b)
            if isinstance(left, int) and isinstance(right, int):
                compared(d >> 2, *((left, right) if extended else (signed(left), signed(right))))
            else:
                cr.pop(d >> 2, None)
            return
        if extended == 144:
            cr.clear()
        if extended in INTO_A:
            value = get(d)
            if extended == 26:
                value = 32 - value.bit_length() if isinstance(value, int) else None
            elif not (extended == 444 and d == b or extended == 986 and not b and not x & 2):
                value = None  # not a copy
            put(a, value)
        elif extended not in NO_RESULT | {144, 181, 183, 247, 439}:
            put(d, None)
        if extended in UPDATES:
            put(a, None)
        if x & 1 or extended in (150, 214):
            cr.pop(0, None)


def reach(code):
    """Every function that can be reached, each with one that leads to it."""
    # EC15F4/F8 allocator callbacks, indirect at ACD65C and its free counterpart.
    # Shader definition size (+84 at 48B3D8) and buffer loading (+38) on D8FF30.
    # Texture D90198 and Sound D93E18 also dispatch +44 through 48B5CC.
    # +38/+44 deserialize and finalize Font, SoundBank, Music, Particle,
    # Appearance and UI. +64 at 48AC1C updates dependencies after loading.
    # Resource reclamation at 48BC7C and 48BAFC uses D8F920 +8C.
    # +48 at 48A1AC releases Appearance, Sound, Texture, UI and Music.
    indirect = (0x17b3d0, 0x399a14, 0x18ddfc, 0x1939e0, 0x397e78,
                0x17ba7c, 0x17571c, 0x175750, 0x1897d4, 0x189730, 0x189338, 0x3997ec,
                0x18e2b4, 0x18dd68, 0x18e020, 0x18e1bc, 0x18e094, 0x18e158, 0x18e250,
                0x181d30, 0x181e84, 0x181e4c, 0x3991b0, 0x3990b8, 0x3992bc,
                0x397d28, 0x183904, 0x1779f0, 0x176f2c, 0x1777d4, 0x17a5a4, 0x192948)
    seen = {r: None for r in (*indirect, *ROOTS, *(f for table in ROWS for f in code.rows(*table)))}
    todo = list(seen)
    while todo:
        function = todo.pop()
        if function in CLOSED:
            continue
        for callee in code.callees(function):
            if callee in code.sizes and callee not in seen:
                seen[callee] = function
                todo.append(callee)
    return seen


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--elf", required=True, type=Path)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    code = Code(args.elf.read_bytes())
    seen = reach(code)
    functions = sorted(f for f in seen if is_client(f) and f not in CLOSED)
    lines = ["// Client functions that server code can reach. Made by tools/server_reach.py, which says how."]
    lines += [f"ALLOWED(0x{f:06x}) // {code.names[f] or 'unnamed'}" for f in functions]
    text = "\n".join(lines) + "\n"
    print(f"{len(seen)} functions reached, {len(functions)} of them in the client's range.")
    if args.write:
        ALLOWED.write_text(text, encoding="utf-8", newline="\n")
    elif ALLOWED.read_text(encoding="utf-8") != text:
        raise SystemExit("research/game_start/allowed.inc does not match")


if __name__ == "__main__":
    main()
