"""The online service that the PC v1 client wants before it plays, for this computer only.

    login_server.py [HERO.json]

It accepts any name and password, shows one hero and sends "Start Game" to
127.0.0.1:6112, where bridge.py listens. bridge.py starts it by itself and fills
HERO.json with the PS3 game's hero. There is no encryption, so use it only with
the patched copy from setup_login.py.

The client speaks protocol buffers. A packet is a big-endian u16 header size, the
header, and the body. Both sides name their services by hash when they connect.
"""
import json
import socket
import struct
import sys
import threading
import time
from pathlib import Path

from ids import gbid

PORT, GAME_PORT = 1119, 6112
REPLY = 0xFE                            # service number that marks an answer
ACCOUNT, GAME_ACCOUNT, HERO, GAME = (kind << 56 for kind in (1, 2, 3, 6))
CLASSES = ("DemonHunter", "Barbarian", "Wizard", "WitchDoctor", "Monk")     # in the games' order
UNKNOWN_HERO = {"name": "Hero", "class": 1, "level": 1, "flags": 0}
DIFFICULTIES = 4
FEMALE = 2                              # in the hero's flags
FACTORY = 0xC5BF45FFFFFFFFFF            # the client sends back one of those it was offered
NOTHING, WORN = -1, 8


# --- protocol buffers: a message is a list of (field number, value) ---
class Fixed32(int):
    pass


class Fixed64(int):
    pass


def signed(value):
    """The sint32 form."""
    return value << 1 ^ value >> 31


def varint(value):
    value &= 0xFFFFFFFFFFFFFFFF
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    return bytes(out + bytes([value]))


def encode(fields):
    out = bytearray()
    for number, value in fields:
        if isinstance(value, Fixed32):
            out += varint(number << 3 | 5) + struct.pack("<I", value & 0xFFFFFFFF)
        elif isinstance(value, float):
            out += varint(number << 3 | 5) + struct.pack("<f", value)
        elif isinstance(value, Fixed64):
            out += varint(number << 3 | 1) + struct.pack("<Q", value)
        elif isinstance(value, int):
            out += varint(number << 3) + varint(value)
        else:
            if isinstance(value, str):
                value = value.encode()
            elif isinstance(value, list):
                value = encode(value)
            out += varint(number << 3 | 2) + varint(len(value)) + value
    return bytes(out)


def decode(data):
    """{field number: [values]}, with everything that has a length as bytes."""
    out, at = {}, 0

    def number():
        nonlocal at
        value = shift = 0
        while True:
            byte = data[at]
            at += 1
            value |= (byte & 127) << shift
            shift += 7
            if byte < 128:
                return value

    while at < len(data):
        key = number()
        kind = key & 7
        if kind == 0:
            value = number()
        elif kind in (1, 5):
            size = 8 if kind == 1 else 4
            value = int.from_bytes(data[at:at + size], "little")
            at += size
        elif kind == 2:
            size = number()
            value = data[at:at + size]
            if len(value) != size:
                raise ValueError("cut off")
            at += size
        else:
            raise ValueError(f"field type {kind}")
        out.setdefault(key >> 3, []).append(value)
    return out


def service_hash(name):
    value = 0x811C9DC5                  # FNV-1a
    for byte in ("bnet.protocol." + name).encode():
        value = (value ^ byte) * 0x1000193 & 0xFFFFFFFF
    return value


# --- pieces of messages ---
def entity(kind, low=1):
    return [(1, Fixed64(kind)), (2, Fixed64(low))]


def attribute(name, field, value):
    """field: which kind of value (3 int, 5 text, 7 message, 9 unsigned), or None for no value."""
    return [(1, name), (2, [(field, value)] if field else [])]


def custom(message):
    return [(1, attribute("CustomMessage", 7, encode(message)))]


BANNER = [(field, 0) for field in range(1, 11)]


def progress(hero):
    """Act, difficulty, quest and step. Without a quest, the client's menu offers to start the first one."""
    difficulty = hero.get("difficulty", 0)
    return (hero.get("act", 0), difficulty if 0 <= difficulty < DIFFICULTIES else 0,
            hero.get("quest", NOTHING), hero.get("step", NOTHING))


def worn(hero):
    """Head, chest, feet, hands, two weapons, shoulders, legs: each an item, a dye, an effect and its level."""
    gear = hero.get("gear", ())
    if len(gear) != WORN:
        gear = [(NOTHING, 0, 0, 0)] * WORN
    return [(1, [(1, Fixed32(item)), (2, signed(dye)), (3, signed(effect)), (4, signed(level))])
            for item, dye, effect, level in gear]


def hero_digest(hero):
    act, difficulty, quest, step = progress(hero)
    return [(1, 902), (2, [(1, HERO), (2, 1)]), (3, hero["name"]),
            (4, Fixed32(gbid(CLASSES[hero["class"]]))), (5, signed(hero["level"])), (6, hero["flags"]),
            (7, worn(hero)),
            (9, signed(act)), (10, signed(act)), (11, signed(difficulty)), (12, signed(difficulty)),
            (13, Fixed32(quest)), (14, signed(step)), (15, 0)]


# --- the service ---
class Login:
    """One client's connection."""
    def __init__(self, sock, hero, say):
        self.sock, self.hero, self.say = sock, hero, say
        self.services, self.theirs, self.token = {0: "connection.ConnectionService"}, {}, 0
        self.channel = 0                # the client's number for its party

    # Requests by service and method number. What is not here gets no answer, and the client accepts that.
    KNOWN = ("connection.ConnectionService", "account.AccountService", "achievements.AchievementsService",
             "authentication.AuthenticationServer",
             "channel_invitation.ChannelInvitationService", "channel.Channel", "channel.ChannelOwner", "exchange.ExchangeService",
             "friends.FriendsService", "game_master.GameMaster", "game_utilities.GameUtilities",
             "presence.PresenceService", "user_manager.UserManagerService")
    NAMES = {service_hash(name): name for name in KNOWN}

    def run(self):
        with self.sock, self.sock.makefile("rb") as file:
            while head := file.read(2):
                header = decode(file.read(int.from_bytes(head, "big")))
                body = decode(file.read(header.get(5, [0])[0]))
                service, method = header[1][0], header.get(2, [0])[0]
                if service == REPLY:
                    continue
                name = self.services.get(service, f"service {service}")
                handler = HANDLERS.get((name, method))
                if handler:
                    handler(self, body, header[3][0])
                elif (name, method) != KEEP_ALIVE:
                    self.say(f"login: no answer for {name} {method}")

    def send(self, header, message):
        body = encode(message)
        header = encode(header + [(5, len(body))])
        self.sock.sendall(len(header).to_bytes(2, "big") + header + body)

    def answer(self, token, message=()):
        self.send([(1, REPLY), (2, 0), (3, token), (4, 0)], message)

    def notify(self, service, method, message, object_id=0):
        number = self.theirs.get(service_hash(service))
        if number is None:
            self.say(f"login: the client has no {service}")
            return
        self.send([(1, number), (2, method), (3, self.token), (4, object_id)], message)
        self.token += 1

    # --- requests ---
    def connect(self, body, token):
        now = int(time.time())
        ours = [(1, 0), (2, now)]
        answer = [(1, ours), (2, body[1][0] if 1 in body else [(1, 1), (2, now)])]
        if 2 in body:
            wanted = decode(body[2][0])
            numbers = []
            for hash_ in unpack_fixed32(wanted.get(1, ())):
                numbers.append(len(self.services))
                self.services[numbers[-1]] = self.NAMES.get(hash_, f"service {hash_:08X}")
            for service in map(decode, wanted.get(2, ())):
                self.theirs[service[1][0]] = service[2][0]
            answer += [(3, 0), (4, [(1, number) for number in numbers])]
        self.answer(token, answer)

    def logon(self, _, token):
        self.answer(token)
        self.notify("authentication.AuthenticationClient", 5,
                    [(1, 0), (2, entity(ACCOUNT)), (3, entity(GAME_ACCOUNT))])
        self.say("login: the PC game logged in")

    def nothing(self, _, token):
        self.answer(token)

    def achievements(self, _, token):
        self.answer(token, [(1, [])])   # a snapshot without any

    def licenses(self, _, token):
        self.answer(token, [(1, [(1, number)]) for number in (111, 227, 168)])      # 168: the full game

    def friends(self, _, token):
        self.answer(token, [(1, 127), (2, 127), (3, 127),
                            (4, [(1, 1), (2, "battle_tag_friend")]), (4, [(1, 2), (2, "real_id_friend")])])

    def system_time(self, _, token):
        self.answer(token, [(1, int(time.time() * 1000000))])

    def presence(self, body, token):
        self.answer(token)
        kind, name = decode(body[2][0])[1][0], self.hero()["name"]
        d3, bnet = 0x4433, 0x424E       # "D3", "BN"
        if kind == ACCOUNT:
            fields = [(d3, 1, 1, 0, 5, name), (d3, 1, 2, 0, 7, encode(entity(GAME_ACCOUNT))),
                      (d3, 1, 3, GAME_ACCOUNT, 10, entity(GAME_ACCOUNT)), (d3, 1, 4, 0, 5, name + "#1"),
                      (d3, 1, 6, 0, 3, 0)]
        elif kind == GAME_ACCOUNT:
            fields = [(d3, 2, 1, 0, 7, encode(BANNER)), (d3, 2, 2, 0, 10, entity(HERO)), (bnet, 2, 1, 0, 2, 0),
                      (bnet, 2, 4, 0, 3, 0), (bnet, 2, 5, 0, 5, name + "#1"),
                      (bnet, 2, 7, 0, 7, encode(entity(ACCOUNT)))]
        else:
            return
        changes = [(2, [(1, [(1, [(1, program), (2, group), (3, field), (4, index)]), (2, [(sort, value)])]), (2, 0)])
                   for program, group, field, index, sort, value in fields]
        state = [(101, [(1, body[2][0])] + changes)]
        self.notify("channel.ChannelSubscriber", 1, [(3, state)], body[3][0])

    def create_channel(self, body, token):
        channel = entity(GAME)
        self.channel = body.get(5, [0])[0]
        self.answer(token, [(1, 1), (2, channel)])
        member = [(1, [(2, entity(GAME_ACCOUNT))]), (2, [(2, 1), (2, 2), (3, 0xFBFF)])]
        self.notify("channel.ChannelSubscriber", 1, [(1, member), (2, member), (3, [(101, [(1, channel)])])],
                    self.channel)

    def change_channel(self, body, token):
        """The party's settings. The client uses them once it hears of the change."""
        self.answer(token)
        self.notify("channel.ChannelSubscriber", 6, [(1, entity(GAME_ACCOUNT)), (2, body[2][0])], self.channel)

    def change_member(self, body, token):
        self.answer(token)
        changes = [(field, value) for field in (2, 3) for value in body.get(field, ())]
        self.notify("channel.ChannelSubscriber", 7, [(1, entity(GAME_ACCOUNT)), *changes], self.channel)

    def join_channel(self, _, token):
        self.answer(token, [(1, 2)])

    def client_request(self, body, token):
        """The game's own requests, in attributes: which one is in the second."""
        values = [decode(decode(raw)[2][0]) for raw in body[1]]
        wanted, hero = values[1].get(3, [0])[0], [(1, hero_digest(self.hero()))]
        account = [(1, 107), (2, [(1, HERO), (2, 1)]), (3, BANNER), (4, 2), (5, 0)]
        answers = {
            0: hero,
            6: [(1, [(1, 1)]), (2, hero), (3, account), (4, 1), (5, 100000)],       # after logging in
            8: [],                      # hero settings
            15: [(1, 44)],              # account preferences: only their version
        }
        self.answer(token, custom(answers[wanted]) if wanted in answers else ())

    def factories(self, _, token):
        """The kinds of games on offer. The client starts none of a difficulty that is not there."""
        idle = [(1, 0.0), (2, 4267296.0), (3, 1000)] + [(field, 0) for field in range(4, 9)]
        out = []
        kinds = [(difficulty, group) for difficulty in range(progress(self.hero())[1] + 1) for group in range(3)]
        for number, (difficulty, group) in enumerate(kinds):
            about = [("min_players", 3, 2), ("max_players", 3, 4), ("num_teams", 3, 1), ("version", 5, "1.0.8"),
                     ("PlayerGroup", 3, group), ("GameType", 3, 1), ("Game.CurrentQuest", None, None),
                     ("DifficultyLevel", 3, difficulty)]
            out.append((1, [(1, Fixed64(FACTORY - number))] + [(3, attribute(*a)) for a in about] + [(4, idle)]))
        self.answer(token, out + [(2, len(out))])

    def find_game(self, body, token):
        """The answer to Start Game: where to connect."""
        factory = Fixed64(body.get(2, [FACTORY])[0])
        self.answer(token, [(1, Fixed64(1)), (2, factory)])
        game = [(1, signed(1)), (2, 0)]
        where = [(1, entity(GAME_ACCOUNT)), (2, "127.0.0.1"), (3, GAME_PORT), (4, bytes(range(1, 11))),
                 (5, attribute("SGameId", 3, 1)), (5, attribute("GameCreateParams", 7, encode(game)))]
        self.notify("notification.NotificationListener", 1,
                    [(2, entity(GAME_ACCOUNT)), (3, "GAME_ENTRY"),
                     (4, attribute("connection_info", 7, encode(where))),
                     (4, attribute("game_handle", 7, encode([(1, factory), (2, entity(GAME))]))),
                     (4, attribute("game_request_id", 9, 1))])
        self.say("login: the PC game starts a game")


KEEP_ALIVE = ("connection.ConnectionService", 5)
HANDLERS = {
    ("connection.ConnectionService", 1): Login.connect,
    ("authentication.AuthenticationServer", 1): Login.logon,
    ("authentication.AuthenticationServer", 4): Login.nothing,
    ("account.AccountService", 32): Login.licenses,
    ("achievements.AchievementsService", 1): Login.nothing,         # progress is not kept
    ("achievements.AchievementsService", 2): Login.achievements,
    ("achievements.AchievementsService", 3): Login.achievements,
    ("achievements.AchievementsService", 4): Login.nothing,
    ("achievements.AchievementsService", 6): Login.nothing,
    ("friends.FriendsService", 1): Login.friends,
    ("user_manager.UserManagerService", 1): Login.nothing,
    ("channel_invitation.ChannelInvitationService", 1): Login.nothing,
    ("exchange.ExchangeService", 38): Login.system_time,
    ("presence.PresenceService", 1): Login.presence,
    ("presence.PresenceService", 3): Login.nothing,
    ("channel.Channel", 4): Login.change_channel,
    ("channel.Channel", 5): Login.change_member,
    ("channel.ChannelOwner", 4): Login.nothing,                     # no chat channels
    ("channel.ChannelOwner", 2): Login.create_channel,
    ("channel.ChannelOwner", 3): Login.join_channel,
    ("game_utilities.GameUtilities", 1): Login.client_request,
    ("game_master.GameMaster", 2): Login.factories,
    ("game_master.GameMaster", 3): Login.find_game,
}


def unpack_fixed32(values):
    """Repeated fixed32, packed or one by one."""
    for value in values:
        yield from [value] if isinstance(value, int) else (v for v, in struct.iter_unpack("<I", value))


def read_hero(path):
    try:
        return UNKNOWN_HERO | json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, TypeError, ValueError):
        return UNKNOWN_HERO


def start(hero, say=print, port=PORT):
    """Serve from other threads. hero() gives the hero to show. Returns the listening socket."""
    server = socket.create_server(("127.0.0.1", port))

    def serve(sock):
        try:
            Login(sock, hero, say).run()
        except (OSError, ValueError, LookupError) as error:
            say(f"login: connection ended: {error!r}")

    def accept():
        while True:
            try:
                sock, _ = server.accept()
            except OSError:
                return
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=serve, args=(sock,), daemon=True).start()

    threading.Thread(target=accept, daemon=True).start()
    return server


if __name__ == "__main__":
    file = sys.argv[1] if len(sys.argv) > 1 else None
    start(lambda: read_hero(file))
    print(f"login server on 127.0.0.1:{PORT}", flush=True)
    while True:
        time.sleep(3600)
