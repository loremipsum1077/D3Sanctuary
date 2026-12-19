"""Read Windows CASC metadata. Output only the build, status and file counts."""
import argparse
import csv
import json
from pathlib import Path
import re

from client_build import inspect_install

TARGET = "2.8.0.99920"
HEX = re.compile("[0-9a-fA-F]{32}")


def inspect_data(root):
    candidate = inspect_install(root)
    if candidate["status"] != "candidate":
        return candidate
    if candidate["platforms"] != ["Windows"] or candidate["version"] != TARGET:
        return {"status": "unsupported_build"}
    try:
        with (root / ".build.info").open(encoding="utf-8-sig", newline="") as stream:
            rows = csv.reader(stream, delimiter="|")
            names = [name.split("!", 1)[0] for name in next(rows)]
            active, key, version = map(names.index, ("Active", "Build Key", "Version"))
            builds = {(r[key], r[version]) for r in rows if r and r[active] == "1"}
        if len(builds) != 1:
            raise ValueError
        identifier, build = builds.pop()
        if not HEX.fullmatch(identifier) or build != TARGET:
            raise ValueError
        storage = root / "Data"
        config = storage / "config" / identifier[:2] / identifier[2:4] / identifier
        fields = {}
        with config.open(encoding="utf-8") as stream:
            for line in stream:
                name, separator, value = line.partition("=")
                name = name.strip()
                if not separator or name not in ("build-name", "build-uid", "root", "encoding"):
                    continue
                if name in fields:
                    raise ValueError
                fields[name] = value.strip()
        major, minor, patch, number = build.split(".")
        if fields["build-uid"] != "d3" or fields["build-name"] != f"{number}_Win32_{major}_{minor}_{patch}_RC":
            return {"status": "config_mismatch"}
        for name, count in (("root", 1), ("encoding", 2)):
            refs = fields[name].split()
            if len(refs) != count or not all(HEX.fullmatch(ref) for ref in refs):
                raise ValueError
        files = storage / "data"
        indexes = sum(p.is_file() and p.stat().st_size > 0 for p in files.glob("*.idx"))
        archives = sum(p.is_file() and p.stat().st_size > 0 for p in files.glob("data.[0-9][0-9][0-9]"))
    except (OSError, UnicodeError, csv.Error, StopIteration, KeyError, IndexError, ValueError):
        return {"status": "metadata_unavailable"}
    return {"status": "metadata_ready" if indexes and archives else "storage_incomplete",
            "version": build, "indexes": indexes, "archives": archives}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install_root", type=Path)
    result = inspect_data(parser.parse_args().install_root)
    print(json.dumps(result, sort_keys=True))
    raise SystemExit(0 if result["status"] == "metadata_ready" else 1)
