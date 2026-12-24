"""Freeze the sample independently of the upstream lift. Run from repo root."""
import hashlib
import json
import subprocess
import sys
import time
from pathlib import Path

from survey import OUT, load, inv

PIN = "e85647a33ce5f9391788f0e3f52ab395a7fe6a89"
GEN = OUT / "whole"


def check_upstream(folder):
    """The lifter must be the pinned one. Town Portal unpacks a download whose contents it has
    checked, and leaves the commit in a file. A clone tells it itself."""
    stamp = Path(folder)/".pinned-commit"
    if stamp.is_file():
        found = stamp.read_text().strip()
    else:
        found = subprocess.check_output(["git", "-C", folder, "rev-parse", "HEAD"], text=True).strip()
    if found != PIN:
        raise ValueError("wrong ps3recomp revision")


def select(im, rows):
    chosen = [0x7fde24, 0x19c68]
    candidates = []
    for a, r in rows.items():
        n = int(r["size"]) // 4
        domino = 0xad0000 <= a < 0xb10000
        if not (33 <= n <= 180 and (domino or "X/Server/" in r["switch_file"])):
            continue
        pcs = inv.trace(im, a, a+n*4)[0]
        if len(pcs) != n or im.word(a+4*n-4) != inv.BLR:
            continue
        if any(im.word(p) >> 26 == 19 and (im.word(p)>>1 & 1023) == 528 for p in pcs):
            continue
        branches = [(p, im.branch(p)) for p in pcs if im.branch(p)]
        if any(not b[1] and b[0] not in pcs for p, b in branches):
            continue
        flags = (domino and any(im.word(p)>>26 == 4 for p in pcs),
                 any(not b[1] and b[0] < p for p, b in branches),
                 any(im.word(p)>>26 in (48, 50, 52, 54, 59, 63) for p in pcs),
                 any(b[1] for p, b in branches), n > 100)
        candidates.append((a, flags, domino))
    for k, count in enumerate((24, 24, 22, 12, 24)):
        group = [a for a, flags, dm in candidates if flags[k] and dm == (k == 0) and a not in chosen]
        # Stable spacing across the address range.
        if len(group) < count:
            raise ValueError((k, len(group)))
        chosen.extend(group[i*len(group)//count] for i in range(count))
    print(len(chosen), [sum(f[i] for a,f,_ in candidates if a in chosen) for i in range(5)])
    return chosen


def run(elf, upstream):
    im, rows = load(elf)
    if any(r.get("switch_file") for r in rows.values()):    # Town Portal's list has no names, and it compares nothing
        sample = json.dumps(select(im, rows))
        print("Sample SHA256", hashlib.sha256(sample.encode()).hexdigest(), flush=True)
        (OUT/"sample.json").write_text(sample)
    check_upstream(upstream)
    bounds = [dict(start=a, end=a+int(r["size"])) for a,r in rows.items()]
    bounds.append(dict(start=0x10200, end=0x1022c))
    imports = [dict(stub=a, nid=r["name"].split(":")[1]) for a,r in rows.items() if r["status"]=="L"]
    (OUT/"bounds.json").write_text(json.dumps(sorted(bounds, key=lambda r:r["start"])))
    (OUT/"imports.json").write_text(json.dumps(imports))
    start = time.perf_counter()
    subprocess.run([sys.executable, "-B", Path(upstream)/"tools/ppu_lifter.py", elf,
                    "--functions", OUT/"bounds.json", "--hle-stubs", OUT/"imports.json",
                    "--toc", "0xe92780", "--chunks", "96", "-j", "4", "-o", GEN], check=True)
    print("seconds", time.perf_counter()-start, "bytes", sum(p.stat().st_size for p in GEN.iterdir()))


if __name__ == "__main__":
    run(*sys.argv[1:])
