"""Compile-only clang VFS substitutions for Windows LLP64. Keep layout checks enabled."""
import json
import re
from pathlib import Path

BLZ = "Contrib/Contrib/blz/include/blz/"
EDITS = {
    "Contrib/Contrib/Zlib/zconf.h": ("unsigned long  uLong;", "unsigned long long  uLong;"),
    BLZ + "mutex.h": ("unsigned long __opaque[4]", "unsigned long long __opaque[4]"),
    BLZ + "semaphore.h": ("unsigned long __opaque[5]", "unsigned long long __opaque[5]"),
    "X/Sigma/TypeDescriptor/TypeDescriptor.h": (
        "unsigned long, unsigned long> MergedOffsetMap;",
        "uintptr, uintptr> MergedOffsetMap;"),
    # Group the three signed bits with the adjacent byte-sized bool fields on MS ABI.
    "X/Common/ActorCommonData.h": ("int32 nPetOwner : 3;", "signed char nPetOwner : 3;"),
}


def adapt_returns(data):
    # MS ABI does not reuse base-class tail padding. Reserve the same four
    # bytes explicitly in the base, leaving derived classes at 16 bytes.
    for field in ("BOOL m_bValue;", "int32 m_nValue;"):
        if data.count(field) != 1:
            raise ValueError("Review script return storage")
        data = data.replace(field, "")
    anchor = "int32 m_nNumReturnValues;"
    if data.count(anchor) != 1:
        raise ValueError("Review script return base")
    return data.replace(anchor, anchor + " union { BOOL m_bValue; int32 m_nValue; };")


def adapt_source(relative, data):
    if relative.endswith("ScriptEventParams.cpp"):
        # An inherited member cannot appear in a derived initializer list.
        pattern = r",\s*m_bValue\(bDefault\)\s*\{"
        updated, count = re.subn(pattern, "{ m_bValue = bDefault;", data)
        expected = 1
    elif relative.endswith("SNephalemRift.cpp"):
        updated, count = re.subn(r"(?<=unordered_(?:map|set)<)unsigned long\b", "uint64", data)
        expected = 6
    else:
        updated, count = re.subn(r"\blong int lvalue;", "long long lvalue;", data)
        expected = 1
    if count != expected:
        raise ValueError(f"Review desktop source adaptation for {relative}")
    return updated


PORTS = ("LuaScript/ScriptEventParams.cpp", "LuaScript/LuaScriptInterface_wrap.cpp",
         "System/SNephalemRift.cpp")


def desktop_flags(src, scratch, simde, port, *, offline=False):
    roots = []

    def overlay_file(relative, data):
        original = src / relative
        copy = Path(scratch) / f"overlay_{len(roots)}_{original.name}"
        copy.write_bytes(data)
        roots.append({"type": "file", "name": original.as_posix(),
                      "external-contents": copy.as_posix()})

    for relative, (old, new) in EDITS.items():
        original = src / relative
        data = original.read_bytes()
        if data.count(old.encode()) != 1:
            raise ValueError(f"Review desktop layout adaptation for {relative}")
        overlay_file(relative, data.replace(old.encode(), new.encode()))
    for relative, old, new, count in (
        ("X/Common/Achievements/AchievementsEngine/achievements_static_data.h",
         "unsigned long", "uint64", 22),
        ("X/Sigma/DataStructures/XVar.h", "long> m_val;", "long long> m_val;", 2),
        (BLZ + "string.h", "long val);", "long long val);", 2),
    ):
        data = (src / relative).read_bytes()
        if data.count(old.encode()) != count:
            raise ValueError(f"Review integer widths for {relative}")
        overlay_file(relative, data.replace(old.encode(), new.encode()))
    header = "X/Server/LuaScript/ScriptEventParams.h"
    overlay_file(header, adapt_returns((src / header).read_text(encoding="utf-8")).encode())
    if offline:
        # This executable has no online accounts. Keep both map footprints
        # without constructing protobuf objects or online-service locks.
        header = "X/Server/SGame.h"
        data = (src / header).read_text(encoding="utf-8")
        for kind, name in (("PendingJoinMap", "tPendingJoinMap"), ("GameAccountKickMap", "tKickMap")):
            field = f"{kind} {name};"
            if data.count(field) != 1:
                raise ValueError(f"Review offline storage for {kind}")
            data = data.replace(field, f"alignas({kind}) unsigned char offline_{name}[sizeof({kind})];")
        overlay_file(header, data.encode())
        for kind in ("Scene", "MarkerSet", "Actor", "GameBalance"):
            header = f"X/Common/Definitions/{kind}Definition.h"
            data = (src / header).read_text(encoding="utf-8")
            declaration = f"extern {kind}GroupDef * gptGroupDef{kind};"
            if data.count(declaration) != 1:
                raise ValueError(f"Review desktop group binding for {kind}")
            binding = f'#include "desktop_group.hpp"\nextern DesktopGroup * gptGroupDef{kind};'
            overlay_file(header, data.replace(declaration, binding).encode())
    if port:
        from desktop_layouts import adapt_layouts
        adapt_layouts(src, overlay_file)
        relative = "X/Sigma/TypeDescriptor/TypeExtensions.cpp"
        data = (src / relative).read_bytes()
        cast = b"GetU64(*(unsigned long *)&nDecodedVal,"
        if data.count(cast) != 1:
            raise ValueError("Review the 64-bit descriptor read")
        overlay_file(relative, data.replace(cast, cast.replace(b"unsigned long", b"uint64")))
        for unit in PORTS:
            relative = "X/Server/" + unit
            overlay_file(relative, adapt_source(unit, (src / relative).read_text(encoding="utf-8")).encode())
    overlay = Path(scratch) / "desktop.json"
    overlay.write_text(json.dumps({"version": 0, "case-sensitive": False,
                                  "use-external-names": False, "roots": roots}), encoding="utf-8")
    return ["/clang:-ivfsoverlay", "/clang:" + str(overlay),
            "/I", str(Path(__file__).resolve().parent / "desktop"), "/I", str(simde.resolve()),
            "/D__mbstate_t=mbstate_t", "/Dstrcasecmp=_stricmp", "/Dstrncasecmp=_strnicmp"]
