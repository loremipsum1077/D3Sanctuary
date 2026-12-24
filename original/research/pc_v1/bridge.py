"""Play the PS3 game's server with the PC v1 client, live.

    bridge.py TABLES [RECORDING] [--level N]

TABLES is the file from "codec.py make". RPCS3 must run the game with the patch
from tools/bridge_patch.py and have its IPC server (PINE) on. The bridge reads
the server's messages from the emulator's memory, converts them and sends them
to the PC client on 127.0.0.1:6112, and does the opposite with the client's
messages. It also starts the login server that the client needs, login_server.py. While the PC client plays, what the console client asks for is dropped.

Everything since the start of the game is kept, so the PC client may join before
the game is loaded in RPCS3 or after. RECORDING, if given, gets a copy of all
messages for study. It holds game data: keep it out of the repository.

--level N raises the hero to that level, up to 60, once the PC game has control. The
PS3 game saves it, so use it on a copy of the save. It needs the patch "Server calls":
see mods.py.
"""
import json
import socket
import struct
import sys
import time
from collections import Counter
from pathlib import Path
from types import SimpleNamespace

import codec
import login_server
from potion import Potions
from replay import JOIN, PORT, adjust, packet, pc_number

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
try:
    import bridge_patch as guest  # noqa: E402
    import mods  # noqa: E402
except ModuleNotFoundError:     # only RPCS3 needs them. native_bridge.py needs just these numbers
    guest, mods = SimpleNamespace(SERVER=1, CLIENT=2, BEFORE_GAME=3, SLOT=0x800), None

PINE_PORT = 28012
READ_64, WRITE_8, WRITE_32, WRITE_64 = 3, 4, 6, 7
READ_AT_ONCE = 1 << 18
IDLE = 0.002                    # seconds between two looks at the emulator

# PS3 message numbers
ESTABLISHED, QUIT = 37, 3
FINISHED_SETUP, LOAD_COMPLETE = 40, 301
LEAVE_GAME, LOGOUT_TIMER, LOGOUT_NOW, LOGOUT_CANCEL = 14, 23, 25, 26
GAME_END, PAUSE, SOFT_PAUSE = 308, 317, 369
# The console client loads the same places, so its own reports are the ones that count.
LOADING = {FINISHED_SETUP, LOAD_COMPLETE}
CONSOLE_KEEPS = LOADING | {LEAVE_GAME, LOGOUT_TIMER, LOGOUT_NOW, LOGOUT_CANCEL, GAME_END, PAUSE, SOFT_PAUSE}
# The console client logs out by itself. A second logout can come after the end of the game,
# and the PS3 game stops when it has to send a message then.
NOT_FORWARDED = LOADING | {LOGOUT_NOW, 11, 12, 13}      # and the ways to join
GATE_SECONDS = 60
# The console server describes quests and map markers before the first world. In the first
# live try the PC client then crashed in its interface while it entered that world, with a
# quest that had two goals, the second one sent first. So these wait until it has loaded.
QUEST_COUNTER = 155
AFTER_LOADING = {153, 154, QUEST_COUNTER, 239}
NEW_PLAYER, PLAYER_LEVEL = 41, 157
# A client that joins late gets everything at once, while a real server has pauses. So the first
# world waits until the client has reported its setup, and a little longer. (The crashes in the
# interface at that point came from the tutorial message, see tutorials_seen in convert.py.)
FIRST_WORLD = {44, 48}          # enter world, reveal world
SETTLE_SECONDS, SETUP_SECONDS = 1.0, 10
SENT = 5                        # source number in recordings: sent to the PC client


class PineError(ConnectionError):
    pass


class Pine:
    """RPCS3's IPC server: little-endian requests that read and write the console's memory."""
    def __init__(self, port=PINE_PORT):
        self.sock = socket.create_connection(("127.0.0.1", port), 5)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        self.sock.close()

    def ask(self, commands, size):
        self.sock.sendall(struct.pack("<I", len(commands) + 4) + commands)
        length = struct.unpack("<I", self.take(4))[0] - 4
        answer = self.take(length)
        if answer[:1] != b"\0" or len(answer) != 1 + size:
            raise PineError("the game's memory is not there yet")
        return answer[1:]

    def take(self, size):
        data = b""
        while len(data) < size:
            part = self.sock.recv(size - len(data))
            if not part:
                raise PineError("RPCS3 closed the connection")
            data += part
        return data

    def read(self, address, size):
        first, end = address & ~7, address + size + 7 & ~7
        out = bytearray()
        for start in range(first, end, READ_AT_ONCE):
            places = range(start, min(start + READ_AT_ONCE, end), 8)
            asked = b"".join(struct.pack("<BI", READ_64, at) for at in places)
            values = struct.unpack(f"<{len(places)}Q", self.ask(asked, 8 * len(places)))
            out += struct.pack(f">{len(places)}Q", *values)
        return bytes(out[address - first:address - first + size])

    def write(self, address, data):
        """In order: a later write is never seen before an earlier one."""
        commands, at = [], 0
        while at < len(data):
            left = len(data) - at
            if (address + at) % 8 == 0 and left >= 8:
                size, code, form = 8, WRITE_64, ">Q"
            elif (address + at) % 4 == 0 and left >= 4:
                size, code, form = 4, WRITE_32, ">I"
            else:
                size, code, form = 1, WRITE_8, ">B"
            value, = struct.unpack_from(form, data, at)
            commands.append(struct.pack("<BI" + form[1], code, address + at, value))
            at += size
        self.ask(b"".join(commands), 0)


class Game:
    """The block of memory that the patch shares with us."""
    def __init__(self, pine):
        self.pine, self.at, self.put, self.skipped = pine, 0, None, 0

    def close(self):
        self.pine.close()

    def word(self, offset):
        return int.from_bytes(self.pine.read(guest.BLOCK + offset, 4), "big")

    def start(self):
        """Clear what an earlier bridge asked for."""
        self.pine.write(guest.BLOCK + guest.DROP, bytes(guest.NUMBERS))
        self.put = self.word(guest.TAKEN)
        self.pine.write(guest.BLOCK + guest.PUT, struct.pack(">I", self.put))

    def drop(self, numbers):
        self.pine.write(guest.BLOCK + guest.DROP, bytes(n in numbers for n in range(guest.NUMBERS)))

    def records(self):
        """New messages as (direction, message)."""
        head = self.pine.read(guest.BLOCK, 0x20)
        written, skipped, count = (int.from_bytes(head[at:at + 4], "big")
                                   for at in (guest.WRITTEN, guest.SKIPPED, guest.SKIPPED + 4))
        if skipped > self.skipped:
            print(f"  left out a broken physics contact ({count} points), {skipped} so far", flush=True)
            self.skipped = skipped
        if written < self.at:
            raise PineError("the game was started again")
        if written - self.at > guest.LOG_SIZE:
            print(f"  {written - self.at} bytes of messages were missed", flush=True)
            self.at = written       # a record boundary, though maybe still being written
        out = []
        while self.at < written:
            start = self.at % guest.LOG_SIZE
            size = min(written - self.at, guest.LOG_SIZE - start + guest.SPARE, READ_AT_ONCE)
            data, used = self.pine.read(guest.BLOCK + guest.LOG + start, size), 0
            while used + 8 <= size:
                if start + used >= guest.LOG_SIZE:
                    break
                position, info = struct.unpack_from(">II", data, used)
                length = info & 0xFFFF
                if position != self.at + used | 1:
                    self.at += used
                    return out      # this one is still being written
                if used + 8 + length > size:
                    break
                out.append((info >> 16, data[used + 8:used + 8 + length]))
                used += length + 15 & ~7
            if not used:
                return out
            self.at += used
        return out

    def send(self, messages):
        """Put messages in the inbox. Returns those that did not fit."""
        if not messages:
            return messages
        room = guest.SLOTS - (self.put - self.word(guest.TAKEN))
        for raw in messages[:room]:
            slot = guest.INBOX + self.put % guest.SLOTS * guest.SLOT
            self.pine.write(guest.BLOCK + slot, raw + bytes(-len(raw) % 8))
            self.put += 1
        self.pine.write(guest.BLOCK + guest.PUT, struct.pack(">I", self.put))
        return messages[room:]


class Client:
    """The PC game's connection."""
    def __init__(self, sock):
        sock.setblocking(False)
        self.sock, self.incoming, self.outgoing = sock, bytearray(), bytearray()
        self.joined, self.sent = False, 0
        self.loaded, self.passed = set(), set()     # LOADING numbers reported, and waited for
        self.gate_since, self.held = None, []
        self.setup_at = self.world_since = None
        self.has_world = False

    def messages(self):
        try:
            while True:
                data = self.sock.recv(65536)
                if not data:
                    raise ConnectionError("the PC game closed the connection")
                self.incoming += data
        except BlockingIOError:
            pass
        return self.packets()

    def packets(self):
        """The complete packets of what has arrived."""
        out = []
        while len(self.incoming) >= 4:
            size = int.from_bytes(self.incoming[:4], "big")
            if not 6 <= size <= 0x8000:
                raise ConnectionError(f"bad packet size {size}")
            if len(self.incoming) < size:
                break
            out.append(bytes(self.incoming[4:size]))
            del self.incoming[:size]
        return out

    def flush(self):
        if self.outgoing:
            try:
                del self.outgoing[:self.sock.send(self.outgoing)]
            except BlockingIOError:
                pass


def goals_in_order(messages):
    """Sort each run of quest counters by goal number, keeping everything else in place."""
    out, run = [], []
    for raw in messages + [None]:
        if raw is not None and int.from_bytes(raw[4:8], "big") == QUEST_COUNTER:
            run.append(raw)
            continue
        out += sorted(run, key=lambda r: r[20:24])
        run = []
        if raw is not None:
            out.append(raw)
    return out


class Bridge:
    not_forwarded = NOT_FORWARDED

    def __init__(self, tables, recording=None, port=PORT, pine_port=PINE_PORT, login_port=login_server.PORT,
                 to_run=()):
        self.to_run, self.runner, self.level = to_run, None, None   # mods, and the hero's level
        self.hero_file = Path(tables).with_name("hero.json")     # the last hero, for the login screen
        self.codec, self.recording, self.pine_port = codec.Codec(tables), recording, pine_port
        self.server = socket.create_server(("127.0.0.1", port))
        self.server.setblocking(False)
        self.game = self.client = None
        self.potions = Potions()
        self.session = None         # everything since the game began: (PC message, original) or a LOADING number
        self.console_loaded, self.controller = False, 0
        self.live, self.waiting = False, []
        self.problems, self.next_try, self.shown = Counter(), 0.0, None
        self.login = self.start_login(login_port)
        self.commands = {n for n, (_, name, _, _) in self.codec.ps3.items() if name and "CMSG" in name}

    # --- small things ---
    def say(self, text):
        print(time.strftime("%H:%M:%S"), text, flush=True)

    def state(self, text):
        if text != self.shown:
            self.shown = text
            self.say(text)

    def problem(self, text):
        self.problems[text] += 1
        if self.problems[text] == 1:
            self.say("  problem: " + text)

    def record(self, source, data):
        if self.recording:
            self.recording.write(struct.pack("<dBI", time.time(), source, len(data)) + data)

    # --- the login server ---
    def start_login(self, port):
        try:
            return login_server.start(self.hero_shown, self.say, port)
        except OSError:
            self.say(f"port {port} is in use: the PC game logs in to the server that is there")
            return None

    def hero_shown(self):
        """The hero for the PC game's menu, with the PC's ids. It quits when it shows an unknown item."""
        hero, items = login_server.read_hero(self.hero_file), self.codec.ids_to_pc["gbid"]
        if "gear" in hero:
            hero["gear"] = [[items.get(item & 0xFFFFFFFF, item), *look] for item, *look in hero["gear"]]
        return hero

    def remember_hero(self, raw):
        """SMSG_NEW_PLAYER names the hero that the PS3 game loaded."""
        name = raw[48:97].split(b"\0")[0].decode("utf-8", "replace")
        kind, _, level = struct.unpack_from(">iII", raw, 104)
        self.level = level
        flags, = struct.unpack_from(">I", raw, 132)
        if name and 0 <= kind < len(login_server.CLASSES):
            hero = {"name": name, "class": kind, "level": level, "flags": flags & login_server.FEMALE}
            self.hero_file.write_text(json.dumps(hero), encoding="utf-8")

    # --- the emulator ---
    def connect(self):
        if time.monotonic() < self.next_try:
            return
        self.next_try = time.monotonic() + 1
        pine = None
        try:
            pine = Pine(self.pine_port)
            game = Game(pine)
            game.start()
            self.game = game
            self.say("connected to RPCS3")
        except OSError:
            if pine:
                pine.close()
            self.state("waiting for the PS3 game in RPCS3")

    def lose_game(self, error):
        self.say(f"lost RPCS3: {error}")
        self.end_session()
        self.game.close()
        self.game, self.shown = None, None

    def release(self):
        """Give the console client its controls back."""
        self.waiting = []
        runner, self.runner = self.runner, None
        if runner:
            try:
                runner.cancel()
            except OSError:
                pass
        if self.live:
            self.live = False
            try:
                self.game.drop(())
            except OSError:         # the emulator is gone: noticed at the next step
                pass

    def end_session(self):
        self.session, self.console_loaded = None, False
        self.release()
        if self.client and self.client.sent:
            self.lose_client("the PS3 game ended")

    def new_game(self):
        self.end_session()
        self.session = []
        self.say("a game started in RPCS3")

    def from_game(self, direction, raw):
        self.record(direction, raw)
        number = int.from_bytes(raw[4:8], "big")
        if direction == guest.CLIENT:
            self.controller = int.from_bytes(raw[2:4], "big")
            if number in LOADING and self.session is not None:
                self.session.append(number)
                self.console_loaded |= number == LOAD_COMPLETE
            return
        if direction not in (guest.SERVER, guest.BEFORE_GAME):
            return
        if number == ESTABLISHED:
            self.new_game()
            self.potions = Potions()
        if self.session is None:
            return
        if number == NEW_PLAYER:
            self.remember_hero(raw)
        elif number == PLAYER_LEVEL and len(raw) >= 16 and raw[8:12] == bytes(4):     # the first player
            self.level = int.from_bytes(raw[12:16], "big")
        try:
            data = self.codec.to_pc(adjust(raw))
        except (ValueError, struct.error) as error:
            name = self.codec.ps3[number][1] if number in self.codec.ps3 else number
            self.problem(f"{name} left out: {error}")
            return
        if data is not None:
            self.session.append((data, raw))
        for extra in self.potions.hear(raw):
            if (data := self.codec.to_pc(extra)) is not None:
                self.session.append((data, extra))
        if number == QUIT:
            self.say("the game ended")
            self.deliver()
            self.console_loaded = False     # so that nothing more is passed on
            self.release()

    # --- the PC game ---
    def accept(self):
        try:
            sock, _ = self.server.accept()
        except BlockingIOError:
            return
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if self.client:
            self.lose_client("the PC game connected again")
        self.client = Client(sock)
        self.say("the PC game connected")

    def lose_client(self, reason):
        self.say(f"the PC game is gone: {reason}")
        self.client.sock.close()
        self.client = None
        if self.live:
            self.say("RPCS3 controls the hero again")
        self.release()

    def joined(self):
        self.say("the PC game joined" + ("" if self.session else ", now load your game in RPCS3"))

    def from_client(self, data):
        """One packet of the PC game. It can hold several messages: a walk and what to do on arrival."""
        self.record(0, data)
        if pc_number(data) == JOIN:
            self.client.joined = True
            self.joined()
            return
        number = pc_number(data)
        try:
            for number, fields in self.codec.split(data):
                self.client_message(number, fields)
        except (ValueError, struct.error) as error:
            self.problem(f"PC message {number}, or the one after it, left out: {error}")

    def client_message(self, number, fields):
        ours = self.codec.back.get(number)
        if ours in LOADING:
            self.client.loaded.add(ours)
            if ours == FINISHED_SETUP:
                self.client.setup_at = self.client.setup_at or time.monotonic()
            self.say(f"the PC game reports {self.codec.ps3[ours][1].strip()}")
        if ours in self.not_forwarded or not self.live:
            return
        if fields is None:
            self.problem(f"PC message {number} does not exist on the PS3")
            return
        try:
            raw = self.codec.structure(number, fields, self.controller)
        except (ValueError, struct.error) as error:
            self.problem(f"PC message {number} left out: {error}")
            return
        if len(raw) > guest.SLOT:
            self.problem(f"PC message {number} is too long")
        else:
            self.waiting.append(raw)

    def queue(self, data):
        self.record(SENT, data)
        self.client.outgoing += packet(data)

    def world_must_wait(self):
        client, now = self.client, time.monotonic()
        client.world_since = client.world_since or now
        if client.setup_at is None:
            client.has_world = now >= client.world_since + SETUP_SECONDS
            if client.has_world:
                self.problem("the PC game did not report its setup")
        else:
            client.has_world = now >= client.setup_at + SETTLE_SECONDS
        return not client.has_world

    def deliver(self):
        """Send what the PC game has not had. Wait for it where the console client had to load."""
        client = self.client
        if not client or not client.joined or self.session is None:
            return
        while client.sent < len(self.session):
            item = self.session[client.sent]
            if isinstance(item, int):
                now = time.monotonic()
                client.gate_since = client.gate_since or now
                if item not in client.loaded | client.passed:
                    if now < client.gate_since + GATE_SECONDS:
                        break
                    self.problem(f"the PC game did not report {self.codec.ps3[item][1]}")
                client.gate_since = None
                client.passed.add(item)     # only the first time
                if item == LOAD_COMPLETE:
                    for raw in goals_in_order(client.held):
                        self.queue(self.codec.to_pc(raw))
                    client.held = []
            elif self.codec.back[pc_number(item[0])] in AFTER_LOADING and LOAD_COMPLETE not in client.passed:
                client.held.append(item[1])
            else:
                if (not client.has_world and self.codec.back[pc_number(item[0])] in FIRST_WORLD
                        and self.world_must_wait()):
                    break
                self.queue(item[0])
            client.sent += 1
        client.flush()
        caught_up = client.sent == len(self.session) and not client.outgoing
        if caught_up and self.console_loaded and not self.live:
            self.live = True
            self.game.drop(self.commands - CONSOLE_KEEPS)
            self.say("LIVE: the PC game controls the hero")
            self.start_mods()

    def start_mods(self):
        if self.to_run:
            try:
                self.runner = mods.Runner(self, self.to_run)
            except PineError:
                self.say('  mods not started: turn on the patch "Server calls" in RPCS3')

    # --- all together ---
    def step(self):
        self.accept()
        if self.game is None:
            self.connect()
        try:
            if self.game:
                for direction, raw in self.game.records():
                    self.from_game(direction, raw)
        except OSError as error:
            self.lose_game(error)
        try:
            if self.client:
                for data in self.client.messages():
                    self.from_client(data)
                self.deliver()
        except PineError as error:
            self.lose_game(error)
        except OSError as error:
            self.lose_client(error)
        try:
            if self.game and self.waiting:
                self.waiting = self.game.send(self.waiting)
            if self.game and self.runner and not self.runner.step():
                self.runner = None
        except OSError as error:
            self.lose_game(error)

    def run(self):
        self.say("waiting for the PC game on 127.0.0.1")
        try:
            while True:
                self.step()
                time.sleep(IDLE)
        except KeyboardInterrupt:
            pass
        finally:
            self.close()
            if self.problems:
                self.say(f"problems: {dict(self.problems)}")

    def close(self):
        self.release()
        self.server.close()
        if self.login:
            self.login.close()
        if self.client:
            self.client.sock.close()
        if self.game:
            self.game.close()


def main(arguments):
    to_run = []
    if "--level" in arguments:
        at = arguments.index("--level")
        try:
            to_run.append(mods.set_level(int(arguments[at + 1])))
        except (IndexError, ValueError) as error:
            sys.exit(f"--level: {error}")
        del arguments[at:at + 2]
    if len(arguments) not in (1, 2):
        sys.exit(__doc__)
    Bridge(arguments[0], open(arguments[1], "ab") if len(arguments) == 2 else None, to_run=to_run).run()


if __name__ == "__main__":
    main(sys.argv[1:])
