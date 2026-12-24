"""Compile-only clang VFS substitutions for Windows LLP64. Keep layout checks enabled."""
import json
import re
from pathlib import Path

BLZ = "Contrib/Contrib/blz/include/blz/"
EDITS = {
    # llvm-mingw's own headers define this type too.
    "NintendoSDK/Include/nn/socket/sys/socket.h": (
        "typedef long ssize_t;",
        "#ifndef _SSIZE_T_DEFINED\n#define _SSIZE_T_DEFINED\ntypedef long ssize_t;\n#endif"),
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


def widen_libraries(src, overlay_file):
    """Keep 64-bit counters in the C libraries that the server links whole."""
    contrib = src / "Contrib/Contrib"
    paths = [path for folder in ("Zlib", "PCRE") for path in sorted((contrib / folder).iterdir())
             if path.suffix in (".c", ".h") and path.name != "zconf.h"]
    paths += [contrib / "blz/src/string.cpp", contrib / "blz/src/format.cpp"]
    for path in paths:
        data = path.read_text(encoding="utf-8")
        wide = re.sub(r"(?<!long )\blong\b(?! long| double)", "long long", data)
        if wide != data:
            overlay_file(path.relative_to(src).as_posix(), wide.encode())
    # Callers use both widths. Forward the 32-bit spelling to the 64-bit body.
    header = BLZ + "format.h"
    data = (src / header).read_text(encoding="utf-8")
    for sign in ("", "unsigned "):
        line = f"int to_string(char* dst, size_t count, const int_fmt& fmt, {sign}long n);"
        if len(re.findall("^" + re.escape(line), data, re.MULTILINE)) != 1:
            raise ValueError("Review the integer formatting overloads")
        data = re.sub("^" + re.escape(line), line.replace("long n", "long long n") + "\ninline " +
                      line[:-1] + f" {{ return to_string(dst, count, fmt, static_cast<{sign}long long>(n)); }}",
                      data, flags=re.MULTILINE)
    overlay_file(header, data.encode())


# Definition kinds that only a renderer, mixer or menu reads. A server skips them
# in the preload lists. It still loads one if original server code asks for it.
CLIENT_KINDS = ("AMBIENTSOUND", "ANIMATION2D", "CLOTH", "CONTROL_SCHEME", "FONT", "LIGHT", "MUSIC", "PARTICLE",
                "REVERB", "ROPE", "SHADER", "SHADERMAP", "SHAKE", "SOUND", "SOUNDBANK", "TEXTURE", "TRAIL",
                "UI", "VIBRATION")
PORTS = ("LuaScript/ScriptEventParams.cpp", "LuaScript/LuaScriptInterface_wrap.cpp",
         "System/SNephalemRift.cpp")


def desktop_flags(src, scratch, simde, port, *, offline=False, whole=False):
    # A later change to the same unit builds on the earlier one (read_overlay).
    overlays = {}

    def overlay_file(relative, data):
        overlays[relative] = data

    def read_overlay(relative):
        data = overlays.get(relative)
        return data.decode("utf-8") if data is not None else (src / relative).read_text(encoding="utf-8")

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
    if whole:
        widen_libraries(src, overlay_file)
        # The console entry file replaces the C allocator. Keep the functions
        # under other names and leave malloc to the Windows runtime.
        relative = "X/Common/Shell/MainNX64.cpp"
        data = (src / relative).read_text(encoding="utf-8")
        for name in ("malloc", "free", "calloc", "realloc", "aligned_alloc"):
            data, count = re.subn(rf'(extern "C" void \*? ?){name}(\([^;{{]*\{{)', rf"\1console_{name}\2", data)
            if count != 1:
                raise ValueError(f"Review the console allocator entry point {name}")
        overlay_file(relative, data.encode())
        # The graphics device normally supplies this heap. Use the ordinary one.
        relative = "X/Sigma/Memory/SigmaMemory.cpp"
        data = (src / relative).read_text(encoding="utf-8")
        line = "gptSecondaryDefinitionsMemoryHeap = NULL;"
        if data.count(line) != 1:
            raise ValueError("Review the secondary definition heap")
        overlay_file(relative, data.replace(line, line.replace("NULL", "gptMainDefinitionsMemoryHeap")).encode())
        # A converted definition from the host replaces the packed console one.
        relative = "X/Common/SNO/SNOFiles.cpp"
        data = (src / relative).read_text(encoding="utf-8")
        for pattern, text in (
            (r"if \(ptArchive\)(\s*\{\s*tSNOFileRef\.eLocation = SNOFileReference::PACK;)",
             "if (!(ptSNOElement->dwFlags & SNOENTRY_FLAG_CHILD_FILE) && replacement_file(ptSNOElement->tEntry.snoGroup, "
             "ptSNOElement->tEntry.uGuid, tSNOFileRef.tRef.szPath, sizeof tSNOFileRef.tRef.szPath)) {"
             " tSNOFileRef.eLocation = SNOFileReference::LOOSE; eSNOFileType = SNOFILETYPE_LOCAL; eXLocale = XLOCALE_GLOBAL; }"
             r" else if (ptArchive)\1"),
            (r"if \(!ptArchive && (!sLoadFileHeader\()",
             r"if ((!ptArchive || eSNOFileType == SNOFILETYPE_LOCAL) && \1"),
            # A replacement can also be a definition that the console lacks.
            (r"(SNOPackChunkLoad\(SNOPACKCHUNK_ACT5\);)(?=\s*\})",
             r"\1 int group = 0; uint32 id = 0; for (size_t i = 0; replacement_entry(i, group, id); ++i)"
             " if (!sGetSNOElement(SNOName(static_cast<SNOGroup>(group), id)))"
             " SNOFileAddEntry(SNOTOC::TT_CORE, static_cast<SNOGroup>(group), id,"
             r' CRefString().Format("Replacement_%d_%u", group, id));'),
        ):
            data, count = re.subn(pattern, text, data)
            if count != 1:
                raise ValueError("Review the definition file lookup")
        overlay_file(relative, ("#include \"full_files.hpp\"\n" + data).encode())
        relative = "X/Client/SNOPreload.cpp"
        data = (src / relative).read_text(encoding="utf-8")
        line = "tContainer.push_back(pSNONames[i]);"
        if data.count(line) != 1:
            raise ValueError("Review the preload list reader")
        skipped = " && ".join(f"pSNONames[i].snoGroup != {kind}_SNO" for kind in CLIENT_KINDS)
        overlay_file(relative, data.replace(line, f"if ({skipped}) {line}").encode())
        for unit in ("Definitions/UIDialogDefinition.h", "Definitions/UIDialogDefinition.cpp",
                     "UserInterface/UI.h", "UserInterface/UIID.h",
                     "UserInterface/Controls/UIControlControl.h"):
            relative = "X/Client/" + unit
            data = (src / relative).read_text(encoding="utf-8")
            overlay_file(relative, re.sub(r"\bunsigned long\b(?! long)", "uint64", data).encode())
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
    if whole:
        # Server rules (game/full_rules.cpp) for the full server.
        from rules_overlay import apply_rules
        apply_rules(read_overlay, lambda relative, text: overlay_file(relative, text.encode("utf-8")))
    roots = []
    for index, (relative, data) in enumerate(overlays.items()):
        original = src / relative
        copy = Path(scratch) / f"overlay_{index}_{original.name}"
        copy.write_bytes(data)
        roots.append({"type": "file", "name": original.as_posix(), "external-contents": copy.as_posix()})
    overlay = Path(scratch) / "desktop.json"
    overlay.write_text(json.dumps({"version": 0, "case-sensitive": False,
                                  "use-external-names": False, "roots": roots}), encoding="utf-8")
    return ["/clang:-ivfsoverlay", "/clang:" + str(overlay),
            "/I", str(Path(__file__).resolve().parent / "desktop"), "/I", str(simde.resolve()),
            "/D__mbstate_t=mbstate_t", "/Dstrcasecmp=_stricmp", "/Dstrncasecmp=_strnicmp"]
