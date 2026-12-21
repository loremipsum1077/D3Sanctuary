"""Check a release package: only tracked files and our own programs, nothing private."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import zipfile

PROGRAMS = ("bin/d3sanctuary.exe", "bin/d3-local-launch.exe", "bin/loopback_guard.dll")
# A path below somebody's home folder, as compilers put into programs.
HOME = re.compile(rb"(?i)[a-z]:[/\\]users[/\\]\w|/(?:home|users)/\w")


def problems(package, tracked):
    """List what is wrong with an open package, given the tracked file names."""
    found = []
    names = [name for name in package.namelist() if not name.endswith("/")]
    top = {name.partition("/")[0] for name in names}
    if len(top) != 1:
        return ["the package needs exactly one top folder"]
    inside = {name.partition("/")[2]: name for name in names}
    allowed = set(tracked) | set(PROGRAMS)
    found += [f"not tracked: {name}" for name in sorted(set(inside) - allowed)]
    found += [f"missing: {name}" for name in sorted(allowed - set(inside))]
    for name in PROGRAMS:
        if name not in inside:
            continue
        data = package.read(inside[name])
        if data[:2] != b"MZ":
            found.append(f"not a Windows program: {name}")
        if HOME.search(data) or HOME.search(data.replace(b"\0", b"")):
            found.append(f"holds a home folder path: {name}")
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    options = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    tracked = subprocess.run(["git", "ls-files", "-z"], cwd=root, check=True,
                             stdout=subprocess.PIPE).stdout.decode().split("\0")[:-1]
    with zipfile.ZipFile(options.package) as package:
        found = problems(package, tracked)
    if found:
        sys.exit("\n".join(found))
    print(f"check_package: {len(tracked)} tracked files and {len(PROGRAMS)} programs")


if __name__ == "__main__":
    main()
