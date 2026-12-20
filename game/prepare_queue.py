"""Select reviewed declarations and whole functions for the local build only."""
import hashlib
from pathlib import Path
import sys

# NSDiablo3Decomp dev ad7c5447. Normalize Git checkout line endings.
FILES = {
    "Server/Powers/PowerHelper.cpp": "784985d8448481f9c5a4817606fbbc4e75cf2b1fde6ebbd8653ae88682a5bfbd",
    "Server/Powers/Powers.cpp": "f06746bb3ed314974c4133c952a9cdc4a3f34e671d10ce6bcd8445f0b9095165",
    "Server/ActorIsAffected.cpp": "1fc2338ed24af30977da323619a183909718ec8457c44664c9c06a40c23c186e",
    "Common/Powers/PowersStruct.h": "73ff79fda0777ea9fe6b3101e59daa5b45c1b0d8a3fc5f07431db54d8cf7a0e1",
    "Server/Powers/PowerAPI.h": "d0f6a36e8b8267c0f7dc8add6533fea4392a5ed0eb585f971c1083d818bb8863",
    "Common/ActorCommonData.cpp": "017d2b0b4dba501e5d91e6f8c19355b7a60aa0061b48b13dca32179c6d1d93c0",
    "Common/ActorAttributes.cpp": "a000e78d8333a795b5bc3b05e40081ace75179deb020bb8a2a2e47c67c578bb0",
    "Server/Powers/PowerAPI.cpp": "6243f6d4cfc2d77180e5f50a7673297b2a0a9a76e1fc856f0455ccde04d7f876",
    "Common/BBEUtil.cpp": "1919945a2f72065a2bcca835960082104d201aab78dcafcfb0d7c3bde920aa64",
    "Common/Definitions/GameBalanceDefinition.cpp": "dc343e7da8d3719588b515ad2d03ffb3bb6ecef1a6db8c9f910ddab81ebef1e4",
    "Common/BBE.cpp": "b2ffff1933529b0babc5a005d69503b1580892a3b3e97ddc91974a98122d087b",
    "Common/BBE.h": "6d9b0a08fba339a68561febb2ff96bac2f5a9546544b53aaff1db60b87722f24",
    "Common/Attributes/FastAttributeDefs.inc": "df936723cf73fdd6c92b3b88b87648aa3660c64259fd331eb90c457e2c27a73d",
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
            sys.exit(f"Review hybrid source ranges for changed Decomp file {name}")
        sources[name] = data.split(b"\n")

    def select(name, *ranges):
        return b"".join(b"\n".join(sources[name][start-1:end]) + b"\n"
                        for start, end in ranges)

    game = "Server/SGame.cpp"
    actors = "Server/Actors/Actors.cpp"
    api = "Server/Powers/PowerAPI.cpp"
    outputs = {
        "damage_types.inc": select("Common/Powers/PowersStruct.h", (71, 79), (97, 97)),
        # No knockback fields, power instances, timed buffs, XP or proc callbacks.
        # Only the host can construct payloads, always instant and POWER_NONE.
        "damage.inc": select("Server/Powers/PowerAPI.h", (173, 192), (206, 216))
                      + select("Server/Powers/Powers.cpp", (4434, 4440))
                      + select("Server/Powers/PowerHelper.cpp", (488, 521), (547, 547), (550, 559))
                      + select("Server/ActorIsAffected.cpp", (29, 45))
                      + select(api, (232, 274), (278, 279), (303, 303), (2292, 2349)),
        # Inside the host's PowerAPI_DoDamage wrapper, retain target checks,
        # source fake-damage handling and pooled attribute dispatch.
        "damage_apply.inc": select(api, (321, 321), (333, 342), (550, 560), (589, 595)),
        "alive.inc": select("Common/ActorCommonData.cpp", (1615, 1618)),
        "actor_attributes.inc": select("Common/ActorAttributes.cpp", (31, 55), (60, 79),
                                       (102, 130), (153, 168), (403, 410)),
        "actor_vitals.inc": select("Common/ActorCommonData.cpp", (3082, 3118), (3121, 3134),
                                   (3139, 3202), (3213, 3217), (3223, 3243), (5641, 5667),
                                   (5711, 5799), (5807, 5817), (7774, 7777), (7803, 7823)),
        "regeneration.inc": select(actors, (3837, 3899))
                            + select("Server/Powers/PowerAPI.cpp", (636, 664)),
        "formula_math.inc": select("Common/Definitions/GameBalanceDefinition.cpp",
                                   (3824, 3826), (3832, 3834), (3840, 3842),
                                   (4061, 4063)) + select("Common/BBEUtil.cpp", (34, 42)),
        "formula_lookup.inc": select("Common/Definitions/GameBalanceDefinition.cpp",
                                     (3796, 3805), (3818, 3820)),
        "formula_types.inc": select("Common/BBE.h", (10, 28)),
        # MSVC requires C++20 aggregate syntax for the original compound literals.
        "formula_engine.inc": select("Common/BBE.cpp", (14, 14), (54, 129),
                                     (385, 672), (760, 1532)).replace(b"(FourBytes){", b"FourBytes{"),
        "formula_compile.inc": select("Common/Attributes/FastAttribute.cpp", (923, 946)),
        "attribute_types.inc": select("Common/Attributes/FastAttribute.cpp",
                                      (13, 25), (40, 64), (142, 149), (195, 467), (920, 920)),
        "attribute_engine.inc": select("Common/Attributes/FastAttribute.cpp",
                                       (470, 909), (949, 1047), (1079, 1138),
                                       (1140, 1207), (1211, 1250)),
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
