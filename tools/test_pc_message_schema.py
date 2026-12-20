"""Synthetic validation cases for the local PC descriptor catalog."""

import tempfile
import unittest
from pathlib import Path

from pc_message_schema import load_schema


TABLE = "\n".join((
    "hash\t123",
    "type\t0\tHeader\t1",
    "field\t1\t1\t0\t0\t10\t1\t-1\t0\t0",
    "type\t1\tInteger\t0",
    "message\t7\t0",
)) + "\n"


class PcMessageSchema(unittest.TestCase):
    def load(self, content):
        with tempfile.TemporaryDirectory() as scratch:
            path = Path(scratch) / "private.tsv"
            path.write_text(content, encoding="ascii")
            return load_schema(path)

    def test_resolution_and_rejection(self):
        schema = self.load(TABLE)
        self.assertEqual(schema.resolve(7).name, "Header")
        self.assertEqual(schema.resolve(7).fields, ((1, 1),))
        self.assertIsNone(schema.resolve(8))
        for bad in (
            TABLE.replace("message\t7\t0", "message\t7\t2"),
            TABLE.replace("field\t1\t1", "field\t3\t1"),
            TABLE + "message\t7\t0\n",
            TABLE.replace("hash\t123\n", ""),
        ):
            with self.subTest(bad=bad):
                with self.assertRaises(ValueError):
                    self.load(bad)


if __name__ == "__main__":
    unittest.main()
