"""Select reviewed declarations and whole functions for the local build only."""
import hashlib
from pathlib import Path
import sys

# NSDiablo3Decomp dev ad7c5447. Normalize Git checkout line endings.
FILES = {
    "Common/Attributes/FastAttribute.cpp": "2d136b8c6fb77a093ac0be8c3083c17efde6a766827c53dc62fec95202268f56",
    "Server/SGame.h": "99d1ceb19bb2d36ff9290c60c531558644e81897b2e0d6a88b8d0877ff91774c",
    "Server/SGame.cpp": "452110ebcf40512aaeb4d31e954a29b598204ebcb4e29c56057730f4653af1a2",
    "Server/Actors/Actors.cpp": "c53071db7b56ac8f9b610dc285c1c3ecfabe49339bd01a76745c98e7ddac4593",
    "Common/ActorCommonData.h": "75ce2bc65ccf710c887f6ce5b67858be956de4f3e27d57512688fd910f495e46",
}


def prepare(root, out):
    sources = {}
    for name, expected in FILES.items():
        data = (root / name).read_bytes().replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != expected:
            sys.exit(f"Review queue source ranges for changed Decomp file {name}")
        sources[name] = data.split(b"\n")

    def select(name, *ranges):
        return b"".join(b"\n".join(sources[name][start-1:end]) + b"\n"
                        for start, end in ranges)

    game = "Server/SGame.cpp"
    actors = "Server/Actors/Actors.cpp"
    outputs = {
        "attribute_keys.inc": select("Common/Attributes/FastAttribute.cpp", (40, 46), (50, 50)),
        "queue_types.inc": select("Server/SGame.h", (160, 190), (520, 526))
                           + select(game, (51, 68)),
        "acd_lookup.inc": select("Common/ActorCommonData.h", (730, 756)),
        "queue_operations.inc": select(game, (1814, 1821), (1829, 1857), (1909, 1963),
                                       (2072, 2076))
                                + select(actors, (117, 117), (4890, 4904),
                                         (7210, 7248), (3780, 3821)),
        "queue_dispatch.inc": select(game, (2002, 2015), (2364, 2509)),
    }
    for name, data in outputs.items():
        path = out / name
        if not path.exists() or path.read_bytes() != data:
            path.write_bytes(data)


if __name__ == "__main__":
    prepare(Path(sys.argv[1]), Path(sys.argv[2]))
