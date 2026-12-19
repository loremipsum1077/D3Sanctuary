"""Count Switch descriptor cases locally, without exporting message tables."""
import argparse
import json
from pathlib import Path
import re

CASE = re.compile(r"^\s*MESSAGE_CASE\(\s*(\w+)\s*,\s*([\w:]+)\s*,\s*([\w:]+)\s*\)", re.M)


def compare(header, source):
    values = dict(re.findall(r"\b(\w+)\s*=\s*(\d+)\s*[,}]", header))
    _, signature, tail = source.partition("BOOL GetGameMessageTypeAndSize(")
    if not signature:
        raise ValueError("Missing Switch message lookup")
    body = tail.split("\n}", 1)[0]
    cases = CASE.findall(body)
    if not cases or len(cases) != len(re.findall(r"^\s*MESSAGE_CASE\(", body, re.M)):
        raise ValueError("Review message case syntax")
    numbers = {int(values[label]) for label, _, _ in cases}
    if not all(0 < n <= 65535 for n in numbers):
        raise ValueError("Unexpected message range")
    if len(numbers) != len(cases):
        raise ValueError("Duplicate message ID")
    qualified = sum("::" in descriptor for _, descriptor, _ in cases)
    return {"lookup_cases": len(numbers), "highest": max(numbers),
            "qualified_descriptors": qualified,
            "comparison_ids_present": {n: n in numbers for n in (39, 387, 388)},
            "gaps": sorted(set(range(1, max(numbers) + 1)) - numbers)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    base = parser.parse_args().checkout / "src/X/Common/Networking"
    try:
        result = compare((base / "GameMessage.h").read_text(encoding="utf-8"),
                         (base / "ByteswapMessage.cpp").read_text(encoding="utf-8"))
    except (OSError, KeyError, ValueError):
        parser.error("Cannot read the expected Switch message declarations")
    print(json.dumps(result, sort_keys=True))
