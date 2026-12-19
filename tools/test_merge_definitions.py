import struct
import unittest

from compare_definitions import read_layouts, read_sizes
from merge_definitions import Keep, Merger, convert_marker_set, merge_tables, name_hash, pair_difficulties, read_tags, write_tags

# One table with named rows: a number, an asset, a row reference and a tag list.
LAYOUT = """group\t20\tTable\t0\t3\t0\t0\t0\t9
type\t0\tTable\t16\t-1
field\t1\t-1\t0\t0\t-1\t0\t-1\t-1
type\t1\tRows\t16\t-1
field\t2\t-1\t0\t0\t-1\t0\t-1\t-1
field\t3\t4\t8\t-8\t-1\t33\t-1\t-1
type\t2\tSerializeData\t8\t-1
type\t3\tDT_VARIABLEARRAY\t-1\t-1
type\t4\tRow\t48\t-1
field\t2\t-1\t0\t0\t-1\t7340032\t-1\t-1
field\t3\t5\t8\t-8\t-1\t7340064\t-1\t-1
field\t6\t-1\t16\t0\t-1\t1\t-1\t-1
field\t7\t-1\t20\t0\t-1\t1\t-1\t-1
field\t8\t-1\t24\t0\t-1\t1\t-1\t-1
field\t2\t-1\t32\t0\t-1\t0\t-1\t-1
field\t9\t-1\t40\t-8\t-1\t33\t-1\t-1
type\t5\tDT_BYTE\t-1\t-1
type\t6\tDT_INT\t-1\t-1
type\t7\tDT_SNO\t-1\t-1
type\t8\tDT_GBID\t-1\t-1
type\t9\tDT_TAGMAP\t-1\t-1
""".splitlines()


def tags(**values):
    return struct.pack("<I", len(values)) + b"".join(struct.pack("<III", 0, int(tag[1:]), value)
                                                     for tag, value in values.items())


def pc(*rows):
    body, tail = struct.pack("<II8x", 16, 296 * len(rows)), b""
    for name, number, asset, row, data in rows:
        at = 16 + 296 * len(rows) + len(tail)
        body += name.encode().ljust(256, b"\0") + struct.pack("<iII4xII8x8x", number, asset, row, at, len(data))
        tail += data
    return body + tail


def console(*rows):
    body, tail = struct.pack("<II8x", 16, 48 * len(rows)), b""
    for name, number, asset, row, data in rows:
        at = 16 + 48 * len(rows) + len(tail)
        body += struct.pack("<II8xiII4xII8x", at, len(name) + 1, number, asset, row, at + len(name) + 1, len(data))
        tail += name.encode() + b"\0" + data
    return body + tail


class MergeDefinitionsTests(unittest.TestCase):
    def setUp(self):
        self.groups, types = read_layouts(LAYOUT)
        table = bytes(4)
        for name, values in (("Row", (296, 0, 256, 260, 264, 272, 280)),):
            table += name.encode().ljust(64, b"\0") + struct.pack("<257I", *values, *[0] * (257 - len(values)))
        self.merger = Merger(types, read_sizes(table), {70, 71}, {name_hash("Sword"), name_hash("Axe")})
        self.notes = []

    def merge(self, left, right):
        return merge_tables(self.merger, self.groups[20], left, right, lambda *note: self.notes.append(note))

    def test_rows_match_by_name(self):
        old = tags(t1=5)
        out, changes, kept = self.merge(pc(("Axe", 9, 71, name_hash("sword"), old), ("Only", 1, 70, 0, old),
                                           ("Sword", 2, 70, 0, old)),
                                        console(("Sword", 1, 70, 0, old), ("Axe", 1, 70, 0, old)))
        self.assertEqual((changes, kept), (4, 0))
        self.assertEqual(out, console(("Sword", 2, 70, 0, old), ("Axe", 9, 71, name_hash("Sword"), old)))
        self.assertEqual(self.notes, [("Row: 1 rows that only PC has", "left out")])

    def test_a_row_with_an_unknown_reference_stays_whole(self):
        old = tags(t1=5)
        right = console(("Sword", 1, 70, 0, old), ("Axe", 1, 70, 0, old))
        for asset, row in ((99, 0), (70, 1234)):
            out, changes, kept = self.merge(pc(("Sword", 2, asset, row, old), ("Axe", 1, 70, 0, old)), right)
            self.assertEqual((bytes(out), changes, kept), (right, 0, 1))
        self.assertIn("kept console", self.notes[0][1])

    def test_changed_tags_go_to_the_end(self):
        right = console(("Sword", 1, 70, 0, tags(t1=5, t2=6)))
        out, changes, _ = self.merge(pc(("Sword", 1, 70, 0, tags(t1=5, t2=8, t3=0))), right)
        self.assertEqual(changes, 1)
        first, size = struct.unpack_from("<II", out, 48)
        self.assertGreaterEqual(first, len(right))
        self.assertEqual(bytes(out[first:first + size]), tags(t1=5, t2=8))
        self.assertEqual(self.merger.loose, [(3, struct.pack("<I", 0))])

    def test_formula_tags(self):
        formula = struct.pack("<II5IIII", 4, 7, 0, 0, 0, 0, 0, 2, 0, 12) + b"0\0\0\0" + bytes(12)
        data = struct.pack("<I", 2) + formula + struct.pack("<III", 0, 8, 1)
        self.assertEqual(list(read_tags(data)), [7, 8])
        self.assertEqual(write_tags(read_tags(data)), data)

    def test_marker_sets_are_converted_whole(self):
        def pc_set(kind, asset):
            link = b"Door".ljust(128, b"\0") + b"Group".ljust(128, b"\0")
            marker = (b"Chest".ljust(128, b"\0") + struct.pack("<i7f", 3, *range(7)) + struct.pack("<iI", kind, asset) +
                      struct.pack("<II8xi", 408, 16, 1) + struct.pack("<II12x", 424, 256))
            return (bytes(12) + struct.pack("<II", 200, 208)).ljust(200, b"\0") + marker + tags(t1=5) + link

        out = convert_marker_set(pc_set(1, 70), {70})
        at, size = struct.unpack_from("<II", out, 12)
        self.assertEqual(size, 88)
        self.assertEqual(struct.unpack_from("<IIi7fiI", out, at), (name_hash("Chest"), 0, 3, *range(7), 1, 70))
        first, size = struct.unpack_from("<II", out, at + 48)
        self.assertEqual(out[first:first + size], tags(t1=5))
        first, size = struct.unpack_from("<II", out, at + 68)
        self.assertEqual(struct.unpack_from("<II", out, first), (name_hash("Door"), name_hash("Group")))
        with self.assertRaises(Keep):
            convert_marker_set(pc_set(1, 99), {70})
        convert_marker_set(pc_set(23, 99), {70})  # A light is none of the server's business.

    def test_difficulty_rows_shift_by_one(self):
        levels = [2.0 + level for level in range(20)]
        row = struct.Struct("<2f24x")
        left = row.pack(0, 0) * 2 + b"".join(row.pack(level, 1) for level in levels[1:])
        right = b"".join(row.pack(level, 1) for level in levels) + row.pack(0, 0)
        rows = [32 * at for at in range(21)]
        pairs = pair_difficulties(left, rows, right, rows)
        self.assertEqual((pairs[0], len(pairs)), ((64, 32, "level 1"), 19))
        with self.assertRaises(Keep):
            pair_difficulties(right, rows, right, rows)


if __name__ == "__main__":
    unittest.main()
