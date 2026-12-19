import struct
import unittest

from compare_definitions import Comparison, read_contents, read_layouts, read_sizes

# A console type with a hashed name, a number, a rounded float and a list.
LAYOUT = """group\t7\tSample\t0\t3\t0\t0\t0\t0
type\t0\tSample\t40\t-1
field\t1\t-1\t0\t0\t-1\t7340032\t-1\t-1
field\t1\t-1\t4\t0\t-1\t1\t-1\t-1
field\t2\t-1\t8\t0\t-1\t1\t-1\t-1
field\t3\t-1\t16\t0\t-1\t0\t-1\t-1
field\t4\t1\t24\t-8\t-1\t33\t-1\t-1
type\t1\tDT_INT\t-1\t-1
type\t2\tDT_FLOAT\t-1\t-1
type\t3\tSerializeData\t8\t-1
type\t4\tDT_VARIABLEARRAY\t-1\t-1
""".splitlines()


def pc(number, ratio, values):
    return (b"readable name".ljust(64, b"\0") + struct.pack("<ifII", number, ratio, 88, 4 * len(values)) +
            bytes(8) + struct.pack(f"<{len(values)}i", *values))


def console(number, ratio, values):
    return (struct.pack("<iifiII", 1234, number, ratio, 0, 40, 4 * len(values)) + bytes(16) +
            struct.pack(f"<{len(values)}i", *values))


class CompareDefinitionsTests(unittest.TestCase):
    def setUp(self):
        self.groups, types = read_layouts(LAYOUT)
        table = bytes(4) + b"Sample".ljust(64, b"\0") + struct.pack("<257I", 88, 0, 64, 68, 72, 80, *[0] * 251)
        self.comparison = Comparison(types, read_sizes(table))

    def compare(self, left, right):
        self.comparison.walk("Sample", 0, left, 0, right, 0)
        return dict(self.comparison.differences)

    def test_layouts(self):
        self.assertEqual(self.groups[7], {"name": "Sample", "type": 0, "pc_version": 3})
        self.assertEqual(self.comparison.match(0), (88, [(1, 64), (2, 68), (3, 72), (4, 80)]))

    def test_moved_fields_are_equal(self):
        self.assertEqual(self.compare(pc(5, 0.5, [1, 2]), console(5, 0.5, [1, 2])), {})

    def test_differences(self):
        self.assertEqual(self.compare(pc(5, 0.5, [1, 2]), console(6, 0.50001, [1, 3])),
                         {("Sample", "Sample#1"): 1, ("Sample", "Sample#4"): 1})
        self.assertEqual(self.comparison.rounding["Sample"], 1)

    def test_list_length(self):
        self.assertEqual(self.compare(pc(5, 0.5, [1, 2]), console(5, 0.5, [1])), {("Sample", "Sample#4 count"): 1})

    def test_contents(self):
        present, offsets, complete = [0] * 70, [0] * 70, [0] * 70
        present[1], complete[1], complete[3] = 2, 2, 9
        for group in range(2, 70):
            offsets[group] = 28
        data = struct.pack("<211I", *present, *offsets, *complete, 99) + struct.pack("<iiIiiI", 1, 10, 0, 1, 11, 2)
        numbers, full = read_contents(data + b"a\0b\0")
        self.assertEqual((numbers[1], numbers[3], full[3]), ([10, 11], [], 9))


if __name__ == "__main__":
    unittest.main()
