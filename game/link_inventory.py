"""Summarize English MS LINK diagnostics without retaining build paths."""
from collections import Counter
import re

MISSING = re.compile(r"^(.+?) : error LNK(?:2001|2019): unresolved external symbol (.+)$")
TOTAL = re.compile(r"fatal error LNK1120: (\d+)")


def family(name):
    for token, category in (("nn::", "Nintendo"), ("Blizzard::", "Blizzard"),
                            ("google::protobuf::", "protobuf"), ("D3::", "D3"),
                            ("OnlineService::", "OnlineService"), ("blz::", "blz")):
        if token in name:
            return category
    for prefix in ("lua", "Sigma", "FastAttrib", "ActorCommonData", "Player", "Game", "Math"):
        if re.search(r"\b" + prefix, name):
            return prefix
    return "other"


def inventory(log, units):
    symbols = {}
    for line in log.splitlines():
        match = MISSING.match(line)
        if not match:
            if re.search(r"error LNK(?!1120)", line):
                raise ValueError("Unexpected link error: " + line[:180])
            continue
        obj, detail = match.groups()
        reference = detail.partition(" referenced in function ")[0]
        label, sep, decorated = reference.rpartition('" (')
        key = decorated.removesuffix(")") if sep else reference
        name = label.lstrip('"') if sep else reference
        entry = symbols.setdefault(key, {"name": name, "family": family(name), "objects": set()})
        entry["objects"].add(units.get(obj, obj))
    total = TOTAL.search(log)
    if not total or int(total.group(1)) != len(symbols):
        raise ValueError(f"Parsed {len(symbols)} symbols, inconsistent with LINK summary")
    for entry in symbols.values():
        entry["objects"] = sorted(entry["objects"])
    return {"server_units": len(units), "unresolved": len(symbols),
            "families": dict(Counter(item["family"] for item in symbols.values())),
            "symbols": symbols}
