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
OUTPUT = HERE.parents[1] / "build" / "desktop"
UNITS = ("SMemoryPools.cpp", "Timers.cpp", "AI/BrainTranslate.cpp", "NoSpawnTree.cpp",
         "sub_71007d4810.cpp", "sub_71007d4d20.cpp", "AI/AIBroadcast.cpp",
         "System/EncounterTypes.cpp", "Network/SNetwork.cpp")
HOST = ("balance_access.cpp", "tag_access.cpp", "host_heap.cpp", "desktop_platform.cpp")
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


def measure(flags, server, scratch):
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("simde", type=Path)
    parser.add_argument("--binary", default="clang-cl")
    parser.add_argument("--inventory", action="store_true", help="also measure all server objects")
    args = parser.parse_args()
    src = args.checkout.resolve() / "src"
    server = src / "X/Server"
    compiler = shutil.which(args.binary)
    if not compiler or not shutil.which("link.exe") or not (server / "Timers.cpp").is_file():
        parser.error("Use an x64 VS developer shell with clang-cl and a Decomp checkout")
    if not (args.simde / "simde/arm/neon.h").is_file():
        parser.error("Expected a SIMDe checkout")
    OUTPUT.mkdir(parents=True, exist_ok=True)
    flags = [compiler, "--driver-mode=cl", "--target=x86_64-pc-windows-msvc",
             "/nologo", "/w", "/std:c++17", "/EHsc", "/c", "/Gy", "/Gw", "/I", str(src)]
    with tempfile.TemporaryDirectory() as scratch:
        prepare_placement(src, scratch)
        sources = [server / unit for unit in UNITS]
        sources.extend(src / "X" / unit for unit in SUPPORT)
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
    if args.inventory:
        with tempfile.TemporaryDirectory() as scratch:
            measure(flags + desktop_flags(src, scratch, args.simde, True), server, scratch)


if __name__ == "__main__":
    main()
