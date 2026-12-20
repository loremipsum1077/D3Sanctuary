"""Read the game message formats from the player's own Windows program.

The program is read as a file and never started. The output describes every
message: its number, its type and the fields of that type. It is generated from
the game, so keep it below build, which git ignores.
"""
import argparse
import bisect
from collections import Counter
from pathlib import Path
import re
import struct
import sys
import zlib

from pc_image import Image, Interpreter, STACK, Unsupported

FIELD = 0xC0
BOUNDED = 1 << 4
# The setup leaves these out of the hash: two camera orders and the end of a tick.
NOT_HASHED = (161, 249, 250)
SIZE_OF, CREATE_HASH = 2, 36  # Places in the table of virtual functions.


class Messages:
    def __init__(self, image):
        self.image = image
        self.run = Interpreter(image)
        for address in image.initializers():
            try:
                self.run.call(address, limit=200_000)
            except Unsupported:
                pass  # It needs Windows. Descriptors do not, and the check below finds any gap.
        self.lookup = self.find_lookup()
        found = ((number, self.ask(self.lookup, number)) for number in range(1, 1024))
        self.messages = {number: message for number, message in found if message}
        self.types = []
        for descriptor, size in self.messages.values():
            self.add(descriptor)
            if self.size(descriptor) != size:
                raise ValueError(f"The size of {self.name(descriptor)} does not match its fields")

    def find_lookup(self):
        """The function that names the most message types is the message lookup."""
        image = self.image
        _, code, _, start, raw = image.section(".text")
        _, data, size, _, filled = image.section(".data")
        text = image.data[start:start + raw]
        calls, uses = set(), []
        for match in re.finditer(rb"\xe8", text):
            at = match.start()
            if at + 5 <= len(text):
                target = at + 5 + struct.unpack_from("<i", text, at + 1)[0]
                if 0 <= target < raw and not target % 16:
                    calls.add(target)
        calls = sorted(calls)
        for match in re.finditer(rb"[\x48\x4c]\x8b[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]", text):
            at = match.start()
            if at + 7 > len(text):
                continue
            pointer = code + at + 7 + struct.unpack_from("<i", text, at + 3)[0]
            if data <= pointer < data + filled - 8 and not pointer % 8:
                target = image.number(pointer)
                if data <= target < data + filled - 0x60 and not target % 8 and self.is_descriptor(target):
                    uses.append(calls[bisect.bisect_right(calls, at) - 1])
        for entry, count in Counter(uses).most_common(8):
            if count > 50 and all(self.ask(code + entry, number) for number in range(1, 10)):
                return code + entry
        raise ValueError("The message lookup was not found")

    def ask(self, lookup, number):
        """The type and the size of a message, or None."""
        out = STACK - 0x80
        self.image.write(out, bytes(32))
        try:
            known = self.run.call(lookup, number, out, out + 8, out + 16, limit=10_000) & 0xFFFFFFFF
            descriptor, size = self.image.number(out), self.image.number(out + 8, 4)
            return (descriptor, size) if known and self.is_descriptor(descriptor) else None
        except Unsupported:
            return None

    def is_descriptor(self, address):
        return self.image.number(address + 0x30, 4) & 0x80 and 0 < self.image.number(address + 0x20, 4) < 1000

    def name(self, descriptor):
        return self.image.text(self.image.number(descriptor + 8))

    def virtual(self, descriptor, slot):
        return self.image.number(self.image.number(descriptor) + 8 * slot)

    def size(self, descriptor):
        return self.run.call(self.virtual(descriptor, SIZE_OF), descriptor) & 0xFFFFFFFF

    def fields(self, descriptor):
        first, count = self.image.number(descriptor + 0x18), self.image.number(descriptor + 0x20, 4)
        return [first + FIELD * i for i in range(count)] if first and self.is_descriptor(descriptor) else []

    def parts(self, field):
        return self.image.number(field + 8), self.image.number(field + 0x38)

    def add(self, descriptor):
        if descriptor in self.types:
            return
        self.types.append(descriptor)
        for field in self.fields(descriptor):
            for part in self.parts(field):
                if not part:
                    raise ValueError(f"{self.name(descriptor)} has a field without a type")
                self.add(part)

    def limits(self, field):
        """The flags and bounds after startup, which fills in those of an enum."""
        low, high, flags = struct.unpack("<qqI", self.image.read(field + 0x20, 20))
        entry = self.image.number(field + 0x58)
        if entry and self.name(self.parts(field)[0]) == "DT_ENUM":
            values = []
            while self.image.number(entry + 8):
                values.append(struct.unpack("<i", self.image.read(entry, 4))[0])
                entry += 16
            if values:
                return min(values), max(values), flags | BOUNDED
        return low, high, flags

    def hash(self):
        value = 0
        for number in sorted(self.messages):
            if number not in NOT_HASHED:
                value = self.hash_type(self.messages[number][0], None, value)
        return value

    def hash_type(self, descriptor, field, value):
        name = self.name(descriptor)
        read = self.image.number
        if name == "DT_FIXEDARRAY":
            value = zlib.crc32(f"{name}[{read(field + 0x44, 4)}]".encode(), value)
            return self.hash_type(read(field + 0x38), field, value)
        if field:
            low, high, flags = self.limits(field)
            if flags & BOUNDED:
                low, high = struct.unpack("<ii", struct.pack("<II", low & 0xFFFFFFFF, high & 0xFFFFFFFF))
                name += f"({low},{high})"
        value = zlib.crc32(name.encode(), value)
        if name.startswith("DT_OPTIONAL"):
            return self.hash_type(read(field + 0x38), field, value)
        for child in self.fields(descriptor)[:-1]:
            value = self.hash_type(read(child + 8), child, value)
        return value

    def write(self, out):
        print(f"hash\t{self.hash()}", file=out)
        for index, descriptor in enumerate(self.types):
            print(f"type\t{index}\t{self.name(descriptor)}\t{int(bool(self.is_descriptor(descriptor)))}", file=out)
            for field in self.fields(descriptor):
                kind, part = (self.types.index(p) for p in self.parts(field))
                raw = self.image.read(field, 0x58)
                offset, = struct.unpack_from("<i", raw, 0x10)
                low, high, flags = self.limits(field)
                count, used = struct.unpack_from("<ii", raw, 0x44)
                filter_, = struct.unpack_from("<I", raw, 0x50)
                print("field", kind, part, offset, low, high, flags, count, used, filter_, sep="\t", file=out)
        for number, (descriptor, _) in sorted(self.messages.items()):
            print(f"message\t{number}\t{self.types.index(descriptor)}", file=out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("program", type=Path, help="Diablo III64.exe of an installed PC client")
    parser.add_argument("output", type=Path, help="generated table, below build")
    options = parser.parse_args()
    try:
        found = Messages(Image.open(options.program))
    except (OSError, ValueError, struct.error, Unsupported) as error:
        sys.exit(f"Cannot read the messages: {error}")
    with options.output.open("w", encoding="ascii", newline="\n") as stream:
        found.write(stream)
    print(f"messages: {len(found.messages)}, types: {len(found.types)}")
