from pathlib import Path
import tempfile
import unittest

from data_inventory import inspect_data, TARGET


class DataInventoryTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "Diablo III.exe").touch()
        self.key = "ab" * 16
        self.manifest = self.root / ".build.info"
        self.manifest.write_text(f"Active|Version|Build Key\n1|{TARGET}|{self.key}\n")
        self.config = self.root / "Data/config/ab/ab" / self.key
        self.config.parent.mkdir(parents=True)
        self.config.write_text(f"build-uid = d3\nbuild-name = 99920_Win32_2_8_0_RC\n"
                               f"root = {self.key}\nencoding = {self.key} {self.key}\n")
        self.store = self.root / "Data/data"
        self.store.mkdir()

    def test_counts_only(self):
        self.assertEqual(inspect_data(self.root)["status"], "storage_incomplete")
        for name in ("example.idx", "data.000", "data.bad"):
            (self.store / name).write_bytes(b"x")
        self.assertEqual(inspect_data(self.root),
                         {"status": "metadata_ready", "version": TARGET, "indexes": 1, "archives": 1})

    def test_config_and_manifest_must_agree(self):
        self.config.write_text(self.config.read_text().replace("99920", "99921"))
        self.assertEqual(inspect_data(self.root)["status"], "config_mismatch")
        self.manifest.write_text(self.manifest.read_text().replace(TARGET, "2.7.7.1"))
        self.assertEqual(inspect_data(self.root)["status"], "unsupported_build")

    def test_invalid_reference(self):
        self.manifest.write_text(self.manifest.read_text().replace(self.key, "../invalid"))
        self.assertEqual(inspect_data(self.root), {"status": "metadata_unavailable"})
