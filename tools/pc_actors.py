"""Write the numbers of every actor in your own PC installation, one per line.

The gateway leaves out objects that the PC game does not have, which the
client would otherwise draw as "BAD DATA" shapes. Keep the output below the
data folder; it is generated from game files and is not tracked.
"""
import argparse
from pathlib import Path

from casc_storage import Storage
from compare_definitions import read_contents

ACTOR_GROUP = 1

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install", type=Path, help="the PC game folder")
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    storage = Storage(options.install)
    files = storage.folder("Base")[2]
    actors = sorted(set(read_contents(storage.read(files["CoreTOC.dat"]))[0][ACTOR_GROUP]))
    options.output.write_text("".join(f"{number}\n" for number in actors), encoding="ascii")
    print(f"pc_actors: {len(actors)} actors")
