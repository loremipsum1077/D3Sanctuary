"""Convert messages between the PS3 server's structures and PC v1 packets, fast.

    codec.py make FILE              write the message tables (needs the game files, see README)
    codec.py check FILE SAMPLES [part parts]
                                     compare with the game's own code, run in an emulator

xlate.py and client.py run the games' code for every message, which is exact but
slow. This does the same from the message tables alone, so the live bridge needs
no emulator. FILE is generated from the games: keep it out of the repository.
"""
import pickle
import struct
import sys

from convert import CLIENT, CONVERT
from ids import both_ways

TEXT = "text"
TUTORIAL = 31       # a tip to show. Some are console tips, and all count as seen (see convert.py)
LONGEST = 0x7FFC                # bytes in one PC packet, without its size
ATTRIBUTE, ATTRIBUTES = 73, 74
ATTR_RAW, ATTR_INT, ATTR_HALF, ATTR_SMALL = 0, 1, 3, 4
SIZES = {"DT_BYTE": 1, "DT_WORD": 2}
# Asset ids that are typed as plain numbers: {PS3 message: offsets}. In an array, the offset
# in the first element stands for all.
HIDDEN_ASSETS = {
    48: (36,), 56: (96, 109), 63: (72, 96), 126: (20,), 198: (8,), 219: (12,), 239: (28,),
    149: (16,), 195: (8,), 196: (8,),   # conversations: 149 has one for each menu entry
}
IDS = {"DT_SNO": "sno", "DT_GBID": "gbid"}


class BadMessage(ValueError):
    pass


# --- tables -----------------------------------------------------------------
# A node is (kind, offset, ...):
#   int    offset, bytes, lowest, highest or None, bits, "sno", "gbid" or None
#   text   offset, room, bits of the length
#   maybe  offset, node of the value (the offset itself holds "present")
#   array  offset, stride, count or None, count offset, bits of the count, node
#   group  offset, nodes
#   attr   offset       (one attribute: has a parameter, parameter, number, value)
# A 64-bit integer is sent as two of 32 bits, so it has two nodes.

def signed(value):
    return value - (1 << 32) if value >> 31 else value


def table(types, message, big):
    """The node tree of one message, without its header."""
    def bits(word):
        high, low = word >> 16, word & 0xFFFF
        return (high, low) if big else (low, high)      # value bits, count bits

    def size(node):
        kind = node[0]
        if kind == "int":
            return node[2]
        if kind == "text":
            return node[2]
        if kind == "maybe":
            return node[2][1] + size(node[2])
        if kind == "array":
            return node[2] * node[3]
        if kind == "attr":
            return 16
        step = align(node)
        return (max((n[1] + size(n) for n in node[2]), default=0) + step - 1) // step * step

    def align(node):
        kind = node[0]
        if kind == "int":
            return node[2]
        if kind == "attr":
            return 4
        if kind == "text":
            return 1
        if kind == "group":
            return node[3] if len(node) > 3 else max((align(n) for n in node[2]), default=1)
        return max(4 if kind == "maybe" else 1, align(node[-1]))

    def value(kind, field, offset):
        name, inner = types[kind]
        if name == "NetAttributeKeyValue":
            return ("attr", offset)
        if name == "DT_INT64":
            return ("group", offset, [("int", 0, 4, 0, None, 32, None), ("int", 4, 4, 0, None, 32, None)], 8)
        if inner:
            nodes = [n for w in inner if (n := entry(w))]
            if name == "GBHandle":      # which table, and a balance id that is typed as a plain number
                nodes[1] = (*nodes[1][:-1], "gbid")
            return ("group", offset, nodes)
        if not name:    # the PS3 fills this table in while it runs: an account or hero id
            return ("group", offset, [("int", i, 4, 0, None, 32, None) for i in (0, 4, 8, 12)], 8)
        width, _ = bits(field[11])
        limited = field[6] & 0x10
        return ("int", offset, SIZES.get(name, 4), signed(field[4]) if limited else 0,
                signed(field[5]) if limited else None, width, IDS.get(name))

    def entry(w):
        name, offset = types[w[1]][0], w[2]
        if name == "DT_NULL" and not w[2] or w[1] not in types:
            return None
        if name == "DT_CHARARRAY":
            return ("text", offset, w[9], bits(w[11])[0])
        if name == "DT_OPTIONAL":
            inner = value(w[7], w, 0)
            step = align(inner)
            return ("maybe", offset, value(w[7], w, max(4, step)))
        if name == "DT_FIXEDARRAY":
            inner = value(w[7], w, 0)
            counted = w[6] & 8
            return ("array", offset, size(inner), w[9],
                    offset + signed(w[10]) if counted else None, bits(w[11])[1], inner)
        return value(w[1], w, offset)

    return [n for w in types[message][1] if types[w[1]][0] not in ("RequiredMessageHeader", "DT_NULL")
            and (n := entry(w))]


def mark_assets(nodes, offsets, base=0):
    """The nodes with the numbers at these offsets marked as asset ids."""
    out = []
    for node in nodes:
        at = base + node[1]
        if node[0] == "int" and at in offsets:
            node = (*node[:-1], "sno")
        elif node[0] == "maybe":
            node = (*node[:2], mark_assets([node[2]], offsets, at)[0])
        elif node[0] == "array":
            node = (*node[:-1], mark_assets([node[-1]], offsets, at)[0])
        elif node[0] == "group":
            node = (*node[:2], mark_assets(node[2], offsets, at), *node[3:])
        out.append(node)
    return out


def make(path):
    import cmp2 as c
    from game import PA, PB, ps3attr
    from where import WORK
    ps3attr()
    pairs = pickle.load(open(WORK + "nummap.pkl", "rb"))
    by_name = {name: number for number, name in PA.items()}
    codecs = {number: attribute_codec(number) for number in PA}
    out = {
        "pairs": pairs,
        "attributes": {number: (by_name[name], codecs[by_name[name]])
                       for number, name in PB.items() if name in by_name},
        "ps3": {n: (c.B[n][1], c.B[n][2], blob(c.Bt, c.B[n][0]), table(c.Bt, c.B[n][0], True)) for n in pairs},
        "pc": {n: (c.A[n][1], c.A[n][2], blob(c.At, c.A[n][0]), table(c.At, c.A[n][0], False)) for n in pairs.values()},
    }
    for n, (size, name, is_blob, nodes) in out["ps3"].items():
        if not c.Bt[c.B[n][0]][1]:      # filled in while it runs, and the same as on the PC
            out["ps3"][n] = size, name, is_blob, out["pc"][pairs[n]][3]
    for n, offsets in HIDDEN_ASSETS.items():
        size, name, is_blob, nodes = out["ps3"][n]
        out["ps3"][n] = size, name, is_blob, mark_assets(nodes, offsets)
    with open(path, "wb") as file:
        pickle.dump(out, file)


def attribute_codec(number):
    """How the PC sends an attribute: (kind, lowest, highest, bits)."""
    from wire import e
    at = e.u(0x16E4C18 + 40 * number)
    kind = e.u(at + 4)
    if kind == ATTR_INT:
        return kind, signed(e.u(at + 12)), signed(e.u(at + 16)), e.u(at + 20)
    if kind not in (ATTR_RAW, ATTR_HALF, ATTR_SMALL):
        kind = ATTR_RAW
    return kind, 0, 0, 0


def blob(types, message):
    return types[message][0] == "GenericBlobMessage"


# --- bits -------------------------------------------------------------------
def pack(fields, pc):
    """(bits used, bytes). High bits first; the PC fills each byte from the bottom."""
    out, used = bytearray(), 0
    room = 0
    for value, width in fields:
        if width == TEXT:
            out += value
            used, room = 8 * len(out), 0
            continue
        used += width
        while width:
            if not room:
                out.append(0)
                room = 8
            take = min(room, width)
            width -= take
            part = value >> width & (1 << take) - 1
            out[-1] |= part << (8 - room if pc else room - take)
            room -= take
    return used, bytes(out)


class PcBits:
    def __init__(self, data):
        self.data, self.at, self.log = data, 0, []

    def __call__(self, width):
        end = self.at + width
        if end > 8 * len(self.data):
            raise BadMessage("the message is too short")
        value, at, left = 0, self.at, width
        while left:
            take = min(8 - at % 8, left)
            value = value << take | self.data[at // 8] >> at % 8 & (1 << take) - 1
            at, left = at + take, left - take
        self.at = end
        self.log.append((value, width))
        return value

    def text(self, length):
        at = (self.at + 7) // 8
        value = self.data[at:at + length]
        if len(value) != length:
            raise BadMessage("the text is too short")
        self.at = 8 * (at + length)
        self.log.append((value, TEXT))
        return value


class Fields:
    """Fields made for one game, read with the widths the other game expects."""
    def __init__(self, fields):
        self.left, self.log = iter(fields), []

    def __call__(self, width):
        value, had = next(self.left, (None, None))
        if value is None or had == TEXT or value >> width:
            raise BadMessage(f"a field does not fit: {value!r} in {width} bits")
        self.log.append((value, width))
        return value

    def text(self, length):
        value, had = next(self.left, (None, None))
        if had != TEXT or len(value) != length:
            raise BadMessage("text expected")
        self.log.append((value, TEXT))
        return value

    def finish(self):
        if next(self.left, None) is not None:
            raise BadMessage("fields left over")
        return self.log


def half(value):
    """A 32-bit float as the 16 bits both games use for some attributes."""
    power = max((value >> 23 & 255) - 112, 0)
    return (value >> 16 & 0x8000 | power << 10 | value >> 13 & 1023) & 0xFFFF


def attribute_fields(codec, value):
    kind, low, high, bits = codec
    if kind == ATTR_INT:
        if not low <= signed(value) <= high:
            raise BadMessage(f"attribute value {signed(value)} is outside {low} to {high}")
        return [(signed(value) - low, bits)]
    if kind == ATTR_HALF:
        return [(half(value), 16)]
    if kind == ATTR_SMALL:
        # one bit says if the value is small enough for 16 bits
        short = -65536 < struct.unpack(">f", struct.pack(">I", value))[0] < 65536
        return [(1, 1), (half(value), 16)] if short else [(0, 1), (value, 32)]
    return [(value, 32)]


# --- structures -------------------------------------------------------------
NO_IDS = {"sno": {}, "gbid": {}}, {"sno": {}, "gbid": {}}
INTS = {1: ">B", 2: ">H", 4: ">I"}


def take_apart(nodes, raw, base, out, ids):
    """Append the fields of a big-endian structure, with ids replaced."""
    for node in nodes:
        kind, at = node[0], base + node[1]
        if kind == "int":
            _, _, size, low, high, bits, sort = node
            value, = struct.unpack_from(INTS[size], raw, at)
            if high is not None:
                value = signed(value) if size == 4 else value
                if not low <= value <= high:
                    raise BadMessage(f"{value} at {at:#x} is outside {low} to {high}")
                value -= low
            elif sort and value in ids[sort]:
                value = ids[sort][value]
            out.append((value, bits))
        elif kind == "group":
            take_apart(node[2], raw, at, out, ids)
        elif kind == "maybe":
            present = raw[at:at + 4] != b"\0\0\0\0"
            out.append((int(present), 1))
            if present:
                take_apart((node[2],), raw, at, out, ids)
        elif kind == "array":
            _, _, stride, count, count_at, bits, inner = node
            if count_at is not None:
                most = count
                count, = struct.unpack_from(">I", raw, base + count_at)
                if count > most:
                    raise BadMessage(f"{count} entries at {at:#x}, room for {most}")
                out.append((count, bits))
            for i in range(count):
                take_apart((inner,), raw, at + i * stride, out, ids)
        else:
            text = bytes(raw[at:at + node[2]])
            end = text.find(b"\0")
            text = text[:end] if end >= 0 else text[:-1]
            out.append((len(text), node[3]))
            out.append((text, TEXT))


def put_together(nodes, read, raw, base, ids=NO_IDS[1]):
    """Read fields and store them big-endian in raw, or only check them if raw is None."""
    for node in nodes:
        kind, at = node[0], base + node[1]
        if kind == "int":
            _, _, size, low, high, bits, sort = node
            value = read(bits) + low
            if high is not None and value > high:
                raise BadMessage(f"{value} at {at:#x} is more than {high}")
            if sort and value in ids[sort]:
                value = ids[sort][value]
            if raw is not None:
                struct.pack_into(INTS[size], raw, at, value & (1 << 8 * size) - 1)
        elif kind == "group":
            put_together(node[2], read, raw, at, ids)
        elif kind == "maybe":
            if read(1):
                if raw is not None:
                    struct.pack_into(">I", raw, at, 1)
                put_together((node[2],), read, raw, at, ids)
        elif kind == "array":
            _, _, stride, count, count_at, bits, inner = node
            if count_at is not None:
                most, count = count, read(bits)
                if count > most:
                    raise BadMessage(f"{count} entries at {at:#x}, room for {most}")
                if raw is not None:
                    struct.pack_into(">I", raw, base + count_at, count)
            for i in range(count):
                put_together((inner,), read, raw, at + i * stride, ids)
        else:
            length = read(node[3])
            if length >= node[2]:
                raise BadMessage("the text is too long")
            text = read.text(length)
            if raw is not None:
                raw[at:at + length] = text


class Codec:
    def __init__(self, path, ids=None):
        """ids: the pairs to replace; by default those that ids.py put in the file."""
        with open(path, "rb") as file:
            tables = pickle.load(file)
        self.ids_to_pc, self.ids_to_ps3 = ids or tables.get("ids") or both_ways()
        self.pairs, self.attributes = tables["pairs"], tables["attributes"]
        self.ps3, self.pc = tables["ps3"], tables["pc"]
        self.back = {pc: ps3 for ps3, pc in self.pairs.items()}

    def fields(self, raw):
        """The PS3 fields of a structure, after its number and controller."""
        number = int.from_bytes(raw[4:8], "big")
        size, _, is_blob, nodes = self.ps3[number]
        if is_blob:
            length = int.from_bytes(raw[8:12], "big")
            if len(raw) != 12 + length:
                raise BadMessage(f"{length} bytes of data in a message of {len(raw)}")
            return [(length, 32), (raw[12:], TEXT)]
        out = []
        take_apart(nodes, bytes(raw).ljust(size + 8, b"\0"), 0, out, self.ids_to_pc)
        return out

    def to_pc(self, raw):
        """A PC message for a PS3 server message, or None if the PC has no such message."""
        number = int.from_bytes(raw[4:8], "big")
        if number not in self.pairs or number == TUTORIAL:
            return None
        pc = self.pairs[number]
        if number in (ATTRIBUTE, ATTRIBUTES):
            fields = self.attribute_message(number, raw)
            return fields and pack([(pc, 9)] + fields, True)[1]
        fields = self.fields(raw)
        if number in CONVERT:
            fields = CONVERT[number](fields, raw)
        if not self.pc[pc][2]:
            read = Fields(fields)
            put_together(self.pc[pc][3], read, None, 0)
            fields = read.finish()
        data = pack([(pc, 9)] + fields, True)[1]
        if len(data) > LONGEST:
            raise BadMessage(f"{len(data)} bytes are too long for the PC")
        return data

    def attribute_message(self, number, raw):
        """PC fields, without attributes that only the PS3 has. None if nothing is left."""
        if number == ATTRIBUTE:
            rows = [12]
        else:
            count = int.from_bytes(raw[12:16], "big")
            if count > ATTRIBUTES_MOST:
                raise BadMessage(f"{count} attributes")
            rows = range(16, 16 + 16 * count, 16)
        keys, values, kept = [], [], 0
        for at in rows:
            present, parameter, key, value = struct.unpack_from(">4I", raw, at)
            if key not in self.attributes:
                continue
            key, codec = self.attributes[key]
            try:
                values += attribute_fields(codec, value)
            except BadMessage:
                continue
            # A parameter can be an asset, such as the power of a skill. The others are far lower.
            parameter = self.ids_to_pc["sno"].get(parameter & 0xFFFFF, parameter & 0xFFFFF)
            keys += [(1, 1), (parameter, 20)] if present else [(0, 1)]
            keys.append((key, 10))
            kept += 1
        if len(rows) and not kept:
            return None
        head = [(int.from_bytes(raw[8:12], "big"), 32)]
        return head + ([(kept, 4)] if number == ATTRIBUTES else []) + keys + values

    def split(self, data):
        """The messages of one PC packet as (PC number, fields). They follow each other bit by bit.

        The fields are None for a message that only the PC has. Its length is not
        known, so whatever comes after it is lost.
        """
        read = PcBits(data)
        while 8 * len(data) - read.at >= 9:     # less is padding
            pc = read(9)
            if pc not in self.back:
                yield pc, None
                return
            read.log = []
            if self.pc[pc][2]:
                length = read(32)
                if length > len(data):
                    raise BadMessage(f"{length} bytes of data")
                read.text(length)
            else:
                put_together(self.pc[pc][3], read, None, 0)
            yield pc, read.log

    def structure(self, pc, fields, extra=0):
        """The PS3 structure for the fields of a PC client message."""
        number = self.back[pc]
        size, _, is_blob, nodes = self.ps3[number]
        if is_blob:
            (length, _), (body, _) = fields
            size = 12 + length
            raw = bytearray(12) + body
            struct.pack_into(">I", raw, 8, length)
        else:
            raw, fields = bytearray(size), Fields(CLIENT[number](fields) if number in CLIENT else fields)
            put_together(nodes, fields, raw, 0, self.ids_to_ps3)
            fields.finish()
        struct.pack_into(">HHI", raw, 0, size, extra, number)
        return bytes(raw)

    def to_ps3(self, data, extra=0):
        """(PS3 number, structure) for the first message of a packet, or (None, PC number)."""
        pc, fields = next(self.split(data))
        if fields is None:
            return None, pc
        return self.back[pc], self.structure(pc, fields, extra)


ATTRIBUTES_MOST = 15


# --- check ------------------------------------------------------------------
def fill(nodes, rng, raw, base):
    """Put random but valid values in a structure."""
    for node in nodes:
        kind, at = node[0], base + node[1]
        if kind == "int":
            _, _, size, low, high, bits, _ = node
            value = rng.randint(low, high) if high is not None else rng.getrandbits(8 * size)
            struct.pack_into(INTS[size], raw, at, value & (1 << 8 * size) - 1)
        elif kind == "group":
            fill(node[2], rng, raw, at)
        elif kind == "maybe":
            if rng.random() < 0.5:
                struct.pack_into(">I", raw, at, 1)
                fill((node[2],), rng, raw, at)
        elif kind == "array":
            _, _, stride, count, count_at, _, inner = node
            if count_at is not None:
                count = rng.randint(0, count)
                struct.pack_into(">I", raw, base + count_at, count)
            for i in range(count):
                fill((inner,), rng, raw, at + i * stride)
        else:
            text = bytes(rng.randint(32, 126) for _ in range(rng.randrange(node[2])))
            raw[at:at + len(text)] = text


def sample(codec, number, rng):
    """A random server message as the PS3 server holds it."""
    size, _, is_blob, nodes = codec.ps3[number]
    if is_blob:
        body = rng.randbytes(rng.randrange(200))
        return struct.pack(">HHII", 12 + len(body), 0, number, len(body)) + body
    raw = bytearray(size + 8)       # one message has fields that overlap its end
    struct.pack_into(">HHI", raw, 0, size, 0, number)
    if number not in (ATTRIBUTE, ATTRIBUTES):
        fill(nodes, rng, raw, 0)
        return bytes(raw[:size])
    count = 1 if number == ATTRIBUTE else rng.randint(1, ATTRIBUTES_MOST)
    raw[8:12] = rng.randbytes(4)
    if number == ATTRIBUTES:
        struct.pack_into(">I", raw, 12, count)
    for i in range(count):
        key = rng.choice(list(codec.attributes))
        kind, low, high, _ = codec.attributes[key][1]
        value = rng.randint(low, high) if kind == ATTR_INT else \
            struct.unpack(">I", struct.pack(">f", rng.uniform(-9, 9) * 10 ** rng.randrange(8)))[0]
        present = rng.randrange(2)
        struct.pack_into(">4I", raw, (12 if number == ATTRIBUTE else 16) + 16 * i,
                         present, rng.getrandbits(20) if present else 0, key, value & 0xFFFFFFFF)
    return bytes(raw[:size])


def check(path, samples, part, parts):
    import random
    from collections import Counter
    codec, rng, totals = Codec(path, NO_IDS), random.Random(part), Counter()
    sys.argv = ["client.py", "1"]
    import client
    x = client.x
    for number in sorted(codec.pairs)[part::parts]:
        name = codec.ps3[number][1] or ""
        results = Counter()
        for _ in range(samples):
            if "CMSG" in name:
                results[check_client(codec, client, number, rng)] += 1
                continue
            raw = sample(codec, number, rng)
            status, want, _ = x.translate(raw)
            try:
                got = codec.to_pc(raw)
            except ValueError as error:
                got = f"refused: {error}"
            if status.startswith("ok"):
                results["ok" if got == want else f"differs {got}" if isinstance(got, str) else "differs"] += 1
            else:
                results["both refuse" if not isinstance(got, bytes) else f"only the game refuses: {status}"] += 1
        totals.update(results)
        if set(results) - {"ok"}:
            print(number, name, dict(results))
    print(dict(totals))


def check_client(codec, client, number, rng):
    x, pc = client.x, codec.pairs[number]
    size, _, is_blob, _ = codec.ps3[number]
    for _ in range(200):
        made = client.blob_message(pc, rng) if is_blob else client.pc_message(pc, codec.pc[pc][0], rng)
        if made:
            break
    else:
        return "no sample"
    try:
        found, raw = codec.to_ps3(made[1])
    except ValueError as error:
        return f"refused: {error}"
    # let the PS3 game write our structure, read that back and compare
    good, bits, packed = x.ps3enc(raw)
    message, stream, room = 0xD0210000, 0xD0208000, 0xD0220000
    x.mem.write(message, bytes(size + 64))
    x.mem.write(room, packed + bytes(64))
    x.mem.write(stream, struct.pack(">4I", 0, room, client.wire.N * 8, 0))
    bad = x.q.call(0, (number, message, size, stream), entry=0x4EB8A8)
    if not good or bad or found != number or x.q.r32(stream + 12) != bits:
        return "the PS3 refuses it"
    x.mem.write(message + 4, struct.pack(">I", number))
    again = x.ps3enc(bytes(x.mem.read(message, len(raw))))
    return "ok" if again == (good, bits, packed) else "the PS3 reads it differently"


if __name__ == "__main__":
    args, sys.argv = sys.argv[1:], sys.argv[:1]     # the emulator modules read sys.argv too
    if len(args) == 2 and args[0] == "make":
        make(args[1])
    elif len(args) in (3, 5) and args[0] == "check":
        check(args[1], int(args[2]), *map(int, args[3:] or (0, 1)))
    else:
        sys.exit(__doc__)
