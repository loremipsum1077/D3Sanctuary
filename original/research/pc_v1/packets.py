"""Read and write the packets of the PS3 server, the bytes its connection object carries.

    packets.py add TABLES                add what this needs to the tables of codec.py
    packets.py check TABLES SAMPLES [part parts]
                                         compare with the PS3 game's own code

codec.py works on the plain structures that the PS3 game holds in memory. A server that
does not run in RPCS3 gives us its packets instead. A packet is a size of four bytes that
counts itself, then messages that follow each other bit by bit. Each message is its number
in 9 bits, the player's controller in 8 and then its fields.

The tables of codec.py hold only messages that both games have. One packet can mix those with
others, whose length must be known too, so "add" stores every PS3 message. It needs the game
files (see README). TABLES holds game data: keep it out of the repository.
"""
import pickle
import struct
import sys

from codec import (ATTRIBUTE, ATTRIBUTES, ATTRIBUTES_MOST, ATTR_HALF, ATTR_INT, ATTR_SMALL, NO_IDS, TEXT,
                   BadMessage, attribute_fields, pack, put_together, take_apart)

LONGEST = 0x8000                # bytes in a packet, with its size
NUMBERS = 370                   # the PS3 server refuses higher ones
NUMBER_BITS, PLAYER_BITS = 9, 8
HEADER_BITS = NUMBER_BITS + PLAYER_BITS
KEY_BITS, PARAMETER_BITS, COUNT_BITS = 10, 20, 4
CODECS = 0xE9AB94               # how the PS3 game sends each attribute: a pointer every 40 bytes
ATTRIBUTE_COUNT = 908


class Ps3Bits:
    """Reads fields: the PS3 fills each byte from the top."""
    def __init__(self, data):
        self.data, self.at = data, 0

    def left(self):
        return 8 * len(self.data) - self.at

    def __call__(self, width):
        end = self.at + width
        if end > 8 * len(self.data):
            raise BadMessage("the message is too short")
        last = (end + 7) // 8
        value = int.from_bytes(self.data[self.at // 8:last], "big") >> 8 * last - end
        self.at = end
        return value & (1 << width) - 1

    def text(self, length):
        at = (self.at + 7) // 8
        if at + length > len(self.data):
            raise BadMessage("the text is too short")
        self.at = 8 * (at + length)
        return self.data[at:at + length]


def whole(value):
    """The 32-bit float for 16 bits made by codec.half."""
    sign, power, rest = value >> 15 << 31, value >> 10 & 31, value & 1023
    return sign | (power + 112 << 23 | rest << 13 if value & 0x7FFF else 0)


def attribute_value(codec, read):
    kind, low, high, bits = codec
    if kind == ATTR_INT:
        value = read(bits) + low
        if value > high:
            raise BadMessage(f"attribute value {value} is more than {high}")
        return value & 0xFFFFFFFF
    if kind == ATTR_HALF or kind == ATTR_SMALL and read(1):
        return whole(read(16))
    return read(32)


class Packets:
    def __init__(self, path):
        with open(path, "rb") as file:
            tables = pickle.load(file).get("packets")
        if not tables:
            raise ValueError(f'{path} has no packet tables: run "packets.py add" on it first')
        self.messages, self.attributes = tables["messages"], tables["attributes"]

    # --- from the server ---
    def split(self, data):
        """The structures of all messages in a packet, without its size."""
        read, out = Ps3Bits(data), []
        while read.left() >= HEADER_BITS:       # less is padding
            number, player = read(NUMBER_BITS), read(PLAYER_BITS)
            if number not in self.messages:
                raise BadMessage(f"PS3 message {number} is not known")
            out.append(self.structure(number, player, read))
        return out

    def structure(self, number, player, read):
        size, _, is_blob, nodes = self.messages[number]
        if is_blob:
            length = read(32)
            raw = bytearray(12) + read.text(length)
            size = len(raw)
            struct.pack_into(">I", raw, 8, length)
        else:
            raw = bytearray(size + 8)           # one message has fields that overlap its end
            if number in (ATTRIBUTE, ATTRIBUTES):
                self.read_attributes(number, read, raw)
            else:
                put_together(nodes, read, raw, 0)
        struct.pack_into(">HBxI", raw, 0, size, player, number)
        return bytes(raw[:size])

    def read_attributes(self, number, read, raw):
        struct.pack_into(">I", raw, 8, read(32))
        rows = [12]
        if number == ATTRIBUTES:
            count = read(COUNT_BITS)
            struct.pack_into(">I", raw, 12, count)
            rows = range(16, 16 + 16 * count, 16)
        keys = []
        for at in rows:
            present = read(1)
            struct.pack_into(">II", raw, at, present, read(PARAMETER_BITS) if present else 0)
            keys.append(read(KEY_BITS))
            struct.pack_into(">I", raw, at + 8, keys[-1])
        for at, key in zip(rows, keys):
            if key not in self.attributes:
                raise BadMessage(f"PS3 attribute {key} is not known")
            struct.pack_into(">I", raw, at + 12, attribute_value(self.attributes[key], read))

    # --- to the server ---
    def pack(self, raw):
        """The packet for one structure, with its size."""
        number = int.from_bytes(raw[4:8], "big")
        size, _, is_blob, nodes = self.messages[number]
        fields = [(0, 32), (number, NUMBER_BITS), (raw[2], PLAYER_BITS)]
        if is_blob:
            length = int.from_bytes(raw[8:12], "big")
            if len(raw) != 12 + length:
                raise BadMessage(f"{length} bytes of data in a message of {len(raw)}")
            fields += [(length, 32), (raw[12:], TEXT)]
        elif number in (ATTRIBUTE, ATTRIBUTES):
            fields += self.attribute_fields(number, raw)
        else:
            take_apart(nodes, bytes(raw).ljust(size + 8, b"\0"), 0, fields, NO_IDS[0])
        data = pack(fields, False)[1]
        if len(data) > LONGEST:
            raise BadMessage(f"{len(data)} bytes are too long for the PS3")
        return len(data).to_bytes(4, "big") + data[4:]

    def attribute_fields(self, number, raw):
        fields, rows = [(int.from_bytes(raw[8:12], "big"), 32)], [12]
        if number == ATTRIBUTES:
            count = int.from_bytes(raw[12:16], "big")
            if count > ATTRIBUTES_MOST:
                raise BadMessage(f"{count} attributes")
            fields.append((count, COUNT_BITS))
            rows = range(16, 16 + 16 * count, 16)
        values = []
        for at in rows:
            present, parameter, key, value = struct.unpack_from(">4I", raw, at)
            fields += [(1, 1), (parameter & (1 << PARAMETER_BITS) - 1, PARAMETER_BITS)] if present else [(0, 1)]
            fields.append((key, KEY_BITS))
            values += attribute_fields(self.attributes[key], value)
        return fields + values


# --- the tables ---------------------------------------------------------------
def add(path):
    import cmp2 as c
    from codec import ATTR_RAW, blob, signed, table
    from game import ps3attr, q
    ps3attr()

    def attribute(number):
        row = q.r32(CODECS + 40 * number)
        kind, low, high, bits = (q.r32(row + at) for at in (4, 12, 16, 20))
        if kind == ATTR_INT:
            return kind, signed(low), signed(high), bits
        return kind if kind in (ATTR_HALF, ATTR_SMALL) else ATTR_RAW, 0, 0, 0

    with open(path, "rb") as file:
        tables = pickle.load(file)
    tables["packets"] = {
        "messages": {n: (size, name, blob(c.Bt, kind), table(c.Bt, kind, True))
                     for n, (kind, size, name) in c.B.items() if n < NUMBERS},
        "attributes": {number: attribute(number) for number in range(ATTRIBUTE_COUNT)},
    }
    with open(path, "wb") as file:
        pickle.dump(tables, file)
    print(*(f"{len(rows)} {kind}" for kind, rows in tables["packets"].items()))


# --- check --------------------------------------------------------------------
def check(path, samples, part, parts):
    import random
    from collections import Counter
    from codec import Codec, sample
    codec, packets, rng, totals = Codec(path, NO_IDS), Packets(path), random.Random(part), Counter()
    codec.ps3, codec.attributes = packets.messages, {n: (n, c) for n, c in packets.attributes.items()}
    import xlate as x
    message, stream, room = 0xD0210000, 0xD0208000, 0xD0220000

    def decode(number, data):
        """What the game makes of a packet."""
        x.mem.write(message, bytes(0x9000))
        x.mem.write(room, data[4:] + bytes(64))
        x.mem.write(stream, struct.pack(">4I", 0, room, 8 * len(data) - 32, 0))
        bad = x.q.call(0, (number, message, 0x8000, stream), entry=0x4EB8A8, limit=20_000_000)
        return None if bad else x.q.r32(stream + 12)

    for number in sorted(packets.messages)[part::parts]:
        results = Counter()
        for _ in range(samples):
            raw = bytearray(sample(codec, number, rng))
            raw[2] = rng.randrange(256)
            good, bits, want = x.ps3enc(bytes(raw))
            try:
                data = packets.pack(raw)
            except ValueError as error:
                results["both refuse" if not good else f"refused: {error}"] += 1
                continue
            if not good:
                results["only the game refuses"] += 1
            elif data[4:] != want or len(data) != 4 + (bits + 7) // 8:
                results["written differently"] += 1
            else:
                again, = packets.split(want)
                used = decode(number, data)
                size = len(again)
                theirs = bytearray(x.mem.read(message, size))
                theirs[3], theirs[4:8] = 0, number.to_bytes(4, "big")
                theirs[:2] = again[:2]
                same = packets.pack(again) == data
                results["ok" if same and used == bits and theirs == again else
                        "read differently" if same else "does not come back"] += 1
        totals.update(results)
        if set(results) - {"ok"}:
            print(number, packets.messages[number][1], dict(results))
    print(dict(totals))


if __name__ == "__main__":
    args, sys.argv = sys.argv[1:], sys.argv[:1]     # the emulator modules read sys.argv too
    if len(args) == 2 and args[0] == "add":
        add(args[1])
    elif len(args) in (3, 5) and args[0] == "check":
        check(args[1], int(args[2]), *map(int, args[3:] or (0, 1)))
    else:
        sys.exit(__doc__)
