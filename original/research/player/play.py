#!/usr/bin/env python3
"""Hand a hero to the native PS3 server, and put what it saved in a new save.

  python play.py ELF start SAVE SESSION       make the folder SESSION for player.hpp
  python play.py ELF finish SAVE SESSION NEW  write SAVE plus all progress to the folder NEW

SAVE is a copy of a PS3 save and is only read. SESSION and NEW must not exist yet.
Use each session once. See docs/player-setup.md.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "save"))
from savefile import BadSave, Format, Save  # noqa: E402

COUNTERS = "monsters_killed", "elites_killed", "gold_collected"  # messages 351 to 353


def player_file(save):
    """player.bin for the hero last played."""
    name = save.messages[save.hero_file()]["digest"]["hero_name"].encode()
    return b"D3PLAYER" + b"".join(struct.pack(">I", len(part)) + part
                                  for part in (name, *save.for_server()))


def start(save, session):
    data = player_file(save)
    session.mkdir()
    (session / "player.bin").write_bytes(data)


def read_record(data):
    """The arguments for Save.after_play from one saved file."""
    try:
        magic, now, handicap, *counters = struct.unpack_from(">8sIi3I", data)
        at, parts = 28, []
        for _ in range(2):
            size, = struct.unpack_from(">I", data, at)
            parts.append(data[at + 4:at + 4 + size])
            at += 4 + size
    except struct.error as error:
        raise BadSave("a saved file is cut off") from error
    if magic != b"D3SAVED1" or at != len(data):
        raise BadSave("not a file from player.hpp, or cut off")
    return *parts, now, dict(zip(COUNTERS, counters)), handicap


def finish(save, session):
    """A new Save with everything the server saved, and the number of times it did."""
    if (session / "player.bin").read_bytes() != player_file(save):
        raise BadSave("the session was started from another save")
    files = sorted(session.glob("saved-*.bin"))
    if not files:
        raise BadSave("the server saved nothing in this session")
    # Each file holds only what the counters went up since the one before, so all must be there.
    if [path.name for path in files] != [f"saved-{n + 1:06}.bin" for n in range(len(files))]:
        raise BadSave("a saved file is missing")
    for path in files:
        save = save.after_play(*read_record(path.read_bytes()))
    return save, len(files)


def main(arguments):
    count = {"start": 4, "finish": 5}.get(arguments[1] if len(arguments) > 1 else None)
    if len(arguments) != count:
        raise SystemExit(__doc__)
    save = Save.read(Format.from_elf(Path(arguments[0]).read_bytes()), arguments[2])
    session = Path(arguments[3])
    if arguments[1] == "start":
        start(save, session)
        print(f"Made {session}")
    else:
        new, count = finish(save, session)
        new.write(arguments[4])
        print(f"Wrote {arguments[4]}, with the progress of {count} saves")


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (BadSave, OSError) as error:
        raise SystemExit(str(error)) from error
