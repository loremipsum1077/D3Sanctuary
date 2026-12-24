"""Build and run an offline Windows server harness. Optionally inventory the full link."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from desktop_overlay import desktop_flags
from link_inventory import inventory
from placement_sources import prepare_placement

HERE = Path(__file__).resolve().parent
OUTPUT = HERE.parent / "build" / "desktop"
UNITS = ("SMemoryPools.cpp", "Timers.cpp", "AI/BrainTranslate.cpp", "NoSpawnTree.cpp",
         "sub_71007d4810.cpp", "sub_71007d4d20.cpp", "AI/AIBroadcast.cpp",
         "System/EncounterTypes.cpp", "Network/SNetwork.cpp")
HOST = ("desktop_clock.cpp", "balance_access.cpp", "tag_access.cpp", "host_heap.cpp", "desktop_platform.cpp")
SUPPORT = ("Common/ActorCommon.cpp",
           "Common/Actors/ActorCollision.cpp", "Sigma/DataStructures/XSphereArray.cpp",
           "Sigma/Math/Intersect.cpp",
           "Common/TagMaps/ActorTags.cpp", "Common/TagMaps/MarkerTags.cpp",
           "Common/GlobalSNO.cpp", "Sigma/Math/MathGeneral.cpp", "Sigma/Stopwatch.cpp",
           "Sigma/Random.cpp", "Sigma/MemoryPools.cpp", "Sigma/DataStructures/DataArraysTemplated.cpp")


def compile_all(flags, paths, scratch):
    def compile_unit(item):
        obj, path = item
        subprocess.run([*flags, "/Fo" + obj, str(path)], cwd=scratch, check=True)

    with ThreadPoolExecutor(4) as workers:
        list(workers.map(compile_unit, paths.items()))


def diagnostic_link(scratch, units, support):
    result = subprocess.run(["link.exe", "/nologo", "/opt:noref", "/subsystem:console",
                             "/out:inventory.exe", "entry.obj", *units, *support, "kernel32.lib"],
                            cwd=scratch, env={**os.environ, "VSLANG": "1033"},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        report = inventory(result.stdout.decode(errors="replace"), {**units, **support})
        report["server_units"] = len(units)
        return report
    return {"server_units": len(units), "unresolved": 0, "families": {}, "symbols": {}}


def measure_bulk(flags, server, scratch, units, support, baseline, extended):
    root = server.parent
    paths = sorted(path for folder in ("Common", "Sigma")
                   for path in (root / folder).rglob("*.cpp"))
    core = sorted((root.parent / "BlizzardCore").rglob("*.cpp"))
    if not core:
        raise ValueError("Missing BlizzardCore sources")
    # Reuse only whole decomp units. The host includes partial definitions
    # which could otherwise mask missing providers or create duplicate symbols.
    objects = {obj: name for obj, name in support.items() if name in SUPPORT}
    reused = set(objects.values())
    failures = {}

    def compile_source(pair):
        i, path = pair
        name = path.relative_to(root if path.is_relative_to(root) else root.parent).as_posix()
        if name in reused:
            return None
        obj = f"bulk{i}.obj"
        result = subprocess.run([*flags, "/clang:-ferror-limit=1", "/Fo" + obj, str(path)],
                                cwd=scratch, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            lines = result.stdout.decode(errors="replace").splitlines()
            error = next((line.partition("error: ")[2] for line in lines if "error: " in line), "")
            if not error:
                raise RuntimeError(f"Compiler failed without a diagnostic for {name}")
            return obj, name, error.replace(str(root.parent), "src")
        return obj, name, None

    with ThreadPoolExecutor(4) as workers:
        for item in workers.map(compile_source, enumerate(paths + core)):
            if item is None:
                continue
            obj, name, error = item
            if error:
                failures[name] = error
            else:
                objects[obj] = name
    if len(objects) + len(failures) != len(paths) + len(core):
        raise ValueError("Unexpected shared source count")
    summary = {"compiled": sorted(objects.values()), "failed": failures}
    (OUTPUT / "bulk-compile.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(len(objects), "shared units compiled,", len(failures), "failed", flush=True)
    shared = {k: v for k, v in objects.items() if not v.startswith("BlizzardCore/")}
    clock = {obj: unit for obj, unit in support.items() if unit == "desktop_clock.cpp"}
    for label, providers in (("bulk", shared), ("core", objects), ("clock", {**objects, **clock})):
        report = diagnostic_link(scratch, units, providers)
        original, prior, current = (set(r["symbols"]) for r in (baseline, extended, report))
        report.update(shared_units=len(providers), resolved=sorted(original - current),
                      introduced=sorted(current - original), previous_resolved=sorted(prior - current),
                      still_missing=sorted(original & current))
        (OUTPUT / f"inventory-{label}.json").write_text(json.dumps(report, indent=2, sort_keys=True),
                                                        encoding="utf-8")
        print(label, len(providers), "providers,", len(original - current),
              "server dependencies resolved,", len(current - original),
              "new dependencies,", len(current), "total unresolved")


def measure(flags, server, scratch, bulk):
    paths = {f"unit{i}.obj": path for i, path in enumerate(sorted(server.rglob("*.cpp")))}
    units = {obj: path.relative_to(server).as_posix() for obj, path in paths.items()}
    support = {f"support{i}.obj": unit for i, unit in enumerate(SUPPORT + HOST)}
    helpers = {obj: (HERE if unit in HOST else server.parent) / unit for obj, unit in support.items()}
    prepare_placement(server.parent.parent, scratch)
    entry = Path(scratch) / "entry.cpp"
    entry.write_text("int main() { return 0; }\n", encoding="ascii")
    compile_all(flags + ["/I", scratch], {**paths, **helpers, "entry.obj": entry}, scratch)
    # Keep the same ABI for both diagnostics. Never mix in the offline-only
    # definition adapters, partial Server methods or reserved account storage.
    baseline = diagnostic_link(scratch, units, {})
    extended = diagnostic_link(scratch, units, support)
    before, after = (set(r["symbols"]) for r in (baseline, extended))
    extended.update(support_units=list(support.values()), resolved=sorted(before - after),
                    introduced=sorted(after - before))
    for name, report in (("inventory", baseline), ("inventory-support", extended)):
        (OUTPUT / (name + ".json")).write_text(json.dumps(report, indent=2, sort_keys=True),
                                                encoding="utf-8")
    print(len(units), "server units,", len(before), "unresolved,", len(before - after),
          "resolved by support,", len(after - before), "introduced,", len(after), "remaining")

    if bulk:
        measure_bulk(flags, server, scratch, units, support, baseline, extended)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("simde", type=Path)
    parser.add_argument("--binary", default="clang-cl")
    parser.add_argument("--inventory", action="store_true", help="also measure all server objects")
    parser.add_argument("--bulk", action="store_true", help="include inventory and try Common, Sigma and BlizzardCore")
    parser.add_argument("--full", action="store_true", help="link every unit with generated stubs instead")
    parser.add_argument("--llvm", type=Path, help="with --full, build with this llvm-mingw folder instead of Visual Studio")
    args = parser.parse_args()
    src = args.checkout.resolve() / "src"
    server = src / "X/Server"
    if not (server / "Timers.cpp").is_file():
        parser.error("Expected a Decomp checkout")
    compiler = shutil.which(args.binary)
    if args.llvm:
        if not args.full or not (args.llvm / "bin/clang++.exe").is_file():
            parser.error("--llvm needs --full and an unpacked llvm-mingw folder")
    elif not compiler or not shutil.which("link.exe"):
        parser.error("Use an x64 VS developer shell with clang-cl, or pass --llvm")
    if not (args.simde / "simde/arm/neon.h").is_file():
        parser.error("Expected a SIMDe checkout")
    OUTPUT.mkdir(parents=True, exist_ok=True)
    options = ["/std:c++17", "/EHsc", "/Gy", "/Gw", "/I", str(src)]
    if args.full:
        from link_full import build_full
        from toolchains import Llvm, Msvc
        build_full(Llvm(args.llvm) if args.llvm else Msvc(compiler), options, src, args.simde, OUTPUT)
        return
    flags = [compiler, "--driver-mode=cl", "--target=x86_64-pc-windows-msvc", "/nologo", "/w", "/c", *options]
    with tempfile.TemporaryDirectory() as scratch:
        prepare_placement(src, scratch)
        sources = [server / unit for unit in UNITS]
        sources.extend(src / "X" / unit for unit in SUPPORT)
        sources.append(src / "BlizzardCore/Source/System/Hardware/System_Hardware.cpp")
        sources.extend(HERE / unit for unit in HOST + ("definition_loader.cpp", "placement.cpp", "desktop_main.cpp"))
        paths = {path.stem + ".obj": path for path in sources}
        compile_all(flags + ["/DD3_OFFLINE_FIXTURE", "/I", str(HERE), "/I", scratch] +
                    desktop_flags(src, scratch, args.simde, False, offline=True),
                    paths, scratch)
        exe = Path(scratch) / "d3_desktop_headless.exe"
        subprocess.run(["link.exe", "/nologo", "/opt:ref", "/out:" + exe.name,
                        *paths, "kernel32.lib"], cwd=scratch, check=True)
        subprocess.run([str(exe)], cwd=scratch, check=True, timeout=15)
        shutil.copyfile(exe, OUTPUT / exe.name)
    if args.inventory or args.bulk:
        with tempfile.TemporaryDirectory() as scratch:
            measure(flags + desktop_flags(src, scratch, args.simde, True), server, scratch, args.bulk)


if __name__ == "__main__":
    main()
