"""Play on the PS3 game's server with the PC v1 client, without RPCS3.

    native_bridge.py TABLES [RECORDING] [--hero FILE]

The server runs as native code and holds connection.hpp, which listens on 127.0.0.1:28013
and carries the server's own packets. This waits for the PC client on 127.0.0.1:6112, joins
the server for it and converts the messages both ways, by the same rules as bridge.py. It also
starts the login server that the client needs.

TABLES is the file from "codec.py make" and "packets.py add". It is only read. The hero for the
login screen is kept in hero.json next to it, or in FILE if that folder is read-only. See docs/native-connection.md.
"""
import argparse
import contextlib
import json
import socket
import struct
import time
from pathlib import Path

import bridge
import login_server
from bridge import ESTABLISHED, FINISHED_SETUP, LOAD_COMPLETE, QUIT, guest
from packets import LONGEST, Packets
from replay import PORT

SERVER_PORT = 28013             # DEFAULT_PORT in connection.hpp
CONNECT_SECONDS = 0.25
LEAVE_SECONDS = 10
JOIN_GAME, KEEPALIVE, PREFERENCES, SAVE = 13, 192, 296, 343
# What the console client sent in every recording: to join, for the first player (0xFF: none has
# joined yet), and its settings once the game is set up, which the PC client does not send.
# Only the language differs. It was 0 there, which plain structures allow, but packets do not.
ENGLISH = 2                     # 2 to 18, in the order of the names at 0xD440E0
JOIN = struct.pack(">HBxIIB3xI", 20, 0xFF, JOIN_GAME, ENGLISH, 0, 0)
SETTINGS = struct.pack(">HHII", 12, 0, PREFERENCES, 1)


class Server:
    """The PS3 server's packets, with the same use as bridge.Game."""
    def __init__(self, packets, port, problem):
        self.packets, self.problem = packets, problem
        self.incoming, self.outgoing = bytearray(), bytearray()
        self.ended = False
        self.sock = socket.create_connection(("127.0.0.1", port), CONNECT_SECONDS)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.setblocking(False)
        self.send([JOIN])

    def close(self):
        self.sock.close()

    def leave(self):
        """Say that nothing more will be sent. Then call gone() until it is true."""
        self.leave_until = time.monotonic() + LEAVE_SECONDS

    def gone(self):
        """Closing with something unread would make Windows throw away what the server has not
        read yet, such as the player's last messages. So read on until the server closes."""
        try:
            self.flush()
            if not self.outgoing:
                self.sock.shutdown(socket.SHUT_WR)
            while self.sock.recv(65536):
                pass
        except BlockingIOError:
            if time.monotonic() < self.leave_until:
                return False
        except OSError:
            pass
        self.close()
        return True

    def drop(self, numbers):
        """There is no console client whose messages could be dropped."""

    def records(self):
        """New messages as (direction, message)."""
        if self.ended:
            raise ConnectionError("it closed the connection")
        with contextlib.suppress(ConnectionError):      # noticed below, after what has arrived
            self.flush()
        try:
            while data := self.sock.recv(65536):
                self.incoming += data
            self.ended = True           # after what has arrived before
        except BlockingIOError:
            pass
        except OSError:
            self.ended = True
        out = []
        while len(self.incoming) >= 4:
            size = int.from_bytes(self.incoming[:4], "big")
            if not 6 <= size <= LONGEST:
                raise ConnectionError(f"bad packet size {size}")
            if len(self.incoming) < size:
                break
            try:
                out += [(guest.SERVER, raw) for raw in self.packets.split(bytes(self.incoming[4:size]))]
            except ValueError as error:
                raise ConnectionError(f"bad packet: {error}") from None
            del self.incoming[:size]
        return out

    def send(self, messages):
        for raw in messages:
            try:
                self.outgoing += self.packets.pack(raw)
            except ValueError as error:
                self.problem(f"PS3 message {int.from_bytes(raw[4:8], 'big')} left out: {error}")
        self.flush()
        return []

    def flush(self):
        try:
            while self.outgoing:
                del self.outgoing[:self.sock.send(self.outgoing)]
        except BlockingIOError:         # the rest goes with the next step
            pass


class NativeBridge(bridge.Bridge):
    not_forwarded = {11, 12, JOIN_GAME}         # joining is done here. Loading and leaving are the client's

    def __init__(self, tables, recording=None, port=PORT, server_port=SERVER_PORT, login_port=login_server.PORT,
                 hero_file=None):
        self.packets, self.server_port = Packets(tables), server_port
        self.over = False       # the game has ended, and the PC client has been told
        self.leaving = []       # connections to the server that the PC client has left
        super().__init__(tables, recording, port, None, login_port)
        self.hero_file = Path(hero_file) if hero_file else self.hero_file

    def remember_hero(self, raw):
        """Keep what the server does not tell: the saved quest, from play_native.py."""
        before = login_server.read_hero(self.hero_file)
        super().remember_hero(raw)
        now = login_server.read_hero(self.hero_file)
        if before["name"] == now["name"]:
            self.hero_file.write_text(json.dumps(before | now), encoding="utf-8")

    # --- the server ---
    def connect(self):
        if self.over or not (self.client and self.client.joined) or time.monotonic() < self.next_try:
            return
        self.next_try = time.monotonic() + 1
        try:
            self.game = Server(self.packets, self.server_port, self.problem)
        except OSError:
            self.state("waiting for the PS3 server")
            return
        self.session = []
        self.state("joining the PS3 server")

    def lose_game(self, error):
        self.say(f"left the PS3 server: {error}")
        self.release()
        self.game.close()
        self.game, self.shown = None, None
        if self.over:           # the client gets what is left and leaves by itself
            return
        self.session = None
        if self.client and self.client.sent:
            self.lose_client("the PS3 server is gone")

    def new_game(self):
        """The server ties the player to a game before it says so. Until then it drops
        a player who sends anything but the join message and signs of life."""
        self.live = True
        self.say("LIVE: the PC game has joined the PS3 server")

    def from_game(self, direction, raw):
        number = int.from_bytes(raw[4:8], "big")
        if number == SAVE:
            self.say("the native server handles hero saves in the session folder")
        if number == QUIT:
            self.over = True
        super().from_game(direction, raw)

    def step(self):
        super().step()
        self.leaving = [game for game in self.leaving if not game.gone()]

    def close(self):
        for game in self.leaving:
            game.close()
        super().close()

    # --- the PC game ---
    def accept(self):
        before = self.client
        super().accept()
        if self.client is not before:
            self.over, self.session = False, None

    def joined(self):
        self.say("the PC game wants to join")

    def lose_client(self, reason):
        if self.game:
            with contextlib.suppress(OSError):      # its last messages, sent as it closed
                for data in self.client.packets():
                    self.from_client(data)
                self.game.send(self.waiting)
        self.live = False
        if self.game:           # the server sees it and removes the player
            self.game.leave()
            self.leaving.append(self.game)
            self.game, self.shown = None, None
        self.session = None
        super().lose_client(reason)

    def client_message(self, number, fields):
        ours, loaded = self.codec.back.get(number), LOAD_COMPLETE in self.client.loaded
        if ours == KEEPALIVE and self.game and not self.live and not self.over:
            self.waiting.append(self.codec.structure(number, fields))
        super().client_message(number, fields)
        if not self.live:
            return
        if ours == FINISHED_SETUP:
            self.waiting.append(SETTINGS)
        elif ours == LOAD_COMPLETE and not loaded:
            self.session.append(LOAD_COMPLETE)      # lets go of what waits in deliver()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tables")
    parser.add_argument("recording", nargs="?")
    parser.add_argument("--hero", metavar="FILE")
    options = parser.parse_args()
    NativeBridge(options.tables, open(options.recording, "ab") if options.recording else None,
                 hero_file=options.hero).run()
