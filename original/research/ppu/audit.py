"""Replay with an observation hook to associate generated diagnostics with PCs."""
import csv
import re
import sys
from collections import Counter
from pathlib import Path
from batch import OUT, GEN, load, inv


def issue(line):
    for token in ("TODO", "unhandled operands", "non-code", "unsupported SPR", "/* trap:",
                  "/* cond:", "branch into undecoded", "/* bl "):
        if token in line:
            return token
    if "ps3_indirect_call" in line:
        return "table-default" if "default:" in line else "indirect"


def audit(elf, upstream):
    im, rows = load(elf)
    sys.path.insert(0, str(Path(upstream).resolve()/"tools"))
    import ppu_lifter as lib
    original = lib.PPULifter._translate
    events = []
    def observe(self, insn, func):
        code = original(self, insn, func)
        kind = issue(code or "")
        if kind:
            events.append((func.start_addr, insn.addr, kind, insn.mnemonic))
        return code
    lib.PPULifter._translate = observe
    replay = OUT/"replay"
    sys.argv = ["ppu_lifter", elf, "--functions", str(OUT/"bounds.json"), "--hle-stubs",
                str(OUT/"imports.json"), "--toc", "0xe92780", "--chunks", "96", "-j", "1",
                "-o", str(replay)]
    lib.main()
    emitted = Counter()
    defined, referenced = set(), set()
    if (GEN/"ppu_recomp.h").read_bytes() != (replay/"ppu_recomp.h").read_bytes():
        raise ValueError("header changed on replay")
    for path in GEN.glob("*.cpp"):
        source = path.read_bytes()
        if source != (replay/path.name).read_bytes():
            raise ValueError(path)
        referenced.update(re.findall(rb"\bfunc_([A-F0-9]{8})", source))
        defined.update(re.findall(rb"^void func_([A-F0-9]{8})\(ppu_context\* ctx\) \{", source, re.M))
        for line in source.decode("latin1").splitlines():
            if line.startswith("void func_"):
                va = int(line[10:18],16)
            elif line.startswith("    ") and (kind := issue(line)):
                emitted[va,kind] += 1
    observed = Counter((va,k) for va,p,k,m in events)
    if emitted != observed or referenced-defined:
        raise ValueError((emitted-observed, observed-emitted, referenced-defined))
    print(len(defined), "definitions, no dangling direct names")
    reached = {}
    counts = Counter()
    for va,p,k,m in events:
        if va not in reached:
            reached[va] = inv.trace(im,va,va+int(rows[va]["size"]))[0]
        counts[va,k,m] += 1
    print("reachable TODOs", sum(p in reached[va] for va,p,k,m in events if k=="TODO"))
    with (OUT/"failed.csv").open("w",newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["entry","kind","mnemonic","sites"])
        for (va,k,m),n in sorted(counts.items()):
            writer.writerow([f"{va:08X}",k,m,n])
    print("bodies per type",Counter((k,m) for va,k,m in counts))
    print("by type",Counter((k,m) for va,p,k,m in events))
    print("failed bodies",len({va for va,p,k,m in events}))
    with (OUT/"issues.csv").open("w",newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["entry","pc","kind","mnemonic"])
        for va,p,k,m in sorted(events):
            writer.writerow([f"{va:08X}",f"{p:08X}",k,m])


if __name__ == "__main__":
    audit(*sys.argv[1:])
