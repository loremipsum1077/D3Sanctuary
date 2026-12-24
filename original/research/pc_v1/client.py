"""Check that the PS3 game can read messages the PC client sends.

usage: client.py [samples] [part parts]

For each client message both games have, the PC code writes a message from
random but valid values. That is converted to PS3 form, read by the PS3 code and
written again, and the result must be the same bits.
"""
import random
import struct
import sys
from collections import Counter

SAMPLES = int(sys.argv[1]) if len(sys.argv) > 1 else 5
PART, PARTS = map(int, sys.argv[2:4]) if len(sys.argv) > 3 else (0, 1)
sys.argv = sys.argv[:1]
import xlate as x  # noqa: E402
import wire  # noqa: E402
from unicorn import UcError  # noqa: E402
from convert import CLIENT  # noqa: E402

wire.N = 16384  # bits of room, enough for the longest text

PC_GET, PC_BOOL, PC_TEXT = 0x10792E0, 0x1079500, 0x1079060
reads = []


def record(mu, address, size, _):
    """Note where each field starts and how wide it is while the PC reads it."""
    esp, stream = (mu.reg_read(r) for r in (x.UC_X86_REG_ESP, x.UC_X86_REG_ECX))
    if x.feed is None and stream in STREAMS:
        width = 1 if address == PC_BOOL else x.e.u(esp + 8)
        reads.append((x.e.u(stream + 12), width, address == PC_TEXT))


STREAMS = {0x20008000}
for a in (PC_GET, PC_BOOL, PC_TEXT):
    x.e.mu.hook_add(x.UC_HOOK_CODE, record, begin=a, end=a)


def fields(data):
    """The PC message as [(value, bits)], using the reads noted above."""
    def value(at, width):
        # the reverse of xlate.pack: high bits first, each byte filled from the bottom
        out = 0
        while width:
            take = min(8 - at % 8, width)
            out = out << take | data[at // 8] >> at % 8 & (1 << take) - 1
            at, width = at + take, width - take
        return out

    out = []
    for at, width, text in reads:
        if text:
            at = (at + 7) // 8
            out.append((data[at:at + width], x.TEXT))
        elif width:
            out.append((value(at, width), width))
    return out


def blob_message(number, rng):
    """A byte count, then the bytes: read elsewhere, so the fields are listed here."""
    body = rng.randbytes(20)
    got = [(number, 9), (len(body), 32), (body, x.TEXT)]
    used, data = x.pack(got, 1)
    bad, read, _, _, again, out = wire.pc(number, 12 + len(body), data.ljust(wire.N, b"\0"))
    return None if bad or read != used or (again, out) != (used, data) else (used, data, got)


def pc_message(number, size, rng):
    """Bytes the PC code writes for this message, or None if the values are not valid."""
    raw = rng.randbytes(wire.N)
    raw = x.pack([(number, 9), (rng.randrange(128), 7)], 1)[1] + raw[2:]
    try:
        bad, _, _, wrote, used, data = wire.pc(number, size, raw)
    except UcError:  # a random text length ran past the buffer
        return None
    if bad or not wrote:
        return None
    reads.clear()
    bad, again, *_ = wire.pc(number, size, data.ljust(wire.N, b"\0"))
    return None if bad or again != used else (used, data)


def check(ps3, pc, rng):
    """"ok", or what went wrong."""
    blob = x.PCT[x.c2.A[pc][0]][0] == "GenericBlobMessage"
    for _ in range(200):
        made = blob_message(pc, rng) if blob else pc_message(pc, x.c2.A[pc][1], rng)
        if made:
            break
    else:
        return "no valid sample"
    used, data = made[:2]
    got = made[2] if blob else fields(data)
    if x.pack([(pc, 9)] + got, 1) != (used, data) and x.pack(got, 1) != (used, data):
        return "fields not captured"
    if got and got[0] == (pc, 9):
        got = got[1:]
    try:
        got = CLIENT[ps3](got) if ps3 in CLIENT else got
    except ValueError as error:
        return f"not possible on PS3: {error}"
    bits, packed = x.pack([(ps3, 9), (0, 8)] + got, 0)
    message, stream, room = 0xD0210000, 0xD0208000, 0xD0220000
    size = 32 if blob else x.NAMES[ps3][1]
    x.mem.write(message, bytes(size + 64))
    x.mem.write(room, packed + bytes(64))
    x.mem.write(stream, struct.pack(">4I", 0, room, wire.N * 8, 0))
    bad = x.q.call(0, (ps3, message, size, stream), entry=0x4EB8A8)
    if bad or x.q.r32(stream + 12) != bits:
        return f"PS3 rejects it ({bad}, {x.q.r32(stream + 12)}/{bits} bits)"
    x.mem.write(message + 4, struct.pack(">I", ps3))
    _, used, data = x.ps3enc(bytes(x.mem.read(message, size)))
    return "ok" if (used, data) == (bits, packed) else "PS3 writes it differently"


if __name__ == "__main__":
    rng, totals = random.Random(1), Counter()
    for ps3, pc in sorted(x.num.items()):
        # 13 joins a console game, which the PC client does not do online
        label = x.NAMES[ps3][2] or ""
        if "CMSG" not in label or ps3 == 13 or ps3 % PARTS != PART:
            continue
        results = Counter(check(ps3, pc, rng) for _ in range(SAMPLES))
        good = [r for r in results if r == "ok" or r.startswith("not possible")]
        totals["ok" if len(good) == len(results) and "ok" in good else "problem"] += 1
        if set(results) != {"ok"}:
            print(ps3, "PC", pc, label, dict(results))
    print(dict(totals))
