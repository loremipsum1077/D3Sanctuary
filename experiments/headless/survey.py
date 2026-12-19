"""Compile server files individually in a disposable directory on x64 MSVC."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ERROR = re.compile(rb"([^/\\\r\n]+?\(\d+\)): (?:fatal )?error (C\d+)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--adapted", action="store_true")
    args = parser.parse_args()
    src = args.checkout.resolve() / "src"
    server = src / "X/Server"
    files = sorted(server.rglob("*.cpp"))
    compiler = shutil.which("cl.exe")
    if not compiler or not files:
        parser.error("Use an x64 MSVC developer shell and a Decomp checkout")
    flags = [compiler, "/nologo", "/w", "/std:c++17", "/EHsc", "/c"]
    if args.adapted:
        flags.extend(["/FI" + str(HERE / "msvc.hpp"), "/I", str(HERE / "adapter")])
    flags.extend(["/I", str(src)])

    def probe(item):
        index, path = item
        result = subprocess.run([*flags, f"/Fo{index}.obj", str(path)], cwd=scratch,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if not result.returncode:
            return "compiled"
        match = ERROR.search(result.stdout)
        return b" ".join(match.groups()).decode(errors="replace") if match else "failed"

    with tempfile.TemporaryDirectory() as scratch, ThreadPoolExecutor(4) as workers:
        outcomes = list(workers.map(probe, enumerate(files)))
    for path, outcome in zip(files, outcomes):
        print(path.relative_to(server).as_posix(), outcome)
    print(len(files), "units", dict(Counter(outcomes)))


if __name__ == "__main__":
    main()
