import tempfile
import unittest
from datetime import datetime, timezone
from pathlib import Path

from check_sql import check, promote


class CheckSql(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.write("base/characters/heroes.sql", "CREATE TABLE heroes (id INTEGER);\n")
        self.write("base/world/settings.sql", "CREATE TABLE settings (name TEXT);\nCREATE INDEX s ON settings (name);")

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="ascii", newline="\n")
        return path

    def test_repository_files_pass(self):
        self.assertEqual(check(Path(__file__).resolve().parent.parent / "sql"), [])

    def test_clean_tree(self):
        self.write("updates/characters/2026_12_20_120000_level.sql",
                   "-- 'DROP' in a comment is fine\nUPDATE heroes SET id = id WHERE id = 1;")
        self.write("updates/pending_world/1_clear.sql", "DELETE FROM settings;")
        self.assertEqual(check(self.root), [])

    def test_rules(self):
        self.write("base/characters/rows.sql", "INSERT INTO heroes VALUES (1);")
        self.write("updates/characters/undated.sql", "UPDATE heroes SET id = 2 WHERE id = 1;")
        self.write("updates/pending_characters/wipe.sql", "DELETE FROM heroes;")
        self.write("updates/pending_characters/pragma.sql", "PRAGMA journal_mode = DELETE;")
        self.write("updates/pending_ghost/x.sql", "SELECT 1;")
        self.write("stray.sql", "SELECT 1;")
        self.write("updates/pending_characters/bad name.sql", "SELECT 1;")
        (self.root / "updates/pending_characters/unicode.sql").write_bytes("SELECT '\u2603';".encode())
        problems = "\n".join(check(self.root))
        for expected in ("base/characters/rows.sql: base files hold only",
                         "undated.sql: a merged update is named",
                         "wipe.sql: a destructive statement",
                         "pragma.sql: ATTACH, DETACH",
                         "pending_ghost/x.sql: no base folder",
                         "stray.sql: not in base",
                         "bad name.sql: the name may only use",
                         "unicode.sql: the file is not ASCII"):
            self.assertIn(expected, problems)

    def test_destructive_mark(self):
        self.write("updates/pending_characters/wipe.sql", "-- check-sql: destructive\nDROP TABLE heroes;")
        self.assertEqual(check(self.root), [])

    def test_promote_keeps_order(self):
        self.write("updates/pending_characters/2_second.sql", "UPDATE heroes SET id = 2 WHERE id = 1;")
        self.write("updates/pending_characters/1_first.sql", "UPDATE heroes SET id = 1 WHERE id = 2;")
        moved = promote(self.root, datetime(2026, 12, 20, 18, 30, tzinfo=timezone.utc))
        self.assertEqual([path.name for path in moved],
                         ["2026_12_20_183000_00_first.sql", "2026_12_20_183000_01_second.sql"])
        self.assertEqual(list((self.root / "updates/pending_characters").iterdir()), [])
        self.assertEqual(check(self.root), [])


if __name__ == "__main__":
    unittest.main()
