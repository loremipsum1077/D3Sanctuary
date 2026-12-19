"""Read files from a local Windows CASC storage. Never writes to it.

Only plain and zlib blocks are supported. Encrypted blocks are reported and
skipped. No keys are stored or requested here."""
import csv
import hashlib
from pathlib import Path
import struct
import zlib

ROOT_MAGIC = 0x8007D0C4
FOLDER_MAGIC = 0xEAF1FE87
INDEX_ENTRY = 18
RECORD_HEADER = 30


class StorageError(ValueError):
    pass


class EncryptedBlock(StorageError):
    pass


def decode_blte(data):
    """Return the content of one BLTE container."""
    if data[:4] != b"BLTE":
        raise StorageError("not a BLTE container")
    header = int.from_bytes(data[4:8], "big")
    if not header:
        return decode_block(data[8:])
    if len(data) < header or header < 12:
        raise StorageError("truncated BLTE header")
    count = int.from_bytes(data[9:12], "big")
    if header != 12 + 24 * count:
        raise StorageError("unexpected BLTE header size")
    parts, position = [], header
    for index in range(count):
        packed, size, digest = struct.unpack_from(">II16s", data, 12 + 24 * index)
        block = data[position:position + packed]
        position += packed
        if len(block) != packed or hashlib.md5(block).digest() != digest:
            raise StorageError("damaged block")
        part = decode_block(block)
        if len(part) != size:
            raise StorageError("unexpected block size")
        parts.append(part)
    return b"".join(parts)


def decode_block(block):
    kind = block[:1]
    if kind == b"N":
        return block[1:]
    if kind == b"Z":
        return zlib.decompress(block[1:])
    if kind == b"E":
        raise EncryptedBlock("encrypted block")
    raise StorageError("unsupported block type")


def parse_index(data):
    """Map the first nine key bytes to (archive, offset, size)."""
    header_size, = struct.unpack_from("<I", data)
    version, _, _, size_bytes, offset_bytes, key_bytes, offset_bits = struct.unpack_from("<HBBBBBB", data, 8)
    if (version, size_bytes, offset_bytes, key_bytes, offset_bits) != (7, 4, 5, 9, 30):
        raise StorageError("unsupported index layout")
    start = (8 + header_size + 15) & ~15
    length, = struct.unpack_from("<I", data, start)
    entries = {}
    for at in range(start + 8, start + 8 + length, INDEX_ENTRY):
        place = int.from_bytes(data[at + 9:at + 14], "big")
        entries.setdefault(data[at:at + 9], (place >> 30, place & 0x3FFFFFFF, int.from_bytes(data[at + 14:at + 18], "little")))
    return entries


def parse_encoding(data):
    """Map each content key to its first storage key."""
    if data[:2] != b"EN" or data[2] != 1 or data[3] != 16 or data[4] != 16:
        raise StorageError("unsupported encoding table")
    page_size = int.from_bytes(data[5:7], "big") * 1024
    pages = int.from_bytes(data[9:13], "big")
    at = 22 + int.from_bytes(data[18:22], "big") + 32 * pages
    keys = {}
    for page in range(pages):
        position, end = at + page * page_size, at + (page + 1) * page_size
        while position + 22 <= end and data[position]:
            count = data[position]
            keys[data[position + 6:position + 22]] = data[position + 22:position + 38]
            position += 22 + 16 * count
    return keys


def read_names(data, at):
    count, = struct.unpack_from("<I", data, at)
    at += 4
    names = {}
    for _ in range(count):
        end = data.index(b"\0", at + 16)
        names[data[at + 16:end].decode("utf-8")] = data[at:at + 16]
        at = end + 1
    return names, at


def parse_root(data):
    if struct.unpack_from("<I", data)[0] != ROOT_MAGIC:
        raise StorageError("unexpected root table")
    return read_names(data, 4)[0]


def parse_folder(data):
    """Return ({sno: key}, {(sno, index): key}, {name: key}) for one folder."""
    magic, count = struct.unpack_from("<II", data)
    if magic != FOLDER_MAGIC:
        raise StorageError("unexpected folder table")
    at = 8
    assets = {}
    for _ in range(count):
        assets[struct.unpack_from("<I", data, at + 16)[0]] = data[at:at + 16]
        at += 20
    count, = struct.unpack_from("<I", data, at)
    at += 4
    parts = {}
    for _ in range(count):
        parts[struct.unpack_from("<II", data, at + 16)] = data[at:at + 16]
        at += 24
    return assets, parts, read_names(data, at)[0]


class Storage:
    def __init__(self, install):
        install = Path(install)
        with (install / ".build.info").open(encoding="utf-8-sig", newline="") as stream:
            rows = list(csv.reader(stream, delimiter="|"))
        names = [name.split("!", 1)[0] for name in rows[0]]
        active = [dict(zip(names, row)) for row in rows[1:] if row and dict(zip(names, row))["Active"] == "1"]
        self.version = active[0]["Version"]
        key = active[0]["Build Key"]
        data = install / "Data"
        fields = {}
        for line in (data / "config" / key[:2] / key[2:4] / key).read_text(encoding="utf-8").splitlines():
            name, separator, value = line.partition("=")
            if separator:
                fields[name.strip()] = value.split()
        self.files = data / "data"
        newest = {}
        for path in sorted(self.files.glob("*.idx")):
            newest[path.name[:2]] = path
        self.index = {}
        for path in newest.values():
            self.index.update(parse_index(path.read_bytes()))
        self.encoding = parse_encoding(self.read_stored(bytes.fromhex(fields["encoding"][1])))
        self.root = parse_root(self.read(bytes.fromhex(fields["root"][0])))

    def read_stored(self, key):
        place = self.index.get(key[:9])
        if place is None:
            raise StorageError("not installed")
        archive, offset, size = place
        with (self.files / f"data.{archive:03d}").open("rb") as stream:
            stream.seek(offset)
            record = stream.read(size)
        if len(record) != size or record[:16][::-1][:9] != key[:9]:
            raise StorageError("damaged record")
        return decode_blte(record[RECORD_HEADER:])

    def read(self, key):
        stored = self.encoding.get(key)
        if stored is None:
            raise StorageError("unknown content key")
        return self.read_stored(stored)

    def folder(self, name):
        return parse_folder(self.read(self.root[name]))
