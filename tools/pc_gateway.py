"""Translate between a PC client and the Switch-data server on this computer.

The server speaks the console message format on one loopback port. The PC
client connects to another one. Both message tables are generated from the
player's own files (see docs/PC-COMPATIBILITY.md). Keep them below build.
"""
import argparse
from collections import Counter
import difflib
from pathlib import Path
import re
import socket
import struct
import threading

HOST = "127.0.0.1"
LIMIT = 1 << 20
BOUNDED, VARIABLE_COUNT, FLOAT16 = 1 << 4, 1 << 3, 1 << 7
JOIN_PC, JOIN_CONSOLE, VERSIONS, ESTABLISHED, NEW_PLAYER = 16, 18, 20, 41, 46
PRELOAD_ACTOR, ENTER_ACTOR, LEAVE_ACTOR = 5, 63, 64
ACTOR_GROUP = 1
LOGIN_ACCOUNT = 1  # The only game account of the login server in bgs.
# Console numbers of messages that only the console client handles, such as
# saving on the device. The PC client ends the game when it gets one of them.
CONSOLE_ONLY = {13, 15, 45, 364, 418, *range(436, 448), 456, 457, 545, 573}
# These attributes hold player numbers, and the PC allows more players.
PC_RANGES = {"Pet_Owner": (-1, 8), "Pet_Creator": (-1, 8), "Heavens_Fury_Attacker": (-1, 7)}


class FormatError(ValueError):
    pass


def to_pc(number):
    """The PC number of a console message, or None when the PC has none."""
    if number <= 434:
        return None if number in (249, 250) else number
    for first, last, shift in ((436, 505, 1), (534, 582, 29), (589, 595, 35)):
        if first <= number <= last:
            return number - shift
    return None


FROM_PC = {to_pc(number): number for number in range(1, 596) if to_pc(number)}


class Reader:
    """Bits fill each byte from the low end. Values start with their high part."""
    def __init__(self, data):
        self.data, self.used, self.size = data, 0, len(data) * 8

    def get(self, bits):
        if self.used + bits > self.size:
            raise FormatError("the message is too short")
        value = 0
        while bits:
            at = self.used & 7
            take = min(8 - at, bits)
            value = value << take | self.data[self.used >> 3] >> at & (1 << take) - 1
            self.used += take
            bits -= take
        return value

    def get_bytes(self, count):
        self.used = self.used + 7 & ~7
        start = self.used >> 3
        if start + count > len(self.data):
            raise FormatError("the message is too short")
        self.used += count * 8
        return bytes(self.data[start:start + count])


class Writer:
    def __init__(self):
        self.data, self.used = bytearray(), 0

    def put(self, value, bits):
        value &= (1 << bits) - 1
        while bits:
            at = self.used & 7
            if not at:
                self.data.append(0)
            take = min(8 - at, bits)
            bits -= take
            self.data[-1] |= (value >> bits & (1 << take) - 1) << at
            self.used += take

    def put_bytes(self, data):
        self.data += data
        self.used = len(self.data) * 8


def signed(value):
    return value - (1 << 32) if value >> 31 else value


class Attributes:
    """How each attribute value is packed, from the recovered definition list."""
    def __init__(self, text, ranges=()):
        self.kinds = {}
        pattern = r'^\s*\{ (\d+), .*"([^"]+)", AttributeCompressor(\w+)::Register\((.*?)\)'
        for number, name, kind, values in re.findall(pattern, text, re.M):
            bounds = tuple(map(int, values.split(", "))) if kind == "BoundedInt" else None
            self.kinds[int(number)] = kind, dict(ranges).get(name, bounds)

    def kind(self, number):
        if number not in self.kinds:
            raise FormatError(f"unknown attribute {number}")
        return self.kinds[number]

    def read(self, number, reader):
        """Return the packed size, where it varies, and the value."""
        kind, bounds = self.kind(number)
        if kind == "BoundedInt":
            return None, reader.get((bounds[1] - bounds[0]).bit_length()) + bounds[0]
        if kind == "FloatVariable":
            short = reader.get(1)
            return short, reader.get(16 if short else 32)
        return None, reader.get(16 if kind == "Float16" else 32)

    def write(self, number, value, writer):
        kind, bounds = self.kind(number)
        short, value = value
        if kind == "BoundedInt":
            if not bounds[0] <= value <= bounds[1]:
                raise FormatError(f"attribute {number} is out of range: {value}")
            writer.put(value - bounds[0], (bounds[1] - bounds[0]).bit_length())
        elif kind == "FloatVariable":
            writer.put(short, 1)
            writer.put(value, 16 if short else 32)
        else:
            writer.put(value, 16 if kind == "Float16" else 32)


class Table:
    """One side's message types. The server and tools/pc_messages.py write these."""
    def __init__(self, text, attributes):
        self.types, self.messages, self.hash, self.attributes = [], {}, 0, attributes
        for line in text.splitlines():
            kind, *values = line.split("\t")
            if kind == "hash":
                self.hash = int(values[0])
            elif kind == "type":
                self.types.append((values[1], []))
            elif kind == "field":
                self.types[-1][1].append(tuple(map(int, values)))
            elif kind == "message":
                self.messages[int(values[0])] = int(values[1])
        self.header = next(i for i, (name, _) in enumerate(self.types) if name == "RequiredMessageHeader")

    def name(self, index):
        return self.types[index][0]

    def fields(self, index):
        return self.types[index][1][:-1]  # The last one marks the end.

    def signature(self, field):
        return self.name(field[0]), self.name(field[1]), field[6]

    @staticmethod
    def bounds(field):
        return (signed(field[3] & 0xFFFFFFFF), signed(field[4] & 0xFFFFFFFF)) if field[5] & BOUNDED else None

    def bits(self, name, field):
        if name in ("DT_INT64", "DT_SNONAME_HANDLE"):
            return 64
        bounds = self.bounds(field)
        if bounds and name in ("DT_INT", "DT_BYTE", "DT_ENUM", "DT_DATAID"):
            return (bounds[1] - bounds[0]).bit_length()
        return {"DT_BYTE": 8, "DT_FLOAT": 16 if field[5] & FLOAT16 else 32}.get(name, 32)

    def read(self, index, field, reader):
        name = self.name(index)
        children = self.fields(index)
        if children:
            return [self.read(child[0], child, reader) for child in children]
        if name == "DT_OPTIONAL":
            return self.read(field[1], field, reader) if reader.get(1) else None
        if name == "DT_FIXEDARRAY":
            count = field[6]
            if field[5] & VARIABLE_COUNT:
                used = reader.get(count.bit_length())
                if used > count:
                    raise FormatError("an array is too long")
                count = used
            return [self.read(field[1], field, reader) for _ in range(count)]
        if name == "DT_CHARARRAY":
            return reader.get_bytes(reader.get(field[6].bit_length()))
        if name in ("DT_VECTOR3D", "DT_IVECTOR2D"):
            return [reader.get(32) for _ in range(3 if name == "DT_VECTOR3D" else 2)]
        value = reader.get(self.bits(name, field))
        bounds = self.bounds(field)
        if bounds and self.bits(name, field) < 32:
            value += bounds[0]
            if value > bounds[1]:
                raise FormatError(f"{name} is out of range: {value}")
        return value

    def empty(self, index, field):
        name = self.name(index)
        children = self.fields(index)
        if children:
            return [self.empty(child[0], child) for child in children]
        if name == "DT_OPTIONAL":
            return None
        if name == "DT_FIXEDARRAY":
            return [] if field[5] & VARIABLE_COUNT else [self.empty(field[1], field) for _ in range(field[6])]
        if name == "DT_CHARARRAY":
            return b""
        if name in ("DT_VECTOR3D", "DT_IVECTOR2D"):
            return [0] * (3 if name == "DT_VECTOR3D" else 2)
        bounds = self.bounds(field)
        return max(bounds[0], min(0, bounds[1])) if bounds else 0

    def write(self, index, field, value, writer):
        name = self.name(index)
        children = self.fields(index)
        if children:
            for child, part in zip(children, value):
                self.write(child[0], child, part, writer)
        elif name == "DT_OPTIONAL":
            writer.put(value is not None, 1)
            if value is not None:
                self.write(field[1], field, value, writer)
        elif name == "DT_FIXEDARRAY":
            if field[5] & VARIABLE_COUNT:
                writer.put(len(value), field[6].bit_length())
            for part in value:
                self.write(field[1], field, part, writer)
        elif name == "DT_CHARARRAY":
            if len(value) >= field[6]:
                raise FormatError("a text is too long")
            writer.put(len(value), field[6].bit_length())
            writer.put_bytes(value)
        elif name in ("DT_VECTOR3D", "DT_IVECTOR2D"):
            for part in value:
                writer.put(part, 32)
        else:
            bits, bounds = self.bits(name, field), self.bounds(field)
            if bounds and bits < 32:
                value = signed(value & 0xFFFFFFFF)
                if not bounds[0] <= value <= bounds[1]:
                    raise FormatError(f"{name} is out of range: {value}")
                value -= bounds[0]
            writer.put(value, bits)

    def label(self, number):
        return self.name(self.messages[number]) if number in self.messages else "unknown"

    def decode(self, reader):
        """Return the number, the fields and what follows them. None ends a packet."""
        if reader.size - reader.used < 8:
            return None
        start = reader.used
        number = self.read(self.header, None, reader)[0]
        if not number:
            return None
        if number not in self.messages:
            raise FormatError(f"unknown message {number}")
        reader.used = start
        value = self.read(self.messages[number], None, reader)
        name, extra = self.label(number), None
        if name in ("GenericBlobMessage", "ChunkMessage"):
            extra = reader.get_bytes(value[1])
        elif name == "AttributeSetValueMessage":
            extra = [self.attributes.read(value[2][1], reader)]
        elif name == "AttributesSetValuesMessage":
            extra = [self.attributes.read(key[1], reader) for key in value[2]]
        return number, value, extra

    def encode(self, number, value, extra, writer):
        self.write(self.messages[number], None, [[number, *value[0][1:]], *value[1:]], writer)
        name = self.label(number)
        if isinstance(extra, bytes):
            writer.put_bytes(extra)
        elif extra:
            keys = [value[2]] if name == "AttributeSetValueMessage" else value[2]
            for key, packed in zip(keys, extra):
                self.attributes.write(key[1], packed, writer)


class Translator:
    """Move a decoded message from one table to the other by matching fields."""
    def __init__(self, source, target):
        self.source, self.target, self.pairs = source, target, {}
        self.accounts = {}  # Account numbers that differ between the two sides.

    def match(self, a, b):
        if (a, b) not in self.pairs:
            left, right = self.source.fields(a), self.target.fields(b)
            found = {}
            blocks = difflib.SequenceMatcher(None, list(map(self.source.signature, left)),
                                             list(map(self.target.signature, right)), False).get_opcodes()
            for kind, i, j, k, m in blocks:
                if kind == "equal" or kind == "replace" and j - i == m - k:
                    found.update(zip(range(k, m), range(i, j)))
            self.pairs[a, b] = found
        return self.pairs[a, b]

    def move(self, a, f, b, g, value):
        name = self.target.name(b)
        children = self.target.fields(b)
        if name == "GameAccountHandle":
            return [self.accounts.get(value[0], value[0]), *value[1:]]
        if children:
            found, fields = self.match(a, b), self.source.fields(a)
            return [self.move(fields[found[i]][0], fields[found[i]], child[0], child, value[found[i]])
                    if i in found else self.target.empty(child[0], child) for i, child in enumerate(children)]
        if name == "DT_OPTIONAL":
            return None if value is None else self.move(f[1], f, g[1], g, value)
        if name == "DT_FIXEDARRAY":
            parts = [self.move(f[1], f, g[1], g, part) for part in value[:g[6]]]
            if not g[5] & VARIABLE_COUNT:
                parts += [self.target.empty(g[1], g) for _ in range(g[6] - len(parts))]
            return parts
        return value

    def message(self, number, other, value):
        a, b = self.source.messages[number], self.target.messages[other]
        return self.move(a, None, b, None, value)


def frame(table, number, value, extra=None):
    writer = Writer()
    writer.put(0, 32)
    table.encode(number, value, extra, writer)
    writer.data[:4] = struct.pack(">I", len(writer.data))
    return bytes(writer.data)


class Frames:
    """Split a byte stream at its 32-bit lengths."""
    def __init__(self):
        self.pending = b""

    def feed(self, data):
        self.pending += data
        while len(self.pending) >= 4:
            size, = struct.unpack_from(">I", self.pending)
            if not 4 <= size <= LIMIT:
                raise FormatError(f"bad packet length {size}")
            if len(self.pending) < size:
                return
            packet, self.pending = self.pending[4:size], self.pending[size:]
            yield packet


class Session:
    def __init__(self, console, pc, log=print, actors=None):
        self.console, self.pc, self.log = console, pc, log
        self.actors, self.hidden, self.lacking = actors, set(), set()  # What the client can draw, and what it cannot.
        self.down, self.up = Translator(console, pc), Translator(pc, console)
        self.counts, self.join = Counter(), None

    def message(self, table, number, **values):
        """Build a message. Keys are field places after the header."""
        kind = table.messages[number]
        value = table.empty(kind, None)
        for place, part in values.items():
            value[int(place[1:])] = part
        return frame(table, number, value)

    def from_client(self, packet):
        """Return the packets for the client and for the server."""
        back, out, reader = [], [], Reader(packet)
        while found := self.pc.decode(reader):
            number, value, extra = found
            if number == JOIN_PC:
                _, hero, game, _, locale, protocol, core = value
                self.join = {"protocol": protocol, "core": core, "hero": hero}
                self.log(f"join: hero={hero} game={game} locale={locale} protocol={protocol:#x} "
                         f"known_protocol={protocol == self.pc.hash}")
                # The client closes the game unless both values match its own.
                back.append(self.message(self.pc, VERSIONS, _1=core, _2=protocol, _3=b"2.8.0.99920"))
                # The server reads the hero number before the message stream.
                out.append(struct.pack(">Q", hero & (1 << 64) - 1))
                out.append(self.message(self.console, JOIN_CONSOLE, _1=locale))
                continue
            self.note("client", self.pc, number)
            other = FROM_PC.get(number)
            if not self.join or other not in self.console.messages:
                continue
            out.append(frame(self.console, other, self.up.message(number, other, value), extra))
        return back, out

    def hides(self, number, value):
        """Is this message about an actor that the PC game does not have?"""
        if len(value) < 2 or not isinstance(value[1], int):
            return False
        if self.actors and number in (PRELOAD_ACTOR, ENTER_ACTOR) and value[2] not in self.actors:
            if value[2] not in self.lacking:
                self.lacking.add(value[2])
                self.log(f"hidden: actor {value[2]} is not in the PC game")
            self.hidden.add(value[1])
        found = value[1] in self.hidden
        if number == LEAVE_ACTOR:
            self.hidden.discard(value[1])
        return found

    def from_server(self, packet):
        out, reader = [], Reader(packet)
        while found := self.console.decode(reader):
            number, value, extra = found
            self.note("server", self.console, number)
            other = to_pc(number)
            if number in CONSOLE_ONLY or other not in self.pc.messages or self.hides(number, value):
                continue
            if number == NEW_PLAYER and value[2] == self.join["hero"]:
                # The server makes up an account number. The client shows the hero
                # twice unless it gets the number from its login.
                self.down.accounts[value[3][0]] = LOGIN_ACCOUNT
                self.up.accounts[LOGIN_ACCOUNT] = value[3][0]
            try:
                moved = self.down.message(number, other, value)
                if number == ESTABLISHED:
                    moved[3] = self.join["core"]
                out.append(frame(self.pc, other, moved, extra))
            except FormatError as error:
                self.log(f"server message {number} dropped: {error}")
        return out

    def note(self, side, table, number):
        self.counts[side, number] += 1
        if self.counts[side, number] == 1:
            self.log(f"{side}: {number} {table.label(number)}")


def copy(source, frames, handle, stop):
    try:
        while data := source.recv(65536):
            for packet in frames.feed(data):
                handle(packet)
    except (OSError, FormatError) as error:
        print(f"closing: {error}", flush=True)
    finally:
        stop()


def read_actors(install):
    """Read the numbers of all actors from the user's own PC installation."""
    from casc_storage import Storage
    from compare_definitions import read_contents
    storage = Storage(install)
    files = storage.folder("Base")[2]
    return frozenset(read_contents(storage.read(files["CoreTOC.dat"]))[0][ACTOR_GROUP])


def serve(client, port, console, pc, actors):
    server = socket.create_connection((HOST, port))
    session = Session(console, pc, lambda text: print(text, flush=True), actors)
    send = threading.Lock()

    def stop():
        for end in (client, server):
            try:
                end.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def up(packet):
        back, out = session.from_client(packet)
        with send:
            client.sendall(b"".join(back))
        server.sendall(b"".join(out))

    def down(packet):
        with send:
            client.sendall(b"".join(session.from_server(packet)))

    other = threading.Thread(target=copy, args=(server, Frames(), down, stop), daemon=True)
    other.start()
    copy(client, Frames(), up, stop)
    other.join()
    client.close()
    server.close()
    print("session ended:", sum(session.counts.values()), "messages", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("console", type=Path, help="table written with D3_WRITE_MESSAGES")
    parser.add_argument("pc", type=Path, help="table written by tools/pc_messages.py")
    parser.add_argument("attributes", type=Path, help="FastAttributeDefs.inc of the Decomp checkout")
    parser.add_argument("--port", type=int, default=6665, help="where the PC client connects")
    parser.add_argument("--server", type=int, default=6666, help="D3_SERVE_PORT of the server")
    parser.add_argument("--install", type=Path, help="the PC game folder, to leave out objects it does not have")
    options = parser.parse_args()
    actors = read_actors(options.install) if options.install else None
    definitions = options.attributes.read_text(encoding="utf-8")
    tables = (Table(options.console.read_text(), Attributes(definitions)),
              Table(options.pc.read_text(), Attributes(definitions, PC_RANGES)))
    with socket.create_server((HOST, options.port)) as listener:
        print(f"gateway: {HOST}:{options.port} to {HOST}:{options.server}", flush=True)
        while True:
            accepted, _ = listener.accept()
            accepted.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=serve, args=(accepted, options.server, *tables, actors), daemon=True).start()
