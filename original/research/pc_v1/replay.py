"""Send a recorded PS3 session to the PC v1 client, to see what it does with it.

    replay.py make TTY.log TABLES PART          convert the server messages (TABLES: see codec.py)
    replay.py serve PART...                     wait for the client on 127.0.0.1:6112

The client's own messages are printed and ignored, so the hero cannot be
controlled: it repeats what happened in the recording. PART files hold game data
and must stay out of the repository.
"""
import socket
import struct
import sys
import time
from collections import Counter
from pathlib import Path

PORT = 6112
TICKS = 60                      # server ticks in a second
JOIN, KEEPALIVE = 17, 215       # PC numbers
HEARTBEAT = 144                 # PS3 number; carries the server's tick
# Places where the recorded server had heard from its client: PS3 number to PC number.
GATES = {40: 64, 301: 324}      # finished game setup, load complete
GATE_SECONDS = 60
LONGEST_STEP = 2.0              # seconds between two heartbeats; more is a pause
VERSIONS, ESTABLISHED, NEW_PLAYER, WARPED = 15, 37, 41, 183
PC_DATA_HASH = 0xF2B9DA6E       # from Rehydrated
PC_PROTOCOL_HASH = 0x2631FA43
HERO, ACCOUNT = 3 << 56, 2 << 56    # the ids the login server gives out, both number 1
WARP_REASONS_PC = 12            # the PS3 adds 12, console portal, and later ones
WARP_PORTAL = 9
RECORD = struct.Struct("<IIHI")     # index, tick (heartbeats only), PS3 number, length


def adjust(message):
    """Values the PC client compares with its own or the login server's."""
    number = int.from_bytes(message[4:8], "big")
    out = bytearray(message)
    if number == VERSIONS:
        struct.pack_into(">II", out, 8, PC_DATA_HASH, PC_PROTOCOL_HASH)
        out[16:48] = b"1.0.8.16603".ljust(32, b"\0")
    elif number == ESTABLISHED:
        struct.pack_into(">I", out, 16, PC_DATA_HASH)
    elif number == NEW_PLAYER:
        struct.pack_into(">QQQQ", out, 16, HERO, 1, ACCOUNT, 1)
    elif number == WARPED:
        reason = int.from_bytes(out[8:12], "big")
        if reason >= WARP_REASONS_PC:
            struct.pack_into(">I", out, 8, WARP_PORTAL if reason == WARP_REASONS_PC else 0)
    return bytes(out)


def make(log, tables, path):
    from codec import Codec
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    import read_capture
    codec = Codec(tables)
    kept, lost = 0, Counter()
    with open(path, "wb") as file, open(log, "rb") as source:
        for index, (direction, message) in enumerate(read_capture.records(source.read())):
            number = int.from_bytes(message[4:8], "big")
            if direction == 2:
                if number in GATES:     # kept without data, to wait here
                    file.write(RECORD.pack(index, 0, number, 0))
                continue
            tick = int.from_bytes(message[8:12], "big") if number == HEARTBEAT else 0
            try:
                status, data = "no PC message", codec.to_pc(adjust(message))
            except (ValueError, struct.error) as error:
                status, data = str(error), None
            if data is not None:
                kept += 1
                file.write(RECORD.pack(index, tick, number, len(data)) + data)
            else:
                lost[codec.ps3[number][1] if number in codec.ps3 else number, status] += 1
    print(f"{kept} messages kept")
    for (name, status), count in lost.most_common():
        print(f"{count:6} left out: {name}: {status}")


def load(paths):
    rows = []
    for path in paths:
        with open(path, "rb") as file:
            data, at = file.read(), 0
        while at < len(data):
            index, tick, number, size = RECORD.unpack_from(data, at)
            at += RECORD.size
            rows.append((index, tick, number, data[at:at + size]))
            at += size
    return sorted(rows)


def schedule(rows):
    """Seconds from the start for each row, spread evenly between heartbeats."""
    beats = [(i, row[1]) for i, row in enumerate(rows) if row[2] == HEARTBEAT]
    times, clock = [0.0] * len(rows), 0.0
    for (i, tick), (j, later) in zip(beats, beats[1:]):
        step = (later - tick) / TICKS
        step = min(step, LONGEST_STEP) if step > 0 else 0
        for k in range(i, j):
            times[k] = clock + step * (k - i) / (j - i)
        clock += step
    for k in range(beats[-1][0] if beats else 0, len(rows)):
        times[k] = clock
    return times


def packet(message):
    """One message in a packet: a big-endian size that counts itself, then the message."""
    return struct.pack(">I", len(message) + 4) + message


def pc_number(body):
    """The first nine bits: eight high bits, then one low bit in the next byte."""
    return body[0] << 1 | body[1] & 1


class Client:
    def __init__(self, sock):
        self.sock, self.waiting, self.seen = sock, b"", Counter()

    def read(self, seconds):
        """Return the first message number of each packet that arrives in this time."""
        self.sock.settimeout(max(seconds, 0.0001))
        try:
            data = self.sock.recv(65536)
        except (TimeoutError, BlockingIOError):
            return []
        if not data:
            raise ConnectionError("the client closed the connection")
        self.waiting += data
        numbers = []
        while len(self.waiting) >= 4:
            size = int.from_bytes(self.waiting[:4], "big")
            if not 6 <= size <= 0x8000:
                raise ConnectionError(f"bad packet size {size}")
            if len(self.waiting) < size:
                break
            body, self.waiting = self.waiting[4:size], self.waiting[size:]
            number = pc_number(body)
            numbers.append(number)
            if not self.seen[number]:
                print(f"  client sent {number} for the first time: {body[:80].hex()}", flush=True)
            self.seen[number] += 1
        return numbers


def play(sock, rows):
    client = Client(sock)
    while JOIN not in client.read(1):
        pass
    print("client joined, sending the recording", flush=True)
    start, shown, waited = time.monotonic(), set(), 0.0
    for (index, _, number, data), due in zip(rows, schedule(rows)):
        while (left := start + waited + due - time.monotonic()) > 0:
            client.read(left)
        if number in GATES:
            before, answer = time.monotonic(), GATES[number]
            while not client.seen[answer] and time.monotonic() < before + GATE_SECONDS:
                client.read(0.5)
            waited += time.monotonic() - before
            state = "arrived" if client.seen[answer] else "did not arrive, going on"
            print(f"  record {index}: client message {answer} {state}", flush=True)
            continue
        sock.settimeout(10)
        sock.sendall(packet(data))
        if number not in shown:
            shown.add(number)
            print(f"  {time.monotonic() - start:7.2f}s record {index}: first PS3 message {number}", flush=True)
    print("recording finished", flush=True)
    while True:
        client.read(1)


def serve(paths):
    rows = load(paths)
    print(f"{len(rows)} messages ready, {schedule(rows)[-1]:.0f} seconds long, waiting on 127.0.0.1:{PORT}", flush=True)
    with socket.create_server(("127.0.0.1", PORT)) as server:
        while True:
            sock, _ = server.accept()
            print("client connected", flush=True)
            with sock:
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                try:
                    play(sock, rows)
                except OSError as error:
                    print(f"disconnected: {error}", flush=True)


if __name__ == "__main__":
    args = sys.argv[1:]
    if len(args) == 4 and args[0] == "make":
        make(*args[1:])
    elif len(args) > 1 and args[0] == "serve":
        serve(args[1:])
    else:
        sys.exit(__doc__)
