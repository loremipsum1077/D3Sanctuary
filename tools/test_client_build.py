import tempfile
import unittest
from pathlib import Path

from client_build import inspect_install


class ClientBuildTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def manifest(self, rows):
        (self.root / ".build.info").write_text(
            "Version!STRING:0|Active!DEC:1|Extra!STRING:0\n" + rows,
            encoding="utf-8-sig",
        )

    def test_browser_only(self):
        (self.root / "BlizzardBrowser.app").mkdir()
        self.manifest("1.2.3.4|1|private")
        self.assertEqual(inspect_install(self.root), {"status": "client_missing"})

    def test_windows_output_allowlist(self):
        (self.root / "x64").mkdir()
        (self.root / "x64/Diablo III64.exe").touch()
        self.manifest("1.2.3.4|0|private\n1.2.3.5|1|private")
        self.assertEqual(inspect_install(self.root), {
            "status": "candidate", "platforms": ["Windows"], "version": "1.2.3.5"
        })

    def test_ambiguous_or_inactive(self):
        (self.root / "Diablo III.exe").touch()
        for rows in ("1.2.3.4|1|a\n1.2.3.5|1|b", "1.2.3.4|0|a"):
            self.manifest(rows)
            self.assertEqual(inspect_install(self.root)["status"], "no_unique_active_build")

    def test_missing_or_malformed(self):
        app = self.root / "Diablo III.app/Contents"
        app.mkdir(parents=True)
        (app / "Info.plist").touch()
        expected = {"platforms": ["macOS"], "status": "manifest_unavailable"}
        self.assertEqual(inspect_install(self.root), expected)
        for rows in ("private|1|a", "1.2.3.4|1", "1.2.3.4|1|a\ninvalid|1|b"):
            self.manifest(rows)
            self.assertEqual(inspect_install(self.root), expected)
