import hashlib
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from casc_storage import (EncryptedBlock, FOLDER_MAGIC, ROOT_MAGIC, Storage, StorageError, decode_blte, parse_folder,
                          parse_index)


def blte(*blocks):
    table = b"".join(struct.pack(">II", len(packed), size) + hashlib.md5(packed).digest() for packed, size in blocks)
    header = b"BLTE" + struct.pack(">I", 12 + len(table)) + b"\x0f" + len(blocks).to_bytes(3, "big") + table
    return header + b"".join(packed for packed, _ in blocks)


def plain(data):
    return blte((b"N" + data, len(data)))


def key(text):
    return hashlib.md5(text.encode()).digest()


class CascStorageTests(unittest.TestCase):
    def build(self, root):
        """Write a tiny storage with one folder that holds one definition."""
        folder = (struct.pack("<II", FOLDER_MAGIC, 1) + key("asset") + struct.pack("<I", 42) +
                  struct.pack("<I", 0) + struct.pack("<I", 1) + key("asset") + b"Sample.dat\0")
        names = struct.pack("<II", ROOT_MAGIC, 1) + key("folder") + b"Base\0"
        contents = {"asset": b"definition" * 9, "folder": folder, "root": names}
        page = b"".join(struct.pack("<H", 1) + struct.pack(">I", len(data)) + key(name) + key("stored " + name)
                        for name, data in contents.items())
        encoding = (b"EN\x01\x10\x10" + struct.pack(">HHII", 1, 1, 1, 1) + b"\0" + struct.pack(">I", 0) +
                    bytes(32) + page.ljust(1024, b"\0"))
        contents["encoding"] = encoding
        archive, entries = b"", b""
        for name, data in contents.items():
            stored = key("stored " + name)
            record = stored[::-1] + bytes(14) + plain(data)
            entries += stored[:9] + len(archive).to_bytes(5, "big") + struct.pack("<I", len(record))
            archive += record
        index = struct.pack("<II", 16, 0) + struct.pack("<HBBBBBBQ", 7, 0, 0, 4, 5, 9, 30, 0)
        index = index.ljust(32, b"\0") + struct.pack("<II", len(entries), 0) + entries
        build = "ab" * 16
        (root / ".build.info").write_text(f"Active!DEC:1|Build Key!HEX:16|Version!STRING:0\n1|{build}|9.9.9.1\n")
        config = root / "Data/config/ab/ab" / build
        config.parent.mkdir(parents=True)
        config.write_text(f"root = {key('root').hex()}\n"
                          f"encoding = {key('encoding').hex()} {key('stored encoding').hex()}\n")
        files = root / "Data/data"
        files.mkdir()
        (files / "0000000001.idx").write_bytes(index)
        (files / "data.000").write_bytes(archive)

    def test_reads_a_definition(self):
        with tempfile.TemporaryDirectory() as folder:
            self.build(Path(folder))
            storage = Storage(folder)
            self.assertEqual(storage.version, "9.9.9.1")
            assets, parts, files = storage.folder("Base")
            self.assertEqual(storage.read(assets[42]), b"definition" * 9)
            self.assertEqual((parts, files), ({}, {"Sample.dat": key("asset")}))
            with self.assertRaises(StorageError):
                storage.read(key("unknown"))

    def test_blocks(self):
        packed = b"Z" + zlib.compress(b"second")
        self.assertEqual(decode_blte(blte((b"Nfirst ", 6), (packed, 6))), b"first second")
        self.assertEqual(decode_blte(b"BLTE" + bytes(4) + b"Nwhole"), b"whole")
        with self.assertRaises(EncryptedBlock):
            decode_blte(blte((b"Esecret", 6)))

    def test_damage_is_reported(self):
        data = bytearray(plain(b"content"))
        data[-1] ^= 1
        for broken in (bytes(data), plain(b"content")[:-2], b"nothing here"):
            with self.assertRaises(StorageError):
                decode_blte(broken)
        with self.assertRaises(StorageError):
            parse_index(bytes(64))
        with self.assertRaises(StorageError):
            parse_folder(bytes(8))


if __name__ == "__main__":
    unittest.main()
