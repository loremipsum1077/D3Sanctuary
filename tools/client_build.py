"""Report retail install metadata without starting the game or printing paths."""
import argparse
import csv
import json
import re
from pathlib import Path


def inspect_install(root):
    platforms = []
    if any((root / name).is_file() for name in (
        "Diablo III.exe", "x64/Diablo III64.exe", "Diablo III64.exe"
    )):
        platforms.append("Windows")
    if (root / "Diablo III.app/Contents/Info.plist").is_file():
        platforms.append("macOS")
    if not platforms:
        return {"status": "client_missing"}

    result = {"platforms": platforms, "status": "manifest_unavailable"}
    try:
        with (root / ".build.info").open(encoding="utf-8-sig", newline="") as stream:
            rows = csv.reader(stream, delimiter="|")
            fields = [cell.split("!", 1)[0] for cell in next(rows)]
            if len(set(fields)) != len(fields):
                raise ValueError
            active = fields.index("Active")
            version = fields.index("Version")
            versions = set()
            for row in rows:
                if not row:
                    continue
                if len(row) != len(fields) or row[active] not in ("0", "1"):
                    raise ValueError
                if row[active] == "1":
                    if not re.fullmatch(r"[0-9]{1,8}(?:\.[0-9]{1,8}){3}", row[version]):
                        raise ValueError
                    versions.add(row[version])
    except (OSError, UnicodeError, csv.Error, StopIteration, ValueError):
        return result
    if len(versions) != 1:
        result["status"] = "no_unique_active_build"
        return result
    result.update(status="candidate", version=versions.pop())
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install_root", type=Path)
    report = inspect_install(parser.parse_args().install_root)
    print(json.dumps(report, sort_keys=True))
    raise SystemExit(0 if report["status"] == "candidate" else 1)
