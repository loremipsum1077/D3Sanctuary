"""A small interpreter for PS3 PPU code: integer, floating point and common VMX.

It runs one function at a time for tests, in plain Python with no packages.
It refuses any instruction it does not know, so a result is never a guess.
Estimate instructions (fres, frsqrte, vrefp, vrsqrtefp) return the rounded
exact value, which is closer than hardware gives. Compare two bodies with it,
not a body with a recording from a console.
"""
from fractions import Fraction
import math
import struct

M32, M64, M128 = 0xFFFFFFFF, (1 << 64) - 1, (1 << 128) - 1
PAGE = 4096


class Unsupported(Exception):
    """An instruction this interpreter does not implement."""


class Fault(Exception):
    """A trap, a system call or an address outside 32 bits."""

    def __init__(self, text, address=None):
        super().__init__(text)
        self.address = address


class Memory:
    """Pages appear on first use. fill(page number) gives a page's content."""

    def __init__(self, fill=None):
        self.pages, self.fill = {}, fill or (lambda number: bytes(PAGE))
        self.written = {}  # address to the byte it held before the first store
        self.track = True

    def page(self, number):
        page = self.pages.get(number)
        if page is None:
            page = self.pages[number] = bytearray(self.fill(number))
        return page

    def read(self, address, size):
        at = address & 4095
        if not 0 <= address <= M32:
            raise Fault(f"read at {address:#x}", address)
        if at + size <= PAGE:
            return bytes(self.page(address >> 12)[at:at + size])
        first = PAGE - at
        return self.read(address, first) + self.read(address + first, size - first)

    def write(self, address, data):
        if not 0 <= address <= M32:
            raise Fault(f"write at {address:#x}", address)
        if self.track:
            for i, byte in enumerate(self.read(address, len(data))):
                self.written.setdefault(address + i, byte)
        while data:
            at = address & 4095
            part = data[:PAGE - at]
            self.page(address >> 12)[at:at + len(part)] = part
            address, data = address + len(part), data[len(part):]

    def load(self, address, size):
        at = address & 4095
        if at + size <= PAGE and 0 <= address <= M32:
            return int.from_bytes(self.page(address >> 12)[at:at + size], "big")
        return int.from_bytes(self.read(address, size), "big")

    def store(self, address, size, value):
        self.write(address, (value & (1 << 8 * size) - 1).to_bytes(size, "big"))


def s16(v):
    return (v & 0xFFFF ^ 0x8000) - 0x8000


def s32(v):
    return (v & M32 ^ 0x80000000) - 0x80000000


def s64(v):
    return (v & M64 ^ 1 << 63) - (1 << 63)


def rotl32(v, n):
    v &= M32
    return (v << n | v >> 32 - n) & M32


def rotl64(v, n):
    return (v << n | v >> 64 - n) & M64


def mask32(mb, me):
    a, b = M32 >> mb, M32 << 31 - me & M32
    return a & b if mb <= me else a | b


def mask64(mb, me):
    a, b = M64 >> mb, M64 << 63 - me & M64
    return a & b if mb <= me else a | b


def to_float(bits):
    return struct.unpack(">d", bits.to_bytes(8, "big"))[0]


def to_bits(value):
    return int.from_bytes(struct.pack(">d", value), "big")


def f32(bits):
    return struct.unpack(">f", bits.to_bytes(4, "big"))[0]


def b32(value):
    try:
        return int.from_bytes(struct.pack(">f", value), "big")
    except OverflowError:
        return 0x7F800000 if value > 0 else 0xFF800000


def widen(bits):
    """A stored single as register bits. Keeps every NaN payload, as lfs does."""
    sign, power, rest = bits >> 31 << 63, bits >> 23 & 255, bits & 0x7FFFFF
    if power == 255:
        return sign | 0x7FF << 52 | rest << 29
    if power:
        return sign | power + 896 << 52 | rest << 29
    return to_bits(f32(bits))


def narrow(bits):
    """Register bits as a stored single. Cuts extra digits off, as stfs does."""
    power = bits >> 52 & 0x7FF
    if 874 <= power <= 896:
        return bits >> 63 << 31 | (bits & (1 << 52) - 1 | 1 << 52) >> 926 - power
    if power < 874:
        return bits >> 63 << 31
    return bits >> 62 << 30 | bits >> 29 & 0x3FFFFFFF


def flush(bits):
    """VMX treats tiny (denormal) numbers as zero."""
    return bits if bits & 0x7F800000 else bits & 0x80000000


def single(value):
    return f32(b32(value))


def round_single(exact):
    """A Fraction to the nearest single, rounding once."""
    if not exact:
        return 0.0
    sign, exact = (-1, -exact) if exact < 0 else (1, exact)
    power = exact.numerator.bit_length() - exact.denominator.bit_length()
    if Fraction(2) ** power > exact:
        power -= 1
    unit = Fraction(2) ** (max(power, -126) - 23)
    try:
        return sign * single(float(round(exact / unit) * unit))
    except OverflowError:
        return sign * math.inf


def fused(a, c, b, short):
    """a * c + b with one rounding."""
    if not (math.isfinite(a) and math.isfinite(b) and math.isfinite(c)):
        try:
            return a * c + b
        except (OverflowError, ValueError):
            return math.nan
    exact = Fraction(a) * Fraction(c) + Fraction(b)
    if not exact:
        return a * c + b if a * c == -b else 0.0
    if short:
        return round_single(exact)
    try:
        return float(exact)
    except OverflowError:
        return math.inf if exact > 0 else -math.inf


def divide(a, b):
    if b:
        return a / b
    if a != a or b != b or a == 0:
        return math.nan
    return math.copysign(math.inf, math.copysign(1, a) * math.copysign(1, b))


def root(a):
    return math.sqrt(a) if a >= 0 or a == 0 else math.nan


def to_int(value, bits):
    if value != value:
        return 1 << bits - 1
    low, high = -(1 << bits - 1), (1 << bits - 1) - 1
    if value in (math.inf, -math.inf):
        value = high if value > 0 else low
    return max(low, min(high, int(value))) & (1 << bits) - 1


def words(v):
    return v >> 96, v >> 64 & M32, v >> 32 & M32, v & M32


def from_words(items):
    a, b, c, d = items
    return a << 96 | b << 64 | c << 32 | d


def lanes(v, size):
    count, mask = 128 // size, (1 << size) - 1
    return [v >> size * (count - 1 - i) & mask for i in range(count)]


def from_lanes(items, size):
    out = 0
    for item in items:
        out = out << size | item & (1 << size) - 1
    return out


def sx(v, bits):
    return v - (1 << bits) if v >> bits - 1 else v


def signed_zero(v):
    """Sort key that puts -0 below +0."""
    return v, math.copysign(1, v)


def clamp(v, bits):
    return max(-(1 << bits - 1), min((1 << bits - 1) - 1, v))


class Cpu:
    def __init__(self, memory):
        self.mem = memory
        self.vscr = 0x10000  # NJ set, sticky vector saturation initially clear
        self.r, self.f, self.v = [0] * 32, [0] * 32, [0] * 32
        self.cr, self.ca, self.lr, self.ctr = [0] * 8, 0, 0, 0
        self.pc, self.time, self.reserved = 0, 0, None
        self.cache = {}

    # -- control --------------------------------------------------------
    def run(self, start, stop, limit, low=0, high=1 << 32, outside=None, seen=None, breaks=None):
        """Run from start until stop or the step limit. Returns whether it stopped.

        Leaving low..high, or calling start again, runs outside(cpu) in place of that code.
        """
        self.pc, cache, linked = start, self.cache, False
        for _ in range(limit):
            pc = self.pc
            if pc == stop or (breaks is not None and pc in breaks):
                return True
            if outside and (not low <= pc < high or linked and pc == start):
                outside(self)
                linked = False
                continue
            step = cache.get(pc)
            if step is None:
                word = self.mem.load(pc, 4)
                step = cache[pc] = self.decode(pc, word), word & 1 and word >> 26 in (16, 18, 19)
            if seen is not None:
                seen.add(pc)
            self.pc = pc + 4
            step, linked = step
            step()
        return False

    def compare(self, field, a, b):
        self.cr[field] = 8 if a < b else 4 if a > b else 2

    def record(self, value):
        value = s64(value)
        self.cr[0] = 8 if value < 0 else 4 if value > 0 else 2

    def get_bit(self, n):
        return self.cr[n >> 2] >> 3 - (n & 3) & 1

    def set_bit(self, n, bit):
        shift = 3 - (n & 3)
        self.cr[n >> 2] = self.cr[n >> 2] & ~(1 << shift) | bit << shift

    def branch_ok(self, bo, bi):
        ok = True
        if not bo & 4:
            self.ctr = self.ctr - 1 & M64
            ok = (self.ctr != 0) != bool(bo & 2)
        return ok and (bool(bo & 16) or self.get_bit(bi) == bo >> 3 & 1)

    # -- decode ---------------------------------------------------------
    def decode(self, pc, w):
        """Turn one instruction into a function that performs it."""
        op, d, a, b = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31
        make = getattr(self, f"op{op}", None)
        step = make(pc, w, d, a, b) if make else None
        if step is None:
            raise Unsupported(f"instruction {w:08x} at {pc:#x}")
        return step

    def op7(self, pc, w, d, a, b):
        r, i = self.r, s16(w)
        def step(): r[d] = s64(r[a]) * i & M64
        return step

    def op8(self, pc, w, d, a, b):
        r, i = self.r, s16(w) & M64
        def step():
            total = (r[a] ^ M64) + i + 1
            r[d], self.ca = total & M64, total >> 64
        return step

    def op10(self, pc, w, d, a, b):
        r, i, wide, field = self.r, w & 0xFFFF, d & 1, d >> 2
        def step(): self.compare(field, r[a] if wide else r[a] & M32, i)
        return step

    def op11(self, pc, w, d, a, b):
        r, i, wide, field = self.r, s16(w), d & 1, d >> 2
        def step(): self.compare(field, s64(r[a]) if wide else s32(r[a]), i)
        return step

    def op12(self, pc, w, d, a, b):
        r, i, dot = self.r, s16(w) & M64, w >> 26 == 13
        def step():
            total = r[a] + i
            r[d], self.ca = total & M64, total >> 64
            if dot:
                self.record(r[d])
        return step
    op13 = op12

    def op14(self, pc, w, d, a, b):
        r, i = self.r, s16(w)
        if w >> 26 == 15:
            i <<= 16
        if not a:
            i &= M64
            def step(): r[d] = i
        else:
            def step(): r[d] = r[a] + i & M64
        return step
    op15 = op14

    def op16(self, pc, w, d, a, b):
        target = s16(w & 0xFFFC) + (0 if w & 2 else pc)
        def step():
            if w & 1:
                self.lr = pc + 4
            if self.branch_ok(d, a):
                self.pc = target
        return step

    def op18(self, pc, w, d, a, b):
        target = ((w & 0x3FFFFFC ^ 0x2000000) - 0x2000000) + (0 if w & 2 else pc)
        if w & 1:
            def step(): self.lr, self.pc = pc + 4, target
        else:
            def step(): self.pc = target
        return step

    def op17(self, pc, w, d, a, b):
        def step(): raise Fault(f"system call at {pc:#x}")
        return step

    def op19(self, pc, w, d, a, b):
        x = w >> 1 & 1023
        if x in (16, 528):
            def step():
                target = (self.lr if x == 16 else self.ctr) & ~3
                if self.branch_ok(d, a):
                    self.pc = target
                if w & 1:
                    self.lr = pc + 4
            return step
        if x == 0:
            def step(): self.cr[d >> 2] = self.cr[a >> 2]
            return step
        if x == 150:
            return lambda: None
        logic = {257: lambda p, q: p & q, 449: lambda p, q: p | q, 193: lambda p, q: p ^ q,
                 225: lambda p, q: 1 - (p & q), 33: lambda p, q: 1 - (p | q), 289: lambda p, q: 1 - (p ^ q),
                 129: lambda p, q: p & (1 - q), 417: lambda p, q: p | (1 - q)}.get(x)
        if logic:
            def step(): self.set_bit(d, logic(self.get_bit(a), self.get_bit(b)))
            return step

    def rotate(self, w, a, compute):
        r, dot = self.r, w & 1
        def step():
            r[a] = compute()
            if dot:
                self.record(r[a])
        return step

    def op20(self, pc, w, d, a, b):
        r, m, op = self.r, mask32(w >> 6 & 31, w >> 1 & 31), w >> 26
        wrap = m | m << 32 if (w >> 6 & 31) > (w >> 1 & 31) else m
        def turned(n):
            v = rotl32(r[d], n)
            return v | v << 32
        if op == 20:
            return self.rotate(w, a, lambda: turned(b) & wrap | r[a] & ~wrap & M64)
        if op == 21:
            return self.rotate(w, a, lambda: turned(b) & wrap)
        return self.rotate(w, a, lambda: turned(r[b] & 31) & wrap)
    op21 = op23 = op20

    def op24(self, pc, w, d, a, b):
        r, op = self.r, w >> 26
        i = (w & 0xFFFF) << (16 if op & 1 else 0)
        if op < 26:
            def step(): r[a] = r[d] | i
        elif op < 28:
            def step(): r[a] = r[d] ^ i
        else:
            def step():
                r[a] = r[d] & i
                self.record(r[a])
        return step
    op25 = op26 = op27 = op28 = op29 = op24

    def op30(self, pc, w, d, a, b):
        r, kind = self.r, w >> 2 & 7
        n, edge = b | (w & 2) << 4, w >> 6 & 31 | w & 32
        if kind == 0:
            m = mask64(edge, 63)
        elif kind == 1:
            m = mask64(0, edge)
        elif kind in (2, 3):
            m = mask64(edge, 63 - n)
        else:
            m = mask64(edge, 63) if not w & 2 else mask64(0, edge)
            return self.rotate(w, a, lambda: rotl64(r[d], r[b] & 63) & m)
        if kind == 3:
            return self.rotate(w, a, lambda: rotl64(r[d], n) & m | r[a] & ~m & M64)
        return self.rotate(w, a, lambda: rotl64(r[d], n) & m)

    LOADS = {23: 4, 55: 4, 87: 1, 119: 1, 279: 2, 311: 2, 21: 8, 53: 8}
    STORES = {151: 4, 183: 4, 215: 1, 247: 1, 407: 2, 439: 2, 149: 8, 181: 8}

    def op31(self, pc, w, d, a, b):
        r, mem, x, dot = self.r, self.mem, w >> 1 & 1023, w & 1
        base = (lambda: r[a]) if a else (lambda: 0)

        def ea():
            return base() + r[b] & M64

        # Results into rA from rS and rB.
        logic = {28: lambda: r[d] & r[b], 444: lambda: r[d] | r[b], 316: lambda: r[d] ^ r[b],
                 60: lambda: r[d] & ~r[b], 124: lambda: ~(r[d] | r[b]) & M64, 476: lambda: ~(r[d] & r[b]) & M64,
                 412: lambda: (r[d] | ~r[b]) & M64, 284: lambda: ~(r[d] ^ r[b]) & M64,
                 26: lambda: 32 - (r[d] & M32).bit_length(), 58: lambda: 64 - r[d].bit_length(),
                 954: lambda: sx(r[d] & 255, 8) & M64, 922: lambda: s16(r[d]) & M64, 986: lambda: s32(r[d]) & M64,
                 24: lambda: (r[d] & M32) << (r[b] & 63) & M32, 536: lambda: (r[d] & M32) >> (r[b] & 63),
                 27: lambda: r[d] << (r[b] & 127) & M64, 539: lambda: r[d] >> (r[b] & 127)}.get(x)
        if logic:
            return self.rotate(w, a, logic)
        if x in (792, 824, 794, 826, 827):
            short = x in (792, 824)
            fixed = {824: b, 826: b, 827: b + 32}.get(x)
            def shift():
                n = fixed if fixed is not None else r[b] & (63 if short else 127)
                v = s32(r[d]) if short else s64(r[d])
                self.ca = int(v < 0 and v & (1 << n) - 1 != 0)
                return v >> n & M64
            return self.rotate(w, a, shift)

        # Results into rD from rA and rB. The overflow forms are not used here.
        carry = {10: lambda: r[a] + r[b], 8: lambda: (r[a] ^ M64) + r[b] + 1, 138: lambda: r[a] + r[b] + self.ca,
                 136: lambda: (r[a] ^ M64) + r[b] + self.ca, 202: lambda: r[a] + self.ca,
                 200: lambda: (r[a] ^ M64) + self.ca, 234: lambda: r[a] + self.ca + M64,
                 232: lambda: (r[a] ^ M64) + self.ca + M64}.get(x)
        if carry:
            def step():
                total = carry()
                r[d], self.ca = total & M64, total >> 64
                if dot:
                    self.record(r[d])
            return step

        def quotient(p, q, bits):
            if q == 0 or p == -(1 << bits - 1) and q == -1:
                raise Fault(f"undefined division at {pc:#x}")
            n = abs(p) // abs(q)
            return (n if (p < 0) == (q < 0) else -n) & (1 << bits) - 1

        plain = {266: lambda: r[a] + r[b] & M64, 40: lambda: r[b] - r[a] & M64, 104: lambda: -r[a] & M64,
                 235: lambda: s32(r[a]) * s32(r[b]) & M64, 233: lambda: s64(r[a]) * s64(r[b]) & M64,
                 75: lambda: s32(r[a]) * s32(r[b]) >> 32 & M32, 11: lambda: (r[a] & M32) * (r[b] & M32) >> 32,
                 73: lambda: s64(r[a]) * s64(r[b]) >> 64 & M64, 9: lambda: r[a] * r[b] >> 64,
                 491: lambda: quotient(s32(r[a]), s32(r[b]), 32), 459: lambda: quotient(r[a] & M32, r[b] & M32, 33),
                 489: lambda: quotient(s64(r[a]), s64(r[b]), 64), 457: lambda: quotient(r[a], r[b], 65)}.get(x)
        if plain:
            def step():
                r[d] = plain()
                if dot:
                    self.record(r[d])
            return step

        if x in (0, 32):
            field, wide = d >> 2, d & 1
            convert = (s64 if x == 0 else int) if wide else (s32 if x == 0 else lambda v: v & M32)
            def step(): self.compare(field, convert(r[a]), convert(r[b]))
            return step
        if x in self.LOADS:
            size, update = self.LOADS[x], x & 32
            def step():
                at = ea()
                r[d] = mem.load(at, size)
                if update:
                    r[a] = at
            return step
        if x in (341, 343):
            size = 4 if x == 341 else 2
            def step(): r[d] = sx(mem.load(ea(), size), 8 * size) & M64
            return step
        if x in self.STORES:
            size, update = self.STORES[x], x & 32
            def step():
                at = ea()
                mem.store(at, size, r[d])
                if update:
                    r[a] = at
            return step
        if x in (534, 790, 662, 918):
            size = 4 if x in (534, 662) else 2
            if x in (534, 790):
                def step(): r[d] = int.from_bytes(mem.read(ea(), size), "little")
            else:
                def step(): mem.write(ea(), (r[d] & (1 << 8 * size) - 1).to_bytes(size, "little"))
            return step
        if x in (20, 84):  # lwarx, ldarx
            size = 4 if x == 20 else 8
            def step():
                self.reserved = ea()
                r[d] = mem.load(self.reserved, size)
            return step
        if x in (150, 214):  # stwcx., stdcx.
            size = 4 if x == 150 else 8
            def step():
                ok = self.reserved == ea()
                if ok:
                    mem.store(ea(), size, r[d])
                self.reserved, self.cr[0] = None, 2 if ok else 0
            return step
        f = self.f
        if x in (535, 599, 663, 727, 983):
            def step():
                at = ea()
                if x == 535:
                    f[d] = widen(mem.load(at, 4))
                elif x == 599:
                    f[d] = mem.load(at, 8)
                elif x == 663:
                    mem.store(at, 4, narrow(f[d]))
                elif x == 727:
                    mem.store(at, 8, f[d])
                else:
                    mem.store(at, 4, f[d])
            return step
        spr = a | b << 5
        if x == 339 and spr in (1, 8, 9):
            def step(): r[d] = self.lr if spr == 8 else self.ctr if spr == 9 else self.ca << 29
            return step
        if x == 467 and spr in (1, 8, 9):
            def step():
                if spr == 8:
                    self.lr = r[d]
                elif spr == 9:
                    self.ctr = r[d]
                else:
                    self.ca = r[d] >> 29 & 1
            return step
        if x == 339 and spr == 256 or x == 467 and spr == 256:  # VRSAVE
            def step():
                if x == 339:
                    r[d] = M32
            return step
        if x == 371:
            def step():
                self.time += 1
                r[d] = self.time
            return step
        if x == 19:
            field = w >> 20 & 1 and w >> 12 & 255
            def step():
                value = 0
                for n, bits in enumerate(self.cr):
                    if not field or field & 128 >> n:
                        value |= bits << 28 - 4 * n
                r[d] = value
            return step
        if x == 144:
            field = w >> 12 & 255
            def step():
                for n in range(8):
                    if field & 128 >> n:
                        self.cr[n] = r[d] >> 28 - 4 * n & 15
            return step
        if x in (4, 68):
            def step():
                p, q = (s32(r[a]), s32(r[b])) if x == 4 else (s64(r[a]), s64(r[b]))
                m = M32 if x == 4 else M64
                if (d & 16 and p < q or d & 8 and p > q or d & 4 and p == q
                        or d & 2 and p & m < q & m or d & 1 and p & m > q & m):
                    raise Fault(f"trap at {pc:#x}")
            return step
        if x in (598, 854, 278, 246, 54, 86, 982):  # sync, eieio and cache hints
            return lambda: None
        if x == 1014:
            def step(): mem.write(ea() & ~127, bytes(128))
            return step
        v = self.v
        if x in (103, 359):
            def step(): v[d] = mem.load(ea() & ~15, 16)
        elif x in (231, 487):
            def step(): mem.store(ea() & ~15, 16, v[d])
        elif x in (519, 775):  # lvlx
            def step():
                at = ea()
                v[d] = int.from_bytes(mem.read(at, 16 - at % 16).ljust(16, b"\0"), "big")
        elif x in (551, 807):  # lvrx
            def step():
                at = ea()
                v[d] = mem.load(at & ~15, at % 16) if at % 16 else 0
        elif x in (6, 38):
            def step():
                n = ea() % 16
                v[d] = from_lanes(range(n, n + 16) if x == 6 else range(16 - n, 32 - n), 8)
        elif x == 71:  # lvewx: the other words are undefined, the processor loads them all
            def step(): v[d] = mem.load(ea() & ~15, 16)
        elif x in (7, 39, 135, 167, 199):
            size = 1 << (x >> 5 & 3)
            def step():
                at = ea() & -size
                shift = 8 * (16 - size - at % 16)
                if x < 128:
                    v[d] = mem.load(at, size) << shift
                else:
                    mem.store(at, size, v[d] >> shift)
        else:
            return None
        return step

    def op32(self, pc, w, d, a, b):
        r, mem, i, op = self.r, self.mem, s16(w), w >> 26
        size, update = {0: 4, 2: 1, 4: 4, 6: 1, 8: 2, 10: 2, 12: 2}[op - 32 & ~1], op & 1
        store, signed = op in (36, 37, 38, 39, 44, 45), op in (42, 43)
        if a:
            def ea(): return r[a] + i & M64
        else:
            def ea(): return i & M64
        if store:
            def step():
                at = ea()
                mem.store(at, size, r[d])
                if update:
                    r[a] = at
        else:
            def step():
                at = ea()
                value = mem.load(at, size)
                r[d] = sx(value, 16) & M64 if signed else value
                if update:
                    r[a] = at
        return step
    op33 = op34 = op35 = op36 = op37 = op38 = op39 = op40 = op41 = op42 = op43 = op44 = op45 = op32

    def op46(self, pc, w, d, a, b):
        r, mem, i = self.r, self.mem, s16(w)
        def step():
            at = (r[a] if a else 0) + i & M64
            for n in range(d, 32):
                if w >> 26 == 46:
                    r[n] = mem.load(at, 4)
                else:
                    mem.store(at, 4, r[n])
                at += 4
        return step
    op47 = op46

    def op48(self, pc, w, d, a, b):
        r, f, mem, i, op = self.r, self.f, self.mem, s16(w), w >> 26
        kind, update = op - 48 >> 1, op & 1
        def step():
            at = (r[a] if a else 0) + i & M64
            if kind == 0:
                f[d] = widen(mem.load(at, 4))
            elif kind == 1:
                f[d] = mem.load(at, 8)
            elif kind == 2:
                mem.store(at, 4, narrow(f[d]))
            else:
                mem.store(at, 8, f[d])
            if update:
                r[a] = at
        return step
    op49 = op50 = op51 = op52 = op53 = op54 = op55 = op48

    def op58(self, pc, w, d, a, b):
        r, mem, i, kind, store = self.r, self.mem, s16(w & 0xFFFC), w & 3, w >> 26 == 62
        if kind == 3 or store and kind == 2:
            return None
        def step():
            at = (r[a] if a else 0) + i & M64
            if store:
                mem.store(at, 8, r[d])
            elif kind == 2:
                r[d] = s32(mem.load(at, 4)) & M64
            else:
                r[d] = mem.load(at, 8)
            if kind == 1:
                r[a] = at
        return step
    op62 = op58

    # -- floating point -------------------------------------------------
    def op59(self, pc, w, d, a, b):
        f, c, x, short = self.f, w >> 6 & 31, w >> 1 & 31, w >> 26 == 59
        if w & 1:
            return None
        A, B, C = (lambda n=n: to_float(f[n]) for n in (a, b, c))
        compute = {18: lambda: divide(A(), B()), 20: lambda: A() - B(), 21: lambda: A() + B(),
                   22: lambda: root(B()), 24: lambda: divide(1.0, B()), 25: lambda: A() * C(),
                   26: lambda: divide(1.0, root(B())) if B() else math.copysign(math.inf, B()),
                   28: lambda: fused(A(), C(), -B(), short), 29: lambda: fused(A(), C(), B(), short),
                   30: lambda: -fused(A(), C(), -B(), short), 31: lambda: -fused(A(), C(), B(), short)}.get(x)
        if x == 23 and not short:
            def step(): f[d] = f[c] if A() >= 0 else f[b]
            return step
        if compute is None:
            return None
        def step():
            value = compute()
            value = single(value) if short else value
            f[d] = to_bits(value) if value == value else 0x7FF8000000000000
        return step

    def op63(self, pc, w, d, a, b):
        f, x = self.f, w >> 1 & 1023
        if x == 0 or x == 32:
            def step():
                p, q = to_float(f[a]), to_float(f[b])
                self.cr[d >> 2] = 8 if p < q else 4 if p > q else 2 if p == q else 1
            return step
        if w & 1:
            return None
        if x == 583:  # mffs: the control register stays at its reset value
            def step(): f[d] = 0
            return step
        if x == 711:
            return lambda: None
        sign = 1 << 63
        compute = {72: lambda: f[b], 40: lambda: f[b] ^ sign, 264: lambda: f[b] & ~sign, 136: lambda: f[b] | sign,
                   12: lambda: to_bits(single(to_float(f[b]))),
                   14: lambda: 0xFFF80000 << 32 | to_int(self.nearest(to_float(f[b])), 32),
                   15: lambda: 0xFFF80000 << 32 | to_int(to_float(f[b]), 32),
                   814: lambda: to_int(self.nearest(to_float(f[b])), 64), 815: lambda: to_int(to_float(f[b]), 64),
                   846: lambda: to_bits(float(s64(f[b])))}.get(x)
        if compute:
            def step(): f[d] = compute()
            return step
        return self.op59(pc, w, d, a, b)

    @staticmethod
    def nearest(value):
        return round(value) if math.isfinite(value) else value

    # -- VMX ------------------------------------------------------------
    def op4(self, pc, w, d, a, b):
        v, c, x = self.v, w >> 6 & 31, w & 63
        if x >= 32:
            if x == 46:
                compute = lambda: self.each(lambda p, q, m: fused(p, m, q, True), a, b, c)
            elif x == 47:
                compute = lambda: self.each(lambda p, q, m: -fused(p, m, -q, True), a, b, c)
            elif x == 43:
                def compute():
                    pool = (v[a] << 128 | v[b]).to_bytes(32, "big")
                    return int.from_bytes(bytes(pool[n & 31] for n in v[c].to_bytes(16, "big")), "big")
            elif x == 42:
                compute = lambda: v[b] & v[c] | v[a] & ~v[c] & M128
            elif x == 44:
                compute = lambda: (v[a] << 128 | v[b]) >> 8 * (16 - (c & 15)) & M128
            elif x == 32:
                compute = lambda: from_lanes([self.saturate((sx(p, 16) * sx(q, 16) >> 15) + sx(m, 16), 16) for p, q, m in
                                              zip(lanes(v[a], 16), lanes(v[b], 16), lanes(v[c], 16))], 16)
            else:
                return None
            def step(): v[d] = compute()
            return step
        x = w & 2047
        test = {198: lambda p, q: p == q, 454: lambda p, q: p >= q, 710: lambda p, q: p > q}.get(x & 1023)
        ints = {6: (8, 0), 70: (16, 0), 134: (32, 0), 774: (8, 1), 838: (16, 1), 902: (32, 1),
                518: (8, 2), 582: (16, 2), 646: (32, 2)}.get(x & 1023)
        if test or ints:
            dot = x & 1024
            def step():
                if test:
                    size = 32
                    hits = [test(f32(flush(p)), f32(flush(q))) for p, q in zip(words(v[a]), words(v[b]))]
                else:
                    size, kind = ints
                    pairs = zip(lanes(v[a], size), lanes(v[b], size))
                    hits = [p == q if kind == 0 else sx(p, size) > sx(q, size) if kind == 1 else p > q
                            for p, q in pairs]
                v[d] = from_lanes([-1 if hit else 0 for hit in hits], size)
                if dot:
                    self.cr[6] = 8 * all(hits) | 2 * (not any(hits))
            return step
        i = sx(a, 5)
        largest = lambda p, q: math.nan if p != p or q != q else max(p, q, key=signed_zero)
        least = lambda p, q: math.nan if p != p or q != q else min(p, q, key=signed_zero)
        compute = {
            10: lambda: self.each(lambda p, q: p + q, a, b), 74: lambda: self.each(lambda p, q: p - q, a, b),
            1034: lambda: self.each(largest, a, b), 1098: lambda: self.each(least, a, b),
            266: lambda: self.each(lambda p: divide(1.0, p), b),
            330: lambda: self.each(lambda p: divide(1.0, root(p)) if p else math.copysign(math.inf, p), b),
            522: lambda: self.whole_number(round, b), 586: lambda: self.whole_number(math.trunc, b),
            650: lambda: self.whole_number(math.ceil, b), 714: lambda: self.whole_number(math.floor, b),
            1028: lambda: v[a] & v[b], 1092: lambda: v[a] & ~v[b], 1156: lambda: v[a] | v[b],
            1220: lambda: v[a] ^ v[b], 1284: lambda: ~(v[a] | v[b]) & M128,
            524: lambda: from_lanes([lanes(v[b], 8)[a & 15]] * 16, 8),
            588: lambda: from_lanes([lanes(v[b], 16)[a & 7]] * 8, 16),
            652: lambda: from_lanes([lanes(v[b], 32)[a & 3]] * 4, 32),
            780: lambda: from_lanes([i] * 16, 8), 844: lambda: from_lanes([i] * 8, 16),
            908: lambda: from_lanes([i] * 4, 32),
            12: lambda: self.merge(a, b, 8, 0), 76: lambda: self.merge(a, b, 16, 0), 140: lambda: self.merge(a, b, 32, 0),
            268: lambda: self.merge(a, b, 8, 1), 332: lambda: self.merge(a, b, 16, 1), 396: lambda: self.merge(a, b, 32, 1),
            0: lambda: self.whole(lambda p, q: p + q, a, b, 8), 64: lambda: self.whole(lambda p, q: p + q, a, b, 16),
            128: lambda: self.whole(lambda p, q: p + q, a, b, 32),
            1024: lambda: self.whole(lambda p, q: p - q, a, b, 8), 1088: lambda: self.whole(lambda p, q: p - q, a, b, 16),
            1152: lambda: self.whole(lambda p, q: p - q, a, b, 32),
            260: lambda: self.whole(lambda p, q: p << q % 8, a, b, 8), 324: lambda: self.whole(lambda p, q: p << q % 16, a, b, 16),
            388: lambda: self.whole(lambda p, q: p << q % 32, a, b, 32),
            516: lambda: self.whole(lambda p, q: p >> q % 8, a, b, 8), 580: lambda: self.whole(lambda p, q: p >> q % 16, a, b, 16),
            644: lambda: self.whole(lambda p, q: p >> q % 32, a, b, 32),
            772: lambda: self.whole(lambda p, q: sx(p, 8) >> q % 8, a, b, 8),
            836: lambda: self.whole(lambda p, q: sx(p, 16) >> q % 16, a, b, 16),
            900: lambda: self.whole(lambda p, q: sx(p, 32) >> q % 32, a, b, 32),
            832: lambda: self.whole(lambda p, q: self.saturate(sx(p, 16) + sx(q, 16), 16), a, b, 16),
            842: lambda: from_words([b32(sx(n, 32) / (1 << a)) for n in words(v[b])]),
            778: lambda: from_words([b32(n / (1 << a)) for n in words(v[b])]),
            970: lambda: from_words([self.fixed(f32(n), a, True) for n in words(v[b])]),
            906: lambda: from_words([self.fixed(f32(n), a, False) for n in words(v[b])]),
            526: lambda: from_lanes([sx(n, 8) for n in lanes(v[b], 8)[:8]], 16),
            654: lambda: from_lanes([sx(n, 8) for n in lanes(v[b], 8)[8:]], 16),
            590: lambda: from_lanes([sx(n, 16) for n in lanes(v[b], 16)[:4]], 32),
            718: lambda: from_lanes([sx(n, 16) for n in lanes(v[b], 16)[4:]], 32),
            462: lambda: from_lanes([self.saturate(sx(n, 32), 16) for n in lanes(v[a], 32) + lanes(v[b], 32)], 16),
            270: lambda: from_lanes([self.saturate(sx(n, 16), 8, False) for n in lanes(v[a], 16) + lanes(v[b], 16)], 8),
        }.get(x)
        if compute is None:
            return None
        def step(): v[d] = compute()
        return step

    def each(self, compute, *registers):
        out = []
        for items in zip(*(words(self.v[n]) for n in registers)):
            value = compute(*(f32(flush(n)) for n in items))
            out.append(flush(b32(value)) if value == value else 0x7FC00000)
        return from_words(out)

    def whole_number(self, compute, b):
        return self.each(lambda p: math.copysign(compute(p), p) if math.isfinite(p) else p, b)

    def whole(self, compute, a, b, size):
        return from_lanes([compute(p, q) for p, q in zip(lanes(self.v[a], size), lanes(self.v[b], size))], size)

    def merge(self, a, b, size, low):
        p, q, half = lanes(self.v[a], size), lanes(self.v[b], size), 64 // size
        pairs = zip(p[half:], q[half:]) if low else zip(p[:half], q[:half])
        return from_lanes([n for pair in pairs for n in pair], size)

    def saturate(self, value, bits, signed=True):
        limit = 1 << (bits - int(signed))
        low = -limit if signed else 0
        if not low <= value < limit:
            self.vscr |= 1
            return low if value < low else limit-1
        return int(value)

    def fixed(self, value, scale, signed):
        if value != value:
            return 0
        return self.saturate(value * (1 << scale), 32, signed) & M32
