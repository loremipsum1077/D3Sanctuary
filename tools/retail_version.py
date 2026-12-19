"""Read the public d3 versions manifest from stdin and report release numbers."""
import csv
import json
import re
import sys


def releases(stream):
    rows = csv.reader(stream, delimiter="|")
    fields = [cell.split("!", 1)[0] for cell in next(rows, [])]
    columns = [fields.index(key) for key in ("Region", "BuildId", "VersionsName")]
    result = {}
    for row in rows:
        if not row or row[0].startswith("##"):
            continue
        if len(row) != len(fields):
            raise ValueError
        region, build, version = (row[i] for i in columns)
        if (not re.fullmatch("[a-z]{2}", region) or region in result
                or not re.fullmatch(r"(?:[0-9]{1,8}\.){3}[0-9]{1,8}", version)
                or version.split(".")[-1] != build):
            raise ValueError
        result[region] = version
    if not result:
        raise ValueError
    return result


if __name__ == "__main__":
    try:
        print(json.dumps(releases(sys.stdin), sort_keys=True))
    except (ValueError, csv.Error):
        sys.exit("Unsupported or incomplete release manifest.")
