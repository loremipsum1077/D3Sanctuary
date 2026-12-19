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

HERE = Path(__file__).resolve().parent
OUTPUT = HERE.parents[1] / "build" / "desktop"
UNITS = ("SMemoryPools.cpp", "Timers.cpp", "AI/BrainTranslate.cpp",
         "System/EncounterTypes.cpp", "Network/SNetwork.cpp")


def compile_all(flags, paths, scratch):
    def compile_unit(item):
        obj, path = item
        subprocess.run([*flags, "/Fo" + obj, str(path)], cwd=scratch, check=True)

    with ThreadPoolExecutor(4) as workers:
        list(workers.map(compile_unit, paths.items()))


def measure(flags, server, scratch):
    files = sorted(server.rglob("*.cpp"))
    paths = {f"unit{i}.obj": path for i, path in enumerate(files)}
    compile_all(flags, paths, scratch)
    # Give the CRT a real entry point, but no host services. Retain unused
    # references so this measures every server object, not just main's callees.
    entry = Path(scratch) / "entry.cpp"
    entry.write_text("int main() { return 0; }\n", encoding="ascii")
    compile_all(flags, {"entry.obj": entry}, scratch)
    result = subprocess.run(["link.exe", "/nologo", "/opt:noref", "/subsystem:console",
                             "/out:inventory.exe", "entry.obj", *paths, "kernel32.lib"],
                            cwd=scratch, env={**os.environ, "VSLANG": "1033"},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    units = {obj: path.relative_to(server).as_posix() for obj, path in paths.items()}
    if result.returncode:
        report = inventory(result.stdout.decode(errors="replace"), units)
    else:
        report = {"server_units": len(files), "unresolved": 0, "families": {}, "symbols": {}}
    (OUTPUT / "inventory.json").write_text(json.dumps(report, indent=2, sort_keys=True),
                                           encoding="utf-8")
    print(len(files), "server objects,", report["unresolved"], "unresolved symbols", flush=True)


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
        sources = [server / unit for unit in UNITS]
        sources.extend([src / "X/Sigma/DataStructures/DataArraysTemplated.cpp",
                        HERE / "host_heap.cpp", HERE / "desktop_main.cpp"])
        paths = {path.stem + ".obj": path for path in sources}
        compile_all(flags + desktop_flags(src, scratch, args.simde, False, offline=True),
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
