"""Build reviewed Common and Sigma methods in private storage at ad7c5447."""
import hashlib
from pathlib import Path


def prepare_placement(src, scratch):
    def select(file, digest, *ranges):
        data = (src / "X" / file).read_bytes().replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"Review placement ranges for {file}")
        lines = data.split(b"\n")
        return b"".join(b"\n".join(lines[first-1:last]) + b"\n" for first, last in ranges)

    blocks = select("Common/SNO/SNOFiles.cpp",
                    "6451947ac0f134605de2dcd9f3434035c87878a50f033e78a2a5dcb3d95ed5f4",
                    (7539, 7564))
    blocks += select("Common/D3TypeDescriptor/D3DescribedType.cpp",
                     "aec22b2fb271c81ec02e937e18190ce85ec917a99a16a5340e8ebc6bf64e50f4",
                     (2978, 2990))
    (Path(scratch) / "serialized_blocks.inc").write_bytes(blocks)
    # Keep the single-threaded read path. The host supplies the resident lookup.
    locks = select("Common/Definitions/Definitions.cpp",
                   "9dba3fef905910a051dcc81477574481e8e4fe1c438760e8340e6a4ab5f230f2",
                   (2375, 2376), (2413, 2422),
                   (2523, 2555), (2567, 2579), (2580, 2625), (2633, 2647),
                   (4147, 4168))
    geometry = select("Sigma/Math/Rect.cpp",
                      "7e77d882d85a2c8e8585ae3172ac43c069cbd42854b89457fafb07271fbcd4c0",
                      (63, 83), (232, 243))
    geometry += select("Sigma/Math/Cylinder.cpp",
                       "3bf6be62ad463842f08130641b7fee411998331e07460b89c32384b1deac12de",
                       (33, 37))
    geometry += select("Sigma/Math/Quaternion.cpp",
                       "e3287265aec0c10b9fdedec32b84994a9665eb5f1d08b39fb0828673ba5c2eca",
                       (34, 56))
    geometry += select("Sigma/Math/Triangle.cpp",
                       "928961cc199db7d9c3fa06006be4ea2addc6a7f360803e66a5cc725439b575dd",
                       (17, 18))
    scene = select("Common/SceneCommon.cpp",
                   "62c1850c45f90d404a09828d7429741530577484e75196b7b1500d2df18f7cf1",
                   (1086, 1091), (1117, 1120))
    defaults = select("Common/TagMaps/TagNumbers.cpp",
                      "731cc618a314445549b10672079254ac289c79bf24319c57a4e97d35b4a6d685",
                      (30, 36))
    acd = "Common/ActorCommonData.cpp"
    acd_hash = "017d2b0b4dba501e5d91e6f8c19355b7a60aa0061b48b13dca32179c6d1d93c0"
    location = select(acd, acd_hash, (2074, 2115))
    bounds = select(acd, acd_hash, (9477, 9545))
    actor = select(acd, acd_hash,
                   (1452, 1455), (1470, 1473), (1556, 1559), (1615, 1618),
                   (2216, 2223),
                   (2230, 2238), (2252, 2255), (2293, 2357), (2370, 2377), (2434, 2437))
    actor += select("Common/Items.cpp",
                    "3806761ad0750d433ee97551857d84b758fef72c07e018fb4eaa2926f0cb0a17",
                    (3407, 3410))
    server = select("Server/SWorld.cpp",
                    "8c6158704965e14187d7ab8cb08ab23d2751683452036d9941b5802333cfc29f",
                    (346, 352), (1406, 1417))
    # Only the server branches of common world access and iteration.
    world_hash = "ce2b2f89f80d77779ac9e1fdb3d4c7e0a8a82e499a6f909c2620c40f1684939b"
    access = select("Common/World.cpp", world_hash,
                    (324, 325), (337, 340), (349, 350), (365, 372), (376, 377))
    (Path(scratch) / "desktop_support.inc").write_bytes(defaults + geometry + actor + bounds + access)
    world = select("Common/World.cpp", world_hash,
                   (553, 557), (574, 575), (596, 600), (614, 640))
    registry = select("Server/Actors/Actors.cpp",
                      "c53071db7b56ac8f9b610dc285c1c3ecfabe49339bd01a76745c98e7ddac4593",
                      (143, 146), (148, 151), (153, 180), (249, 252), (4890, 4904))
    # Default construction of the embedded InventoryId only.
    online = "Common/OnlineService/OnlineService.cpp"
    digest = "748ee3b8ea4de8e0ee790d76a3afa5f32c790fccd3c0f9840568cb672f60a65e"
    registry += select(online, digest, (58, 58))
    registry += b"namespace OnlineService {\n" + select(online, digest, (220, 225)) + b"}\n"
    registry += select("Server/AI/ActorAI.cpp",
                       "6b95883ba1162bd03dd31c25ea7f5fd2cd9e9fda812a47bfc39b7276a82faa73",
                       (1334, 1341), (2069, 2079))
    (Path(scratch) / "placement.inc").write_bytes(
        locks.replace(b"GroupDefinition::", b"DesktopGroup::") + scene + location +
        server + world + registry)
