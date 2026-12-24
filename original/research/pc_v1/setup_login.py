#!/usr/bin/env python3
"""Make a patched copy of the PC v1 client that logs in to a local server.

    python setup_login.py GAME_DIR COPY_DIR

GAME_DIR is the original 1.0.8.16603 install. It is only read. COPY_DIR gets a
full copy, three small patches and a "play-pc-v1.cmd" that starts the client.
bridge.py is its login server. See docs/pc-login.md.
"""
import argparse
import hashlib
import pathlib
import shutil
import sys

# (file, offset, new bytes, what it does). The offsets come from the Rehydrated.Bnet README and
# were checked against the 1.0.8.16603 files.
PATCHES = [
    ("Bnet/battle.net.dll", 0x166371, "9090", "skip the login check"),
    ("Bnet/battle.net.dll", 0x1CC520, "b001c3", "skip encryption"),
    ("Diablo III.exe", 0x7486A0, "c3", "skip the update agent"),
]
# SHA-256 of these files with zeros at the patched places, so that a patched copy is known too.
BLANKED = {"Bnet/battle.net.dll": "9b3a0254d6c4cd29d54676457861bf347758017eefb2de801357220f47b40b3f",
           "Diablo III.exe": "64f93cd64d4b14f3071887054c442edea47daa9b2ad74a9483a7b3c452aa262c"}
HOST = "127.0.0.1:1119"


def patched(name, data):
    """The file with its patches. Already patched is fine, another version is a ValueError."""
    places = [(offset, bytes.fromhex(new)) for file, offset, new, _ in PATCHES if file == name]
    data = bytearray(data)
    for offset, new in places:
        data[offset:offset + len(new)] = bytes(len(new))
    if hashlib.sha256(data).hexdigest() != BLANKED[name]:
        raise ValueError(f"{name} is not the one of 1.0.8.16603")
    for offset, new in places:
        data[offset:offset + len(new)] = new
    return bytes(data)


def copy_game(source, copy):
    """Copy files that are missing or have another size. Never writes to source."""
    for path in sorted(source.rglob("*")):
        target = copy / path.relative_to(source)
        if path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
        elif not target.exists() or target.stat().st_size != path.stat().st_size:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("game", type=pathlib.Path)
    parser.add_argument("copy", type=pathlib.Path)
    args = parser.parse_args()
    game, copy = args.game.resolve(), args.copy.resolve()
    if copy == game or copy in game.parents or game in copy.parents:
        sys.exit("the copy must be outside the original game folder")

    # Check the originals first, so another version stops before the long copy.
    for name in BLANKED:
        patched(name, (game / name).read_bytes())
    copy_game(game, copy)
    for name in BLANKED:
        path = copy / name
        path.write_bytes(patched(name, path.read_bytes()))
    for name, _, _, what in PATCHES:
        print(f"{name}: {what}")

    launcher = copy / "play-pc-v1.cmd"
    launcher.write_text(
        "@echo off\n"
        f'start "" /D "%~dp0." "%~dp0Diablo III.exe" -launch OnlineService.Host={HOST}\n')
    print(f"start bridge.py, then the game with {launcher}")


if __name__ == "__main__":
    main()
