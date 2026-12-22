"""Link every recovered unit into one private executable. Stub what is missing.

Objects are cached in the ignored build directory. The stub assembly, object
files and logs are derived from the local checkout. Never commit them."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from desktop_overlay import desktop_flags
from link_inventory import inventory
from link_stubs import classify, find_absent, find_aliases, generate, read_absent
from placement_sources import prepare_placement

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
# Keep these in step with cmake/SanctuaryStorage.cmake.
SQLITE_DEFINES = ("/DSQLITE_DQS=0", "/DSQLITE_OMIT_LOAD_EXTENSION", "/DSQLITE_OMIT_DEPRECATED",
                  "/DSQLITE_THREADSAFE=1", "/DSQLITE_DEFAULT_MEMSTATUS=0", "/DSQLITE_LIKE_DOESNT_MATCH_BLOBS")
CORE = ("X/Server", "X/Common", "X/Sigma", "BlizzardCore")
CONTRIB = "Contrib/Contrib/"
# The application startup table registers every definition group, so a server
# needs these original client units too.
CLIENT = ("X/Client/Definitions/*.cpp", "X/Client/Prefetch.cpp", "X/Client/SNOPreload.cpp",
          "X/Client/SNOManager.cpp", "X/Client/ImageCollection.cpp",
          # Type descriptors and constants that the definition groups refer to.
          "X/Client/InterpolationScalar.cpp", "X/Client/InterpolationTrack.cpp",
          "X/Client/Gfx/GfxCommon.cpp", "X/Client/Gfx/GfxMaterial.cpp",
          "X/Client/Physics/DominoPolytope.cpp", "X/Client/UserInterface/UIID.cpp")
# Third-party and generated sources that the checkout already carries. 
LIBRARIES = {
    "protobuf": (CONTRIB + "BlizzardProtoBuf", "X/Common/Protobuf"),
    "blz": (CONTRIB + "blz/src",),
    "lua": (CONTRIB + "lua/src",),
    "zlib": (CONTRIB + "Zlib",),
    "pcre": (CONTRIB + "PCRE",),
    "domino": (CONTRIB + "Domino",),
}
LIBRARY_FLAGS = {"pcre": ["/DHAVE_CONFIG_H"],
                 "protobuf": ["/DNDEBUG", "/clang:-funsigned-char"]}
HOST = ("desktop_clock.cpp",)
SYSTEM = ("kernel32.lib", "synchronization.lib", "ws2_32.lib")


def sources(src):
    """Map every source to its extra flags. Keep the original units separate."""
    core = [path for folder in CORE for path in sorted((src / folder).rglob("*.cpp"))]
    libraries = {}
    for name, folders in LIBRARIES.items():
        for folder in folders:
            for path in sorted((src / folder).rglob("*.c*")):
                if path.suffix in (".c", ".cc", ".cpp"):
                    libraries[path] = LIBRARY_FLAGS.get(name, [])
    client = [path for pattern in CLIENT for path in sorted(src.glob(pattern))]
    return core, client, libraries


def fingerprint(src, flags, scratch):
    """Any changed header, flag or substitution discards the cached objects."""
    digest = hashlib.sha256("\0".join(map(str, flags)).encode())
    for folder in ("X", "BlizzardCore", "Contrib/Contrib", "NintendoSDK"):
        for path in sorted((src / folder).rglob("*")):
            if path.suffix in (".h", ".inc", ".hpp", ".inl") and path.is_file():
                stat = path.stat()
                digest.update(f"{path.relative_to(src)}:{stat.st_mtime_ns}:{stat.st_size}\n".encode())
    for path in sorted(scratch.glob("overlay_*")) + sorted((HERE / "desktop").rglob("*")) + sorted(HERE.glob("*.inc")):
        if path.is_file():
            digest.update(path.name.encode() + path.read_bytes())
    return digest.hexdigest()


def compile_cached(flags, jobs, work, root):
    """Compile {source: extra flags} into named objects. Return objects and first errors."""
    def build(item):
        path, extra = item
        name = path.relative_to(root).as_posix() if path.is_relative_to(root) else path.name
        obj = work / (hashlib.sha256(name.encode()).hexdigest()[:16] + ".obj")
        if obj.is_file() and obj.stat().st_mtime_ns > path.stat().st_mtime_ns:
            return name, obj, None
        result = subprocess.run([*flags, *extra, "/clang:-ferror-limit=1", "/Fo" + str(obj), str(path)],
                                cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if not result.returncode:
            return name, obj, None
        obj.unlink(missing_ok=True)
        lines = result.stdout.decode(errors="replace").splitlines()
        error = next((line.partition("error: ")[2] for line in lines if "error: " in line), "unknown")
        return name, obj, error.replace(str(root), "src")

    objects, failures = {}, {}
    with ThreadPoolExecutor(4) as workers:
        for name, obj, error in workers.map(build, jobs.items()):
            if error:
                failures[name] = error
            else:
                objects[obj.name] = name
    return objects, failures


def link(work, objects, output):
    response = work / "objects.rsp"
    response.write_text("\n".join(objects), encoding="ascii")
    return subprocess.run(["link.exe", "/nologo", "/opt:noref", "/incremental:no", "/subsystem:console",
                           "/stack:8388608", "/debug:full", "/map:" + output + ".map", "/out:" + output,
                           "@" + response.name, *SYSTEM],
                          cwd=work, env={**os.environ, "VSLANG": "1033"},
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def unresolved(work, objects):
    """Return the readable inventory for one diagnostic link."""
    result = link(work, objects, "inventory.exe")
    if not result.returncode:
        return {"unresolved": 0, "families": {}, "symbols": {}}
    return inventory(result.stdout.decode(errors="replace"), objects)


def defined_names(work, executable, missing):
    """Read the definitions that share a name with a missing function."""
    wanted = {symbol.partition("@@")[0] for symbol in missing if symbol.startswith("?") and symbol[1] != "?"}
    found = set()
    for line in (work / (executable + ".map")).read_text(errors="replace").splitlines():
        match = re.match(r"\s+[0-9a-f]{4}:[0-9a-f]{8}\s+(\?\S+)\s+[0-9a-f]{16}\s", line)
        if match and match[1].partition("@@")[0] in wanted and match[1] not in missing:
            found.add(match[1])
    (work / "names.txt").write_text("\n".join(sorted(found)), encoding="ascii")
    text = subprocess.run(["undname.exe", "names.txt"], cwd=work, check=True, capture_output=True,
                          text=True, env={**os.environ, "VSLANG": "1033"}).stdout.splitlines()
    readable = [line.strip() for line in text if "__cdecl " in line or "__vectorcall " in line]
    if len(readable) != len(found):
        raise ValueError("Review the undecorated definition names")
    return dict(zip(sorted(found), readable))


def build_storage(flags, work):
    """SQLite and the SQL files for the saves, as the CMake build makes them.
    Returns the objects and the folder of sqlite3.h."""
    subprocess.run(["cmake", "-DSQL_DIR=" + str(ROOT / "sql"), "-DOUTPUT=" + str(work / "sql_files.hpp"),
                    "-P", str(ROOT / "cmake/EmbedSql.cmake")], check=True)
    fetched = subprocess.run(["cmake", "-DDEST=" + str(work / "_deps"), "-P", str(ROOT / "cmake/FetchSqlite.cmake")],
                             check=True, capture_output=True, text=True)
    sqlite = Path(fetched.stderr.strip().splitlines()[-1])  # CMake prints messages on stderr.
    plain = [*flags[:3], "/nologo", "/w", "/c", "/O2", "/Gy", *SQLITE_DEFINES]
    objects, failed = compile_cached(plain, {sqlite / "sqlite3.c": []}, work, work)
    if failed:
        raise ValueError(f"SQLite failed to compile: {failed}")
    return objects, sqlite


def write_sources(root, target):
    """List this repository's files that the game server is built from, with their
    hashes. Play compares them, so it never runs a server built from older ones."""
    paths = [path for folder in ("game", "sql", "src/storage", "tools/d3-local-launch")
             for path in sorted((root / folder).rglob("*"))
             if path.is_file() and path.suffix in (".cpp", ".hpp", ".h", ".inc", ".py", ".sql", ".txt")]
    target.write_text("".join(f"{hashlib.sha256(path.read_bytes()).hexdigest()} {path.relative_to(root).as_posix()}\n"
                              for path in paths), encoding="utf-8", newline="\n")


def build_full(flags, src, simde, output):
    work = output / "full"
    work.mkdir(parents=True, exist_ok=True)
    built_from = work / "built-from.txt"
    built_from.unlink(missing_ok=True)
    write_sources(ROOT, work / "sources.txt")  # Before compiling, in case a file changes meanwhile.
    for stale in work.glob("overlay_*"):
        stale.unlink()
    prepare_placement(src, work)
    flags = [*flags, "/DPCRE_STATIC", "/I", str(work), "/I", str(HERE),
             *desktop_flags(src, work, simde, True, whole=True)]
    stamp, current = work / "stamp.txt", fingerprint(src, flags, work)
    if not stamp.is_file() or stamp.read_text() != current:
        for obj in work.glob("*.obj"):
            obj.unlink()
        stamp.write_text(current)

    core, client, libraries = sources(src)
    units, failed = compile_cached(flags, dict.fromkeys(core, []), work, src)
    if failed:
        raise ValueError(f"Recovered units failed to compile: {failed}")
    shared, failed = compile_cached(flags, dict.fromkeys(client, []), work, src)
    if failed:
        raise ValueError(f"Definition units failed to compile: {failed}")
    units.update(shared)
    extra, skipped = compile_cached(flags, libraries, work, src)
    host, sqlite = build_storage(flags, work)
    hosts = [HERE / name for name in HOST] + sorted(HERE.glob("full_*.cpp"))
    for path in hosts:  # The host changes often and depends on local headers.
        (work / (hashlib.sha256(path.name.encode()).hexdigest()[:16] + ".obj")).unlink(missing_ok=True)
    built, failed = compile_cached(flags, dict.fromkeys(hosts, ["/I", str(sqlite)]), work, src)
    host.update(built)
    if failed:
        raise ValueError(f"Desktop host failed to compile: {failed}")
    report = {"units": len(core), "client_units": len(shared), "library_units": len(extra), "library_failures": skipped}

    missing = unresolved(work, {**units, **extra, **host})["symbols"]
    missing.pop("d3_stub_data", None)  # The generated file defines its own table.
    names = {symbol: entry["name"] for symbol, entry in missing.items()}
    kinds = {symbol: classify(symbol, name) for symbol, name in names.items()}
    executable = "d3_full_server.exe"

    absent = find_absent(names, read_absent((HERE / "server_absent.txt").read_text(encoding="utf-8")))

    def finish(aliases):
        (work / "stubs.s").write_text(generate(names, aliases, absent), encoding="ascii")
        subprocess.run([*flags[:3], "/nologo", "/c", "/Fostubs.obj", "stubs.s"], cwd=work, check=True)
        result = link(work, {**units, **extra, **host, "stubs.obj": "stubs"}, executable)
        if result.returncode:
            raise ValueError("Full link failed:\n" + result.stdout.decode(errors="replace")[:4000])
        return aliases

    # The first link lists every definition. Forward what only differs in spelling.
    finish({})
    report["aliases"] = finish(find_aliases(names, defined_names(work, executable, names)))
    report["absent"] = sorted(absent.values())
    for symbol in {*report["aliases"], *absent}:
        missing.pop(symbol)
        kinds.pop(symbol)
    report["stubs"] = {symbol: {**entry, "kind": kinds[symbol]} for symbol, entry in missing.items()}
    (output / "full-link.json").write_text(json.dumps(report, indent=2, sort_keys=True), encoding="utf-8")
    count = list(kinds.values()).count
    print(f"full: linked units={len(core)} client_units={len(shared)} library_units={len(extra)} library_failures={len(skipped)} "
          f"unresolved=0 forwarded={len(report['aliases'])} absent={len(absent)} stubs={len(kinds)} code={count('code')} data={count('data')} "
          f"imports={count('import')}", flush=True)
    (work / "sources.txt").replace(built_from)
    return work / executable
