"""Changes for messages whose fields differ between the PS3 and PC games.

Each function takes the PS3 field list [(value, bits), ...] without the
message number and returns the PC list. Names come from the Switch source.
"""


def drop(count):
    """The PS3 added fields at the end."""
    return lambda f, raw: f[:-count]


def reveal_team(f, raw):
    # team, flags, colouring: the PS3 has one colouring more. Colouring is stored
    # plus one, so 0 is "none".
    team, flags, (colour, bits) = f
    return [team, flags, (colour if colour <= 2 else 0, bits)]


def reveal_scene(f, raw):
    # The PC scene has a combat music id after the music id; -1 is "none".
    return f[:15] + [(0xFFFFFFFF, 32)] + f[15:]


def trickle(f, raw):
    # The PC knows only the low six trickle flags. They follow the optional health
    # value and the four-bit type, and are the only eight-bit field.
    at = [i for i, (_, bits) in enumerate(f) if bits == 8]
    assert len(at) == 1
    f[at[0]] = f[at[0]][0] & 0x3F, 6
    return f


def follower(f, raw):
    # Class, dead or not, name and level, then the player's number. The PS3 has the
    # experience, four skills and six items before that number. The PC gets those with the
    # follower itself.
    return f[:4] + f[-1:]


def conversation_line(f, raw):
    # The speaker, nine participants, then the line. After three yes/no fields the PS3 has
    # a fourth: whether the player started the conversation.
    return f[:15] + f[16:]


def new_player(f, raw):
    # The PC sends the quest history count twice and lacks three later fields:
    # four ints, a gamer tag and the licence bits.
    count = int.from_bytes(raw[0x78 + 0x984:0x78 + 0x988], "big")
    for i, field in enumerate(f):
        after = i + 1 + 3 * count
        if field == (count, 7) and [b for _, b in f[after:after + 7]] == [32] * 4 + [1, 32, 32]:
            return f[:i] + [(count, 32)] + f[i:after] + f[after + 4:after + 7]
    raise ValueError("quest history not found")


def hero_state(f, raw):
    # The same data as in new_player, followed by one field instead of three.
    count = int.from_bytes(raw[8 + 0x984:8 + 0x988], "big")
    at = len(f) - 1 - 4 - 3 * count - 1
    if at < 0 or f[at] != (count, 7):
        raise ValueError("quest history not found")
    return f[:at] + [(count, 32)] + f[at:-5] + f[-1:]


def tutorials_seen(f, raw):
    """One bit for each tutorial seen, as bytes in field 1 of a protobuf message.

    The PS3 sends 24 bytes. The PC client copies them all into a buffer of 16, which broke
    whatever came after it: the interface, when joining, leaving or closing. The bits stand for
    other tutorials there, and the hero has played on PS3, so all of them count as seen.
    """
    data = bytes([1 << 3 | 2, 16]) + b"\xff" * 16
    return [(len(data), 32), (data, f[1][1])]


CONVERT = {
    4: drop(4), 6: drop(4),            # preload scene: four more asset ids
    5: drop(9), 7: drop(9),            # preload object: a count and eight item ids
    32: tutorials_seen,
    41: new_player,
    45: reveal_scene,
    49: reveal_team,
    51: hero_state,
    63: trickle,
    163: follower,
    193: conversation_line,
}


# Client messages go the other way: PC field list in, PS3 field list out.
def player(*indexes):
    """Player slots, stored plus one. The PC allows eight players, the PS3 four."""
    def change(f):
        f = list(f)
        for i in indexes:
            if f[i][0] > 4:
                raise ValueError("a fifth or later player")
            f[i] = f[i][0], 3
        return f
    return change


def widen(index):
    """The PS3 stores this field in five bits instead of four."""
    def change(f):
        f = list(f)
        f[index] = f[index][0], 5
        return f
    return change


def accepted_death(f):
    # The PC always revives at the last checkpoint. The PS3 asks which way.
    return f + [(REVIVE_AT_CHECKPOINT, 32)]


REVIVE_AT_CHECKPOINT = 1
CLIENT = {
    1: player(2),                      # console command
    11: widen(-3),                     # join: one more allowed value
    12: widen(-1),
    29: accepted_death,
    77: lambda f: f + [(0, 1)],        # target: the PS3 has one more optional field
    84: player(1),                     # chat
    166: lambda f: f[:-1],             # trade: four item slots instead of five
    168: player(0),                    # inspect
    292: lambda f: f + [(1, 1)],       # skip event: the PC sends no value, 1 is "yes"
    310: player(0, 1),                 # vote to kick
    311: player(0),
}
