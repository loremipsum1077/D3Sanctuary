"""Read the PS3 game's CPK archives and its file list, CoreTOC.dat.

Adapted from the Switch project's reader; the PS3 archives are version 6.
"""
import os, struct, sys, zlib

KEY = None
KEY_OFFSET = 0xE07550  # in EBOOT.ELF C1.0.1.18488

def archive_key():
    """The key some blocks are scrambled with, read from the game's own program."""
    path = os.environ.get("D3_ELF")
    if not path:
        raise SystemExit("set D3_ELF to the decrypted EBOOT.ELF to read scrambled blocks")
    with open(path, "rb") as file:
        file.seek(KEY_OFFSET)
        return int.from_bytes(file.read(8), "big")


def decxor(data):
    global KEY
    KEY = KEY or archive_key()
    k = KEY
    out = bytearray(len(data))
    for i, b in enumerate(data):
        o = b ^ (k & 0xff)
        out[i] = o
        k = ((k >> 8) | (((k ^ o) & 0xff) << 56)) & 0xFFFFFFFFFFFFFFFF
    return bytes(out)

def highest_bit(v):
    n = 0
    while v:
        n += 1
        v >>= 1
    return n

class Bits:
    def __init__(self, b): self.b = b + b'\0' * 16
    def get(self, idx, cnt):
        if cnt == 0: return 0
        s = idx >> 3; e = (idx + cnt + 7) >> 3
        v = int.from_bytes(self.b[s:e], 'big')
        tot = (e - s) * 8
        return (v >> (tot - (idx - s * 8) - cnt)) & ((1 << cnt) - 1)

def unpack_block(data, enc):
    if enc:
        data = decxor(data)
    return zlib.decompressobj().decompress(data)


class CPK:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.f.seek(0, 2); self.size = self.f.tell(); self.f.seek(0)
        h = self.f.read(0x48)
        (magic, ver, dsize, flags, nfiles, nloc, hsec, fsb, flcb, flib, lb, cs2do, ds2cs, crc, rss, css) = struct.unpack('>IIqIiiiiiiiiiIii', h[:68])
        assert magic == 0xA1B2C3D4, hex(magic)
        off = 0x48
        if ver == 6:
            rss, css = 65536, 16384; off -= 8
        self.flags, self.nfiles, self.rss, self.css, self.dsize = flags, nfiles, rss, css, dsize
        self.fsb, self.flcb, self.flib, self.lb, self.cs2do, self.ds2cs = fsb, flcb, flib, lb, cs2do, ds2cs
        if flags & 8:
            self.hsize = hsec; pad = 1
        else:
            self.hsize = hsec * rss; pad = rss
        self.ncomp = (self.size - hsec * pad + css - 1) // css
        ndecomp = (dsize + css - 1) // css
        fib = fsb + flcb + flib + 64
        def rd(n):
            nonlocal off
            self.f.seek(off); d = self.f.read(n); off += n; return d
        self.fi = Bits(rd(((fib * nfiles + 7) & ~7) // 8))
        self.loc = Bits(rd(((nloc * lb + 7) & ~7) // 8))
        self.compressed = bool(flags & 2)
        if self.compressed:
            self.c2d = Bits(rd(((lb * self.ncomp + 7) & ~7) // 8))
            dbits = highest_bit(self.ncomp)
            self.d2c = Bits(rd(((dbits * ndecomp + 7) & ~7) // 8))
        offs = struct.unpack('>%di' % nfiles, rd(nfiles * 4))
        names = rd(hsec * pad - off)
        self.names = []
        for o in offs:
            e = names.index(b'\0', o)
            self.names.append(names[o:e].decode('latin1'))
        self.fib = fib
        self.cache = {}

    def __enter__(self): return self
    def __exit__(self, *_): self.f.close()

    def info(self, i):
        b = i * self.fib
        h = self.fi.get(b, 64); b += 64
        sz = self.fi.get(b, self.fsb); b += self.fsb
        lc = self.fi.get(b, self.flcb); b += self.flcb
        li = self.fi.get(b, self.flib)
        return h, sz, lc, li

    def c2off(self, c):
        return self.c2d.get(c * self.cs2do, self.cs2do)

    def comp_sector(self, c):
        if c in self.cache: return self.cache[c]
        self.f.seek(self.hsize + c * self.css)
        raw = self.f.read(self.css * 6)
        start = self.c2off(c)
        end = self.dsize if c == self.ncomp - 1 else self.c2off(c + 1)
        want = end - start
        out = bytearray(); p = 0
        while len(out) < want and p + 6 <= len(raw):
            lo, hi, ec = struct.unpack_from('>HHH', raw, p); p += 6
            dsz = lo | (hi << 16); csz = ec & 0x7fff; enc = ec >> 15
            data = raw[p:p + csz]; p += csz
            d = unpack_block(data, enc)
            out += d
        if len(self.cache) > 64: self.cache.clear()
        self.cache[c] = bytes(out)
        return self.cache[c]

    def read_at(self, offset, size):
        if not self.compressed:
            self.f.seek(self.hsize + offset); return self.f.read(size)
        c = self.d2c.get((offset // self.css) * highest_bit(self.ncomp), highest_bit(self.ncomp))
        while c < self.ncomp - 1 and self.c2off(c + 1) <= offset: c += 1
        out = bytearray(); cur = offset
        while len(out) < size:
            s = self.comp_sector(c); base = self.c2off(c)
            out += s[cur - base: cur - base + size - len(out)]
            cur = base + len(s); c += 1
        return bytes(out)

    def get(self, i):
        h, sz, lc, li = self.info(i)
        loc = self.loc.get(li * self.lb, self.lb)
        return self.read_at(loc, sz)

    def find(self, name):
        """The file's bytes, or None. Names look like 'Worlds\\PvP_Duel_Small.wrl'."""
        if not hasattr(self, 'index'):
            self.index = {n.lower(): i for i, n in enumerate(self.names)}
        i = self.index.get(name.lower())
        return None if i is None else self.get(i)


def name_hash(name):
    h = 0xcbf29ce484222325
    for b in name.lower().encode('latin1'):
        h = (h ^ b) * 0x100000001b3 & 0xFFFFFFFFFFFFFFFF
    return h


def pack_bits(rows):
    """[(value, bits), ...] -> bytes, first bit highest."""
    v = n = 0
    out = bytearray()
    for value, bits in rows:
        v = v << bits | value
        n += bits
        while n >= 8:
            n -= 8
            out.append(v >> n)
            v &= (1 << n) - 1
    if n:
        out.append(v << (8 - n))
    return bytes(out)


def build(files):
    """{name: bytes} -> a version 6 archive like the game's own compressed ones."""
    RSS, CSS, PACKET = 65536, 16384, 4096
    names = sorted(files, key=name_hash)
    data, places = bytearray(), []
    for name in names:
        places.append(len(data))
        data += files[name]
    body, starts, at = bytearray(), [], 0
    while at < len(data):
        starts.append(at)
        sector = bytearray()
        while at < len(data):
            chunk = bytes(data[at:at + PACKET])
            packed = zlib.compress(chunk)
            if len(sector) + 6 + len(packed) > CSS: break
            sector += struct.pack('>HHH', len(chunk), 0, len(packed)) + packed
            at += len(chunk)
        body += sector.ljust(CSS, b'\0')
    size_bits = highest_bit(max(map(len, files.values())))
    index_bits, place_bits = highest_bit(len(names)), highest_bit(len(data))
    sector_bits = highest_bit(len(starts))
    sector_of = []
    for offset in range(0, len(data), CSS):
        sector_of.append(max(i for i, s in enumerate(starts) if s <= offset))
    tables = pack_bits([f for i, n in enumerate(names) for f in (
        (name_hash(n), 64), (len(files[n]), size_bits), (1, 1), (i, index_bits))])
    tables += pack_bits([(p, place_bits) for p in places])
    tables += pack_bits([(s, place_bits) for s in starts])
    tables += pack_bits([(s, sector_bits) for s in sector_of])
    text, offsets = bytearray(), []
    for name in names:
        offsets.append(len(text))
        text += name.encode('latin1') + b'\0'
    tables += struct.pack(f'>{len(names)}i', *offsets) + text
    sectors = (64 + len(tables) + RSS - 1) // RSS
    header = struct.pack('>IIqIiiiiiiiiiI', 0xA1B2C3D4, 6, len(data), 2, len(names), len(names),
                         sectors, size_bits, 1, index_bits, place_bits, place_bits, sector_bits,
                         zlib.crc32(body))
    return (header.ljust(64, b'\0') + tables).ljust(sectors * RSS, b'\0') + bytes(body)


def read_toc(d):
    """CoreTOC.dat bytes -> [(group, sno, name)]: a count, then 136-byte rows."""
    count, = struct.unpack_from('>I', d)
    if len(d) != 4 + 136 * count:
        raise ValueError('unexpected CoreTOC.dat layout')
    return [(group, sno, name.split(b'\0')[0].decode('latin1'))
            for group, sno, name in struct.iter_unpack('>II128s', d[4:])]
