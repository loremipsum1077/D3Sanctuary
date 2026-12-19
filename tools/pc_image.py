"""Read what a Windows program sets up before its main function, without running it.

The program is only read as a file. A small interpreter follows the few simple
instructions that the compiler writes for static objects, and keeps everything
they store in a private copy of the data. Nothing is executed on the computer.
"""
from pathlib import Path
import struct

PAGE = 4096
STACK = 0x7000_0000_0000
RETURN = 0x7FFF_FFFF_0000
WIDE = (1 << 64) - 1


class Unsupported(Exception):
    """The interpreter met something that static setup does not need."""


def signed(value, size):
    value &= (1 << 8 * size) - 1
    return value - (1 << 8 * size) if value >> 8 * size - 1 else value


class Image:
    def __init__(self, data):
        self.data = data
        pe = struct.unpack_from("<I", data, 60)[0]
        if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", data, pe + 24)[0] != 0x20B:
            raise ValueError("Not a 64-bit Windows program")
        count, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
        self.base = struct.unpack_from("<Q", data, pe + 48)[0]
        self.sections = []
        for i in range(count):
            at = pe + 24 + optional + 40 * i
            size, address, raw, start = struct.unpack_from("<4I", data, at + 8)
            self.sections.append((data[at:at + 8].rstrip(b"\0").decode(), self.base + address, max(size, raw), start, raw))
        self.pages = {}

    @classmethod
    def open(cls, path):
        return cls(Path(path).read_bytes())

    def section(self, name):
        return next(s for s in self.sections if s[0] == name)

    def page(self, number):
        if number not in self.pages:
            page, first = bytearray(PAGE), number * PAGE
            known = STACK - (1 << 20) <= first < STACK + PAGE
            for _, address, size, start, raw in self.sections:
                low, high = max(first, address), min(first + PAGE, address + raw)
                if low < high:
                    page[low - first:high - first] = self.data[start + low - address:start + high - address]
                known |= first < address + size and address < first + PAGE
            if not known:
                raise Unsupported(f"address {first:#x}")
            self.pages[number] = page
        return self.pages[number]

    def read(self, address, size):
        out = b""
        while size:
            at = address % PAGE
            part = bytes(self.page(address // PAGE)[at:at + size])
            out, address, size = out + part, address + len(part), size - len(part)
        return out

    def write(self, address, data):
        while data:
            at = address % PAGE
            part = data[:PAGE - at]
            self.page(address // PAGE)[at:at + len(part)] = part
            address, data = address + len(part), data[len(part):]

    def number(self, address, size=8):
        return int.from_bytes(self.read(address, size), "little")

    def text(self, address, limit=256):
        if not address:
            return ""
        raw = self.read(address, limit).split(b"\0", 1)[0]
        return raw.decode("latin-1")

    def initializers(self):
        """The longest run of pointers to code in the read-only data."""
        _, code, size, _, _ = self.section(".text")
        _, address, _, start, raw = self.section(".rdata")
        best = run = []
        for i in range(0, raw - 7, 8):
            value = struct.unpack_from("<Q", self.data, start + i)[0]
            if code <= value < code + size:
                run.append(value)
            else:
                best, run = max(best, run, key=len), []
        return max(best, run, key=len)


class Interpreter:
    """The integer and plain copy instructions, with calls inside the image."""

    def __init__(self, image, stubs=None):
        self.image, self.stubs = image, stubs or {}
        self.r, self.x = [0] * 16, [bytes(16)] * 16
        self.flags = (False, False, False, False)  # zero, sign, carry, overflow

    def call(self, address, *args, limit=2_000_000):
        self.r = [0] * 16
        self.r[4] = STACK - 0x1000
        for register, value in zip((1, 2, 8, 9), args):
            self.r[register] = value & WIDE
        self.push(RETURN)
        self.ip = address
        for _ in range(limit):
            if self.ip == RETURN:
                return self.r[0]
            if self.ip in self.stubs:
                self.r[0] = (self.stubs[self.ip](self) or 0) & WIDE
                self.ip = self.pop()
            else:
                self.step()
        raise Unsupported("too many steps")

    def push(self, value):
        self.r[4] -= 8
        self.image.write(self.r[4], (value & WIDE).to_bytes(8, "little"))

    def pop(self):
        self.r[4] += 8
        return self.image.number(self.r[4] - 8)

    def fetch(self, size, sign=False):
        value = int.from_bytes(self.code[self.at:self.at + size], "little", signed=sign)
        self.at += size
        return value

    def operand(self, rex, immediate=0):
        """Decode ModRM. Returns the register field and ("r", n) or ("m", address)."""
        modrm = self.fetch(1)
        mode, reg, rm = modrm >> 6, modrm >> 3 & 7 | (rex & 4) << 1, modrm & 7
        if mode == 3:
            return reg, ("r", rm | (rex & 1) << 3)
        address = 0
        if rm == 4:
            sib = self.fetch(1)
            index, low = sib >> 3 & 7 | (rex & 2) << 2, sib & 7
            if index != 4:
                address += self.r[index] << (sib >> 6)
            if low == 5 and mode == 0:
                address += self.fetch(4, True)
            else:
                address += self.r[low | (rex & 1) << 3]
        elif rm == 5 and mode == 0:
            offset = self.fetch(4, True)
            address += self.ip + self.at + offset + immediate
        else:
            address += self.r[rm | (rex & 1) << 3]
        if mode:
            address += self.fetch(1 if mode == 1 else 4, True)
        return reg, ("m", address & WIDE)

    def load(self, place, size, rex=0):
        kind, where = place
        if kind == "m":
            return self.image.number(where, size)
        if size == 1 and not rex and 4 <= where < 8:
            return self.r[where - 4] >> 8 & 255
        return self.r[where] & (1 << 8 * size) - 1

    def store(self, place, value, size, rex=0):
        kind, where = place
        value &= (1 << 8 * size) - 1
        if kind == "m":
            self.image.write(where, value.to_bytes(size, "little"))
        elif size >= 4:
            self.r[where] = value
        elif size == 1 and not rex and 4 <= where < 8:
            self.r[where - 4] = self.r[where - 4] & ~0xFF00 | value << 8
        else:
            self.r[where] = self.r[where] & ~((1 << 8 * size) - 1) | value

    def arithmetic(self, kind, a, b, size):
        mask, carry = (1 << 8 * size) - 1, self.flags[2]
        if kind in (1, 4, 6):  # or, and, xor
            value, carry, over = (a | b if kind == 1 else a & b if kind == 4 else a ^ b), False, False
        else:
            extra = int(carry) if kind in (2, 3) else 0
            if kind in (0, 2):
                total = a + b + extra
                over = signed(a, size) + signed(b, size) + extra != signed(total, size)
                carry = total > mask
            else:  # sub, sbb, cmp
                total = a - b - extra
                over = signed(a, size) - signed(b, size) - extra != signed(total, size)
                carry = total < 0
            value = total
        value &= mask
        self.flags = (value == 0, bool(value >> 8 * size - 1), carry, over)
        return value

    def condition(self, code):
        zero, sign, carry, over = self.flags
        if code >> 1 == 5:
            raise Unsupported("parity")
        result = (over, carry, zero, carry or zero, sign, None, sign != over, zero or sign != over)[code >> 1]
        return result != bool(code & 1)

    def lane(self, place, size):
        return self.image.read(place[1], size) if place[0] == "m" else self.x[place[1]][:size]

    def step(self):
        self.code, self.at = self.image.read(self.ip, 16), 0
        prefix, rex = set(), 0
        while (op := self.fetch(1)) in (0x66, 0xF2, 0xF3, 0x65, 0x2E):
            prefix.add(op)
        if op >> 4 == 4:
            rex, op = op, self.fetch(1)
        if 0x65 in prefix:
            raise Unsupported("thread data")
        size = 8 if rex & 8 else 2 if 0x66 in prefix else 4
        follow = None
        if op < 0x40 and op & 7 < 6:
            width = size if op & 1 else 1
            if op & 7 < 4:
                reg, place = self.operand(rex)
                target, source = (("r", reg), place) if op & 2 else (place, ("r", reg))
                b = self.load(source, width, rex)
            else:
                target, b = ("r", 0), self.fetch(min(width, 4), True) & (1 << 8 * width) - 1
            value = self.arithmetic(op >> 3, self.load(target, width, rex), b, width)
            if op >> 3 != 7:
                self.store(target, value, width, rex)
        elif 0x50 <= op < 0x58:
            self.push(self.r[op & 7 | (rex & 1) << 3])
        elif 0x58 <= op < 0x60:
            self.r[op & 7 | (rex & 1) << 3] = self.pop()
        elif op == 0x63:
            reg, place = self.operand(rex)
            self.store(("r", reg), signed(self.load(place, 4), 4), size)
        elif op in (0x69, 0x6B):
            width = 1 if op == 0x6B else 4
            reg, place = self.operand(rex, width)
            self.store(("r", reg), signed(self.load(place, size), size) * self.fetch(width, True), size)
        elif 0x70 <= op < 0x80:
            offset = self.fetch(1, True)
            follow = offset if self.condition(op & 15) else None
        elif op in (0x80, 0x81, 0x83):
            width, length = (1, 1) if op == 0x80 else (size, 1 if op == 0x83 else min(size, 4))
            kind, place = self.operand(rex, length)
            b = self.fetch(length, True) & (1 << 8 * width) - 1
            value = self.arithmetic(kind & 7, self.load(place, width, rex), b, width)
            if kind & 7 != 7:
                self.store(place, value, width, rex)
        elif op in (0x84, 0x85):
            width = size if op & 1 else 1
            reg, place = self.operand(rex)
            self.arithmetic(4, self.load(place, width, rex), self.load(("r", reg), width, rex), width)
        elif 0x88 <= op < 0x8C:
            width = size if op & 1 else 1
            reg, place = self.operand(rex)
            target, source = (("r", reg), place) if op & 2 else (place, ("r", reg))
            self.store(target, self.load(source, width, rex), width, rex)
        elif op == 0x8D:
            reg, place = self.operand(rex)
            self.store(("r", reg), place[1], size)
        elif op == 0x90:
            pass
        elif op == 0x98:
            self.store(("r", 0), signed(self.r[0], size // 2), size)
        elif op == 0x99:
            self.store(("r", 2), -(self.r[0] >> 8 * size - 1 & 1), size)
        elif 0xB0 <= op < 0xB8:
            self.store(("r", op & 7 | (rex & 1) << 3), self.fetch(1), 1, rex)
        elif 0xB8 <= op < 0xC0:
            self.store(("r", op & 7 | (rex & 1) << 3), self.fetch(size), size)
        elif op in (0xC0, 0xC1, 0xD0, 0xD1, 0xD2, 0xD3):
            width = size if op & 1 else 1
            kind, place = self.operand(rex, 1 if op < 0xD0 else 0)
            count = self.fetch(1) if op < 0xD0 else 1 if op < 0xD2 else self.r[1]
            count &= 63 if width == 8 else 31
            a = self.load(place, width, rex)
            if count:
                bits, kind = 8 * width, kind & 7
                if kind in (0, 1):
                    count %= bits
                    count = count if kind == 0 else (bits - count) % bits
                    value, carry = a << count | a >> bits - count, False
                elif kind == 4:
                    value, carry = a << count, bool(a << count >> bits & 1)
                elif kind in (5, 7):
                    a = signed(a, width) if kind == 7 else a
                    value, carry = a >> count, bool(a >> count - 1 & 1)
                else:
                    raise Unsupported(f"shift {kind}")
                value &= (1 << bits) - 1
                self.flags = (value == 0, bool(value >> bits - 1), carry, False)
                self.store(place, value, width, rex)
        elif op == 0xC3:
            self.ip = self.pop()
            return
        elif op in (0xC6, 0xC7):
            width = size if op & 1 else 1
            _, place = self.operand(rex, min(width, 4))
            self.store(place, self.fetch(min(width, 4), True), width, rex)
        elif op == 0xE8:
            offset = self.fetch(4, True)
            self.push(self.ip + self.at)
            follow = offset
        elif op in (0xE9, 0xEB):
            follow = self.fetch(4 if op == 0xE9 else 1, True)
        elif op in (0xF6, 0xF7):
            width = size if op & 1 else 1
            test = self.image.number(self.ip + self.at, 1) >> 3 & 6 == 0
            kind, place = self.operand(rex, min(width, 4) if test else 0)
            a, kind = self.load(place, width, rex), kind & 7
            if kind < 2:
                self.arithmetic(4, a, self.fetch(min(width, 4), True) & (1 << 8 * width) - 1, width)
            elif kind == 2:
                self.store(place, ~a, width, rex)
            elif kind == 3:
                self.store(place, self.arithmetic(5, 0, a, width), width, rex)
            elif kind in (4, 5) and width >= 4:
                b = self.load(("r", 0), width)
                value = a * b if kind == 4 else signed(a, width) * signed(b, width)
                self.store(("r", 0), value, width)
                self.store(("r", 2), value >> 8 * width, width)
            elif kind in (6, 7) and width >= 4 and a:
                b = self.load(("r", 0), width) | self.load(("r", 2), width) << 8 * width
                if kind == 7:
                    a, b = signed(a, width), signed(b, 2 * width)
                quotient = abs(b) // abs(a) * (1 if (a < 0) == (b < 0) else -1)
                self.store(("r", 0), quotient, width)
                self.store(("r", 2), b - quotient * a, width)
            else:
                raise Unsupported(f"group {op:#x}/{kind}")
        elif op in (0xFE, 0xFF):
            width = size if op & 1 else 1
            kind, place = self.operand(rex)
            kind &= 7
            if kind < 2:
                carry = self.flags[2]
                value = self.arithmetic(0 if kind == 0 else 5, self.load(place, width, rex), 1, width)
                self.flags = self.flags[:2] + (carry,) + self.flags[3:]
                self.store(place, value, width, rex)
            elif kind in (2, 4):
                target = self.load(place, 8)
                if kind == 2:
                    self.push(self.ip + self.at)
                self.ip = target
                return
            elif kind == 6:
                self.push(self.load(place, 8))
            else:
                raise Unsupported(f"group {op:#x}/{kind}")
        elif op == 0x0F:
            follow = self.extended(self.fetch(1), prefix, rex, size)
        else:
            raise Unsupported(f"opcode {op:#x}")
        self.ip += self.at + (follow or 0)

    def extended(self, op, prefix, rex, size):
        if 0x80 <= op < 0x90:
            offset = self.fetch(4, True)
            return offset if self.condition(op & 15) else None
        if op in (0x10, 0x11, 0x12, 0x13, 0x16, 0x17, 0x28, 0x29, 0x6F, 0x7F, 0x6E, 0x7E, 0xD6, 0x57, 0xEF, 0x2E, 0x2F):
            reg, place = self.operand(rex)
            single, double = 0xF3 in prefix, 0xF2 in prefix
            if op in (0x57, 0xEF):
                self.x[reg] = bytes(a ^ b for a, b in zip(self.x[reg], self.lane(place, 16)))
            elif op in (0x2E, 0x2F):
                width, form = (8, "<d") if 0x66 in prefix else (4, "<f")
                a, b = (struct.unpack(form, v)[0] for v in (self.x[reg][:width], self.lane(place, width)))
                if a != a or b != b:
                    raise Unsupported("comparison with no number")
                self.flags = (a == b, False, a < b, False)
            elif op == 0x6E or op == 0x7E and not single:
                width = 8 if rex & 8 else 4
                if op == 0x6E:
                    self.x[reg] = self.load(place, width).to_bytes(16, "little")
                else:
                    self.store(place, int.from_bytes(self.x[reg][:width], "little"), width)
            elif op in (0x12, 0x13, 0x16, 0x17):
                if place[0] != "m":
                    raise Unsupported("half copy")
                low = op < 0x16
                if op & 1:
                    self.image.write(place[1], self.x[reg][:8] if low else self.x[reg][8:])
                else:
                    half = self.image.read(place[1], 8)
                    self.x[reg] = half + self.x[reg][8:] if low else self.x[reg][:8] + half
            else:
                width = 8 if op in (0x7E, 0xD6) else 16
                if op in (0x10, 0x11) and (single or double):
                    width = 4 if single else 8
                if op in (0x11, 0x29, 0x7F, 0xD6):
                    if place[0] == "m":
                        self.image.write(place[1], self.x[reg][:width])
                    else:
                        self.x[place[1]] = self.x[reg][:width] + (bytes(16 - width) if op == 0xD6 else self.x[place[1]][width:])
                else:
                    keep = self.x[reg][width:] if place[0] == "r" and op == 0x10 else bytes(16 - width)
                    self.x[reg] = self.lane(place, width) + keep
        elif 0x40 <= op < 0x50:
            reg, place = self.operand(rex)
            value = self.load(place, size)
            self.store(("r", reg), value if self.condition(op & 15) else self.load(("r", reg), size), size)
        elif 0x90 <= op < 0xA0:
            _, place = self.operand(rex)
            self.store(place, int(self.condition(op & 15)), 1, rex)
        elif op in (0xB6, 0xB7, 0xBE, 0xBF):
            reg, place = self.operand(rex)
            width = 1 + (op & 1)
            value = self.load(place, width, rex)
            self.store(("r", reg), value if op < 0xB8 else signed(value, width), size)
        elif op == 0xAF:
            reg, place = self.operand(rex)
            self.store(("r", reg), signed(self.load(("r", reg), size), size) * signed(self.load(place, size), size), size)
        elif op in (0xBC, 0xBD):
            reg, place = self.operand(rex)
            value = self.load(place, size)
            self.flags = (value == 0,) + self.flags[1:]
            if value:
                self.store(("r", reg), (value & -value if op == 0xBC else value).bit_length() - 1, size)
        elif op == 0x1F or op == 0x18:
            self.operand(rex)
        else:
            raise Unsupported(f"opcode 0f {op:#x}")
        return None
