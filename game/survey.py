"""Compile individual server objects in a disposable x64 Windows build directory."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from desktop_overlay import PORTS, desktop_flags

HERE = Path(__file__).resolve().parent
CLANG_ERROR = re.compile(rb"([^/\\\r\n]+?\(\d+,\d+\)): (?:fatal )?error:")
ERROR = re.compile(rb"([^/\\\r\n]+?\(\d+\)): (?:fatal )?error (C\d+)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--adapted", action="store_true", help="MSVC probe adapters")
    mode.add_argument("--desktop", type=Path, metavar="SIMDE", help="desktop headers and SIMDe checkout")
    parser.add_argument("--port", action="store_true", help="also adapt three source files in temporary storage")
    parser.add_argument("--compiler", choices=("cl", "clang-cl"), default="cl")
    parser.add_argument("--binary", help="Compiler executable name or path")
    parser.add_argument("--require-all", action="store_true", help="fail if any object is missing")
    args = parser.parse_args()
    src = args.checkout.resolve() / "src"
    server = src / "X/Server"
    files = sorted(server.rglob("*.cpp"))
    compiler = shutil.which(args.binary or args.compiler + ".exe")
    if not compiler or not files:
        parser.error("Use an x64 MSVC developer shell and a Decomp checkout")
    flags = [compiler]
    clang = args.compiler == "clang-cl"
    if args.port and not args.desktop:
        parser.error("--port requires --desktop")
    if args.desktop and not (args.desktop / "simde/arm/neon.h").is_file():
        parser.error("Expected a SIMDe checkout with simde/arm/neon.h")
    if (clang and args.adapted) or (not clang and args.desktop):
        parser.error("Use --desktop with clang-cl and --adapted with cl")
    if clang:
        flags.extend(["--driver-mode=cl", "--target=x86_64-pc-windows-msvc",
                      "/clang:-ferror-limit=1"])
    flags.extend(["/nologo", "/w", "/std:c++17", "/EHsc", "/c"])
    if args.adapted:
        flags.extend(["/FI" + str(HERE / "msvc.hpp"), "/I", str(HERE / "adapter")])
    flags.extend(["/I", str(src)])

    def probe(item):
        index, path = item
        result = subprocess.run([*flags, f"/Fo{index}.obj", str(path)], cwd=scratch,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        obj = Path(scratch) / f"{index}.obj"
        if not result.returncode and obj.is_file():
            with obj.open("rb") as stream:
                header = stream.read(20)
            # COFF machine field, or the extended bigobj header's Machine.
            machine = header[6:8] if header[:4] == b"\0\0\xff\xff" else header[:2]
            if len(header) != 20 or machine != b"\x64\x86":
                return "unexpected object format"
            return "ported" if args.port and path.relative_to(server).as_posix() in PORTS else "compiled"
        match = (CLANG_ERROR if clang else ERROR).search(result.stdout)
        return b" ".join(match.groups()).decode(errors="replace") if match else "failed"

    with tempfile.TemporaryDirectory() as scratch, ThreadPoolExecutor(4) as workers:
        if args.desktop:
            flags.extend(desktop_flags(src, scratch, args.desktop, args.port))
        outcomes = list(workers.map(probe, enumerate(files)))
    for path, outcome in zip(files, outcomes):
        print(path.relative_to(server).as_posix(), outcome)
    print(len(files), "units", dict(Counter(outcomes)))
    if args.require_all and set(outcomes) - {"compiled", "ported"}:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
