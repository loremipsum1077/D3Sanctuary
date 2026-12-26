"""Black-box checks for the launcher contract, using only scratch state."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

EXE = sys.argv.pop(1)
FAKE = sys.argv.pop(1)


class Management(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name) / "Portal \u2603"

    def check(self, line, command, code, rc):
        self.assertNotIn("Portal", line)
        event = self.event = json.loads(line)
        self.assertEqual(event["schema"], 1)
        self.assertEqual(event["command"], command)
        self.assertEqual(event["code"], code)
        self.assertIs(event["ok"], rc == 0)
        self.assertIs(event["playable"], False)
        if command == "doctor":
            self.assertIs(event["nativeData"], True)
            self.assertEqual(event["capabilities"], {
                "synthetic": True, "retail": False, "nsd3recomp": False, "saves": True, "play": True})
        return event["state"]

    def call(self, command, code, rc=0, *args):
        result = subprocess.run(
            [EXE, command, "--json", "--data-dir", self.root, *args],
            capture_output=True, text=True, timeout=6)
        self.assertEqual(result.returncode, rc, result.stdout)
        self.assertEqual(result.stderr, "")
        lines = result.stdout.splitlines()
        if command != "play":
            self.assertEqual(len(lines), 1, result.stdout)
        return self.check(lines[-1], command, code, rc)

    def configure(self, **sources):
        self.root.mkdir(parents=True, exist_ok=True)
        (self.root / "data-sources.json").write_text(
            json.dumps({"Schema": 1, "Sources": sources}), encoding="utf-8")

    def test_index_and_console_discovery(self):
        import struct
        for platform, folder in [("Switch", "game/romfs"), ("PS4", "CUSA12345")]:
            base = self.root / platform
            game = base / folder
            update = game if platform == "Switch" else base / "CUSA12345-patch"
            for path in (game / "CPKs/Common.cpk", update / "CPKs/Common.cpk",
                         update / "Update/CPKs/Patch2_7_7.cpk"):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"fixture")
            index = bytearray(844)
            struct.pack_into("<I", index, 25 * 4, 1)
            index.extend(struct.pack("<III", 25, 42, 0) + b"example\0")
            toc = update / "coretoc.dat"
            toc.write_bytes(index)
            self.configure(Platform=platform, Base=str(base))
            args = ("--record", "sno.25/42")
            self.call("data", "indexed_only", 3, *args)
            self.assertEqual((self.event["indexed"], self.event["missing"]), (1, 1))
            record = update / "metadata/Monster/unit.mon"
            record.parent.mkdir(parents=True)
            record.write_bytes(struct.pack("<5I", 0xdeadbeef, 1, 0, 0, 42))
            self.assertEqual(self.call("data", "record_loaded", 0, *args), "loose")
            self.assertEqual(self.event["missing"], 0)
            toc.write_bytes(index[:-1])
            self.call("data", "invalid_provider", 5)
            toc.unlink()
            (update / "Update/CPKs/Patch2_7_7.cpk").unlink()
            self.call("data", "invalid_provider", 5)

    def test_pack_rules(self):
        folder = self.root / "packs \U0001f331"
        folder.mkdir(parents=True)
        self.configure(Packs=str(folder))
        def pack(owner, entry):
            return json.dumps(dict(schema=1, pack=owner, datasets={"test": {"item": entry}}))
        (folder / "a.json").write_text(pack("a", {"value": 1}))
        (folder / "value.dat").write_bytes(b"fixture")
        path = folder / "b.json"
        path.write_text(pack("b", {"file": "value.dat", "replaces": "a"}))
        self.assertEqual(self.call("data", "record_loaded", 0, "--record", "test/item"), "pack_file")
        self.assertEqual((self.event["providers"], self.event["bytes"]), (2, 7))
        for bad in [pack("b", {"value": 2}), pack("b", {"file": "../value.dat", "replaces": "a"}),
                    pack("a", {"value": 2, "replaces": "a"}),
                    pack("b", {"value": {"$definition": "scene"}, "replaces": "a"}),
                    pack("b", {"value": 1, "replaces": "a"}).replace('"value"', '"value": 2, "v\\u0061lue"')]:
            path.write_text(bad)
            self.call("data", "invalid_provider", 5)
        self.configure(Packs=str(folder), PackOrder=[dict(File="a.json", Enabled=True)])
        self.call("data", "data_ready")
        self.assertEqual(self.event["custom"], 1)

    def test_scene_and_balance_pack(self):
        folder = self.root / "packs"
        folder.mkdir(parents=True)
        self.configure(Packs=str(folder))
        def typed(kind, **fields):
            return {"value": {"$definition": kind, **fields}}
        datasets = {
            "sno.33": {"1": typed("scene", bounds=[0, 0, 0, 8, 8, 8], rows=[2])},
            "sno.24": {"2": typed("markers", broadcast=2, rows=[[1, 1, 1]])},
            "sno.1": {"3": typed("actor", bounds=[2, 1, 4], state=4)},
            "sno.4": {"4": typed("state", decisions=[[{"priority": 1}]])},
            "sno.20": {"5": typed("salvage", rows=[[-1, -1, -1, -1]])},
        }
        path = folder / "scene.json"
        path.write_text(json.dumps(dict(schema=1, pack="scene", datasets=datasets)))
        self.call("data", "data_ready", 0, "--validate")
        self.assertEqual((self.event["usable"], self.event["inactive"]), (4, 1), self.event)

    def test_example_pack(self):
        self.configure(Packs=str(Path(__file__).resolve().parents[1] / "examples/packs"))
        self.call("data", "data_ready", 0, "--validate")
        self.assertEqual((self.event["custom"], self.event["usable"]), (5, 5))
        self.assertEqual(list(self.root.iterdir()), [self.root / "data-sources.json"])

    def test_data_provider(self):
        import struct
        self.root.mkdir()
        def field(value):
            raw = value.encode("utf-8")
            return struct.pack("<I", len(raw)) + raw

        def manifest(name, rows):
            (self.root / name).write_bytes(b"D3P1" + struct.pack("<I", len(rows)) + b"".join(rows))

        key = field("sno.25/10")
        resource = self.root / "monster.bin"
        manifest("console.d3p", [bytes([0]) + key, bytes([0]) + field("sno.25/11"),
                 bytes([1]) + key + field("Switch") + field(str(resource))])
        args = ("--record", "sno.25/10")
        self.assertEqual(self.call("data", "data_ready"), "catalog")
        self.call("data", "record_unreadable", 5, *args)
        self.call("data", "indexed_only", 3, "--record", "sno.25/11")
        self.call("data", "record_missing", 3, "--record", "sno.25/12")
        first = bytes([2]) + key + field("orchard") + field('{"health":10}')
        second = bytes([3]) + key + field("garden") + field(str(resource))
        manifest("packs.d3p", [first, second])
        self.assertEqual(self.call("data", "record_loaded", 0, *args), "pack_json")
        manifest("packs.d3p", [second, first])
        self.call("data", "record_unreadable", 5, *args)
        resource.write_bytes(struct.pack("<5I", 0xDEADBEEF, 1, 0, 0, 10))
        self.assertEqual(self.call("data", "record_loaded", 0, *args), "pack_file")
        manifest("packs.d3p", [])
        self.assertEqual(self.call("data", "record_loaded", 0, *args), "loose")
        resource.write_bytes(struct.pack("<5I", 0xDEADBEEF, 1, 0, 0, 11))
        self.call("data", "record_unreadable", 5, *args)
        manifest("packs.d3p", [first[:-1]])
        self.call("data", "invalid_provider", 5)

    def test_definition_selection(self):
        import struct
        base = self.root / "export"
        tables = base / "GameBalance"
        tables.mkdir(parents=True)
        data = bytearray(584)
        struct.pack_into("<II", data, 0, 0xDEADBEEF, 2466)
        struct.pack_into("<I", data, 16, 10)
        struct.pack_into("<I", data, 28, 28)
        struct.pack_into("<II", data, 328, 568, 32)
        data.extend(struct.pack("<6fII", 1, 1, 0, 0, 0, 1, 0, 0))
        (tables / "sample.gam").write_bytes(data)
        packs = self.root / "packs"
        packs.mkdir()
        order = []
        for n in [2, 3]:
            value = {"$definition": "difficulty", "rows": [{"scalars": [2, 1, 0, 0, 0, 1]}] * n}
            pack = {"schema": 1, "pack": f"p{n}", "datasets": {"sno.20": {"10": {"value": value}}}}
            name = f"p{n}.json"
            (packs / name).write_text(json.dumps(pack))
            order.append({"File": name, "Enabled": True})
        def lookup(platform, expected):
            sources = dict(Platform=platform, Base=str(base), Packs=str(packs), PackOrder=order)
            (self.root / "data-sources.json").write_text(json.dumps(dict(Schema=1, Sources=sources)))
            self.call("data", "record_loaded", 0, "--record", "sno.20/10")
            self.assertEqual(self.event["rows"], expected)
            self.assertEqual(self.event["usable"], 1)
            self.assertEqual(self.event["state"], "loose" if expected == 1 else "pack_json")
        lookup("PS4", 2)
        order.reverse()
        lookup("Switch", 3)
        for choice in order:
            choice["Enabled"] = False
        for platform in ["Switch", "PS4"]:
            lookup(platform, 1)
        self.call("data", "data_ready", 0, "--validate")
        self.assertEqual(self.event["parsed"], 1)

    def test_gameplay_definitions(self):
        import struct
        base = self.root / "export"
        packs = self.root / "packs"
        packs.mkdir(parents=True)
        def write(group, version, sno, body):
            folder = base / group
            folder.mkdir(parents=True, exist_ok=True)
            struct.pack_into("<I", body, 0, sno)
            (folder / "sample.bin").write_bytes(struct.pack("<4I", 0xDEADBEEF, version, 0, 0) + body)
        def configure(platform):
            sources = dict(Platform=platform, Base=str(base) if platform != "None" else "",
                           Packs=str(packs) if any(packs.iterdir()) else "")
            (self.root / "data-sources.json").write_text(json.dumps(dict(Schema=1, Sources=sources)))
        def record(group, sno):
            self.call("data", "record_loaded", 0, "--record", f"sno.{group}/{sno}")
            return self.event
        def pack(records):
            (packs / "example.json").write_text(json.dumps(dict(schema=1, pack="example", datasets=records)))

        # One chain spans monster -> behavior -> state and monster -> treasure -> item.
        for platform, shift in [("PS4", 0), ("Switch", 1)]:
            table = bytearray(1368) + b"Ab\0"
            struct.pack_into("<i", table, 12, 2)
            struct.pack_into("<II", table, 40, 568, 800)
            struct.pack_into("<II", table, 568, 1368, 3)
            struct.pack_into("<4i", table, 568 + 136, -1, -1, -1, -1)
            write("GameBalance", 2466 + shift, 10, table)
            treasure = bytearray(56 + 132)
            struct.pack_into("<I", treasure, 28, 1)
            struct.pack_into("<II", treasure, 40, 56, 132)
            struct.pack_into("<iifi", treasure, 56, 2, -1, 1.0, 1)
            struct.pack_into("<i", treasure, 56 + 32, 3299)
            write("TreasureClass", 58 + shift, 11, treasure)
            state = bytearray(64 + 184)
            struct.pack_into("<II", state, 32, 64, 184)
            struct.pack_into("<i", state, 64 + 156, 42)
            write("AIState", 34 + shift, 12, state)
            behavior = bytearray(48)
            struct.pack_into("<8i", behavior, 12, 12, *([-1] * 7))
            write("AIBehavior", 20 + shift, 13, behavior)
            monster = bytearray(0x558)
            struct.pack_into("<5i", monster, 0x39c, -1, 11, -1, -1, -1)
            struct.pack_into("<6i", monster, 0x3dc, 13, *([-1] * 5))
            struct.pack_into("<i", monster, 0x548, -1)
            write("Monster", 1498 + shift, 14, monster)
            configure(platform)
            self.call("data", "data_ready", 0, "--validate")
            self.assertEqual(self.event["usable"], 5, self.event)
            self.assertEqual(record(25, 14)["references"], 2)
            self.assertEqual(record(4, 12)["rows"], 1)
            struct.pack_into("<I", state, 32, 0xfffffff0)
            write("AIState", 34 + shift, 12, state)
            self.assertEqual(record(4, 12)["invalid"], 1)
            self.assertEqual(record(25, 14)["unresolved"], 1)
            self.call("data", "data_ready", 0, "--validate")
            self.assertEqual(self.event["invalid"], 1)
            self.assertEqual(self.event["blocked"], 2)
            self.assertEqual(self.event["issues"][0]["record"], "sno.4/12")
            self.assertFalse(self.event["issues"][0]["custom"])
            self.assertEqual(self.event["issues"][1]["dependency"], "sno.3/13")

        def value(kind, **fields):
            return {"value": {"$definition": kind, **fields}}
        records = {"sno.4": {"12": value("state", decisions=[
            [{"priority": 1, "conditions": [{"kind": 1, "parameters": [2.5]}], "power": 42}],
            [{"nextState": 1, "cooldown": 3}]])}}
        pack(records)
        configure("Switch")
        self.assertEqual(record(25, 14)["usable"], 1)
        self.assertEqual(record(4, 12)["rows"], 2)
        records.update({
            "sno.3": {"13": value("behavior", states=[12])},
            "sno.25": {"14": value("monster", behaviors=[13], treasure=[-1, 11], skills=[{"max": 5}])},
            "sno.20": {"10": value("items", rows=[dict(gbid=3299, level=1, actor=2, stack=10)])},
            "sno.52": {"11": value("treasure", rows=[dict(kind=0, child=15)]),
                       "15": value("treasure", rows=[dict(kind=2, item=3299, quantity=2)])}
        })
        pack(records)
        configure("None")
        self.call("data", "data_ready", 0, "--validate")
        self.assertEqual(self.event["usable"], 6, self.event)
        records["sno.52"]["15"] = value("treasure", rows=[dict(kind=2, item=7)])
        pack(records)
        self.assertEqual(record(52, 15)["unresolved"], 1)
        self.assertEqual(self.event["definitionStatus"], "unresolved")
        self.assertEqual(self.event["issues"][0], dict(record="sno.52/15", owner="example",
            custom=True, status="unresolved", dependency="gbid/7", reason="item"))
        records["sno.52"]["15"] = value("treasure", rows=[dict(kind=0, child=11)])
        pack(records)
        self.assertEqual(record(25, 14)["unresolved"], 1)


    def start(self):
        process = subprocess.Popen(
            [EXE, "start", "--synthetic", "--json", "--data-dir", self.root],
            stdout=subprocess.PIPE, text=True)

        def cleanup():
            if process.poll() is None:
                process.kill()
            process.wait(timeout=5)
            process.stdout.close()

        self.addCleanup(cleanup)
        self.assertEqual(self.check(process.stdout.readline(), "start", "started", 0),
                         "synthetic")
        return process

    def test_invalid_config_prevents_start(self):
        self.call("setup", "configured")
        (self.root / "data-sources.json").write_text("invalid")
        self.call("start", "data_setup_failed", 5, "--synthetic")
        self.assertFalse((self.root / "heartbeat").exists())
        self.assertFalse(list(self.root.glob("provider-*")))

    def test_configured_start(self):
        import struct
        self.call("setup", "configured")
        source = self.root / "loose"
        monsters = source / "Monster"
        monsters.mkdir(parents=True)
        (monsters / "10.mon").write_bytes(struct.pack("<5I", 0xDEADBEEF, 1, 0, 0, 10))
        packs = self.root / "packs"
        packs.mkdir()
        def write_pack(name, value):
            contents = {"schema": 1, "pack": name, "datasets": {"sno.25": {"10": {"value": value}}}}
            (packs / (name + ".json")).write_text(json.dumps(contents))

        write_pack("first", 1)
        write_pack("second", 1234)
        choices = [{"File": name + ".json", "Enabled": True} for name in ("first", "second")]
        config = {"Platform": "Loose", "Base": str(source), "Packs": str(packs), "PackOrder": choices}
        def save():
            (self.root / "data-sources.json").write_text(json.dumps({"Schema": 1, "Sources": config}))

        save()
        # A real configuration always supersedes obsolete launcher tables.
        (self.root / "packs.d3p").write_bytes(b"stale")
        args = ("--record", "sno.25/10")
        self.assertEqual(self.call("data", "record_loaded", 0, *args), "pack_json")
        self.assertEqual((self.event["bytes"], self.event["providers"]), (1, 3))
        choices.reverse()
        save()
        self.call("data", "record_loaded", 0, *args)
        self.assertEqual(self.event["bytes"], 4)
        proc = self.start()
        self.assertEqual((self.event["custom"], self.event["loose"]), (1, 0))
        self.assertFalse(list(self.root.glob("provider-*")))
        self.call("stop", "stopped")
        self.assertEqual(proc.wait(timeout=5), 0)
        self.assertFalse(list(self.root.glob("provider-*")))
        (packs / "first.json").write_text("broken")
        self.call("start", "data_setup_failed", 5, "--synthetic")
        for choice in choices:
            choice["Enabled"] = False
        save()
        proc = self.start()
        self.assertEqual((self.event["custom"], self.event["loose"]), (0, 1))
        self.assertEqual(self.call("data", "record_loaded", 0, *args), "loose")
        self.call("stop", "stopped")
        self.assertEqual(proc.wait(timeout=5), 0)
        self.assertFalse(list(self.root.glob("provider-*")))

        fonts = source / "Font"
        for locale in ("frFR", "enUS"):
            (fonts / locale).mkdir(parents=True)
            (fonts / locale / "22.fnt").write_bytes(struct.pack("<5I", 0xDEADBEEF, 1, 0, 0, 22))
        self.call("data", "record_loaded", 0, "--record", "sno.19/22")
        self.assertEqual(self.event["loose"], 2)
        self.call("data", "record_loaded", 0, "--record", "sno.19/22@frFR")

    def test_simulate(self):
        outputs = []
        for _ in range(2):
            run = subprocess.run([EXE, "simulate", "--json"], check=True,
                                 capture_output=True, text=True, timeout=5)
            outputs.append(run.stdout)
            state = self.check(run.stdout, "simulate", "simulation_complete", 0)
            self.assertEqual(state, "stopped")
            result = json.loads(run.stdout)
            self.assertEqual((result["ticks"], result["players"], result["moves"],
                              result["finalCell"]), (120, 0, 4, [5, 1]))
        self.assertEqual(*outputs)
        self.call("simulate", "invalid_arguments", 2)
        self.assertFalse(self.root.exists())

    def test_walk(self):
        run = subprocess.run([EXE, "simulate", "--walk", "--json"], check=True,
                             capture_output=True, text=True, timeout=5)
        self.assertEqual(self.check(run.stdout, "simulate", "simulation_complete", 0),
                         "stopped")
        result = json.loads(run.stdout)
        self.assertEqual((result["ticks"], result["players"], result["moves"],
                          result["rejected"], result["finalCell"]), (120, 1, 7, 5, [3, 0]))
        self.call("setup", "invalid_arguments", 2, "--walk")

    def test_setup(self):
        self.call("doctor", "setup_required", 3)
        self.assertFalse(self.root.exists())
        self.call("setup", "configured")
        self.call("setup", "configured")
        self.assertEqual(self.call("doctor", "stopped"), "stopped")
        self.call("start", "runtime_unavailable", 3)
        self.call("backup", "saves_unavailable", 3)
        self.call("restore", "invalid_arguments", 2)
        self.call("backup", "invalid_arguments", 2, "--backup", "one")
        self.call("restore", "invalid_arguments", 2, "--backup", "../one")
        self.call("restore", "backup_missing", 3, "--backup", "one")
        self.call("status", "invalid_arguments", 2, "--synthetic")
        self.root = self.root / "management-v1"
        self.call("setup", "storage_error", 5)

    def saves(self, heroes):
        """A characters database as the servers make it, with fictional heroes."""
        import sqlite3
        with sqlite3.connect(self.root / "characters.db") as db:
            db.execute("CREATE TABLE IF NOT EXISTS updates (name TEXT PRIMARY KEY, hash TEXT NOT NULL, "
                       "state TEXT NOT NULL, applied INTEGER NOT NULL, milliseconds INTEGER NOT NULL)")
            db.execute("INSERT OR IGNORE INTO updates VALUES ('base/characters/heroes.sql', 'x', 'BASE', 0, 0)")
            db.execute("CREATE TABLE IF NOT EXISTS heroes (name TEXT)")
            db.execute("DELETE FROM heroes")
            db.executemany("INSERT INTO heroes VALUES (?)", [(name,) for name in heroes])
        db.close()

    def heroes(self, folder=None):
        import sqlite3
        db = sqlite3.connect((folder or self.root) / "characters.db")
        try:
            return [row[0] for row in db.execute("SELECT name FROM heroes ORDER BY name")]
        finally:
            db.close()

    def account(self, code, rc, *args, password=None):
        result = subprocess.run(
            [EXE, "account", *args, "--json", "--data-dir", self.root] +
            (["--password-stdin"] if password is not None else []),
            input=(password + "\n") if password is not None else None,
            capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, rc, result.stdout)
        self.assertNotIn(password or "\x00", result.stdout)
        return self.check(result.stdout.splitlines()[-1], "account", code, rc)

    def test_accounts(self):
        self.call("setup", "configured")
        self.account("account_created", 0, "create", "--name", "Bryn", password="hunter2!")
        self.account("account_exists", 4, "create", "--name", "bryn")
        self.account("invalid_name", 2, "create", "--name", " ")
        self.account("invalid_password", 2, "create", "--name", "Cain", password="abc")
        self.account("account_created", 0, "create", "--name", "Cain")
        self.call("heroes", "heroes_listed")
        self.assertEqual([(a["name"], a["hasPassword"]) for a in self.event["accounts"]],
                         [("Bryn", True), ("Cain", False)])
        self.account("password_set", 0, "password", "--name", "Cain", password="swordfish")
        self.account("password_removed", 0, "password", "--name", "Bryn", password="")
        self.account("account_renamed", 0, "rename", "--name", "Cain", "--new-name", "Deckard")
        self.account("account_exists", 4, "rename", "--name", "Deckard", "--new-name", "Bryn")
        self.account("account_missing", 3, "delete", "--name", "Cain")
        self.account("account_deleted", 0, "delete", "--name", "Bryn")
        self.call("heroes", "heroes_listed")
        self.assertEqual([(a["name"], a["hasPassword"]) for a in self.event["accounts"]], [("Deckard", True)])
        self.account("invalid_arguments", 2, "rename", "--name", "Deckard")
        self.call("heroes", "invalid_arguments", 2, "--name", "Deckard")

    def test_settings(self):
        self.call("setup", "configured")
        self.call("settings", "settings_listed")
        by_id = {s["id"]: s for s in self.event["settings"]}
        self.assertEqual(by_id["season"]["value"], 1)
        self.assertEqual(by_id["darkAlchemy"]["default"], 1)
        self.assertEqual(by_id["communityEvent"]["value"], 1)  # The Altar of Rites needs it.
        self.assertFalse((self.root / "settings.json").exists())
        self.call("settings", "settings_saved", 0, "--set", "season=30", "--set", "doubleGoblins=1")
        by_id = {s["id"]: s for s in self.event["settings"]}
        self.assertEqual((by_id["season"]["value"], by_id["doubleGoblins"]["value"]), (30, 1))
        stored = json.loads((self.root / "settings.json").read_text(encoding="utf-8"))
        self.assertEqual(stored, {"Schema": 1, "Values": {"doubleGoblins": 1, "season": 30}})
        self.call("settings", "unknown_setting", 2, "--set", "Perk.CommunityEventEnabled=1")
        self.call("settings", "invalid_setting_value", 2, "--set", "season=0")
        self.call("settings", "invalid_setting_value", 2, "--set", "doubleGoblins=yes")
        self.call("settings", "invalid_arguments", 2, "--set", "season")
        self.call("heroes", "invalid_arguments", 2, "--set", "season=2")
        self.call("settings", "settings_saved", 0, "--set", "communityEvent=0")
        stored = json.loads((self.root / "settings.json").read_text(encoding="utf-8"))
        self.assertEqual(stored["Values"]["communityEvent"], 0)
        self.call("settings", "settings_saved", 0, "--set", "communityEvent=1")
        self.call("settings", "settings_saved", 0, "--set", "season=1")  # The default is not stored.
        stored = json.loads((self.root / "settings.json").read_text(encoding="utf-8"))
        self.assertEqual(stored["Values"], {"doubleGoblins": 1})
        (self.root / "settings.json").write_text("{", encoding="utf-8")
        self.call("settings", "settings_invalid", 5)
        self.call("settings", "settings_saved", 0, "--reset", "all")
        self.assertEqual(json.loads((self.root / "settings.json").read_text(encoding="utf-8"))["Values"], {})

    def test_heroes(self):
        import sqlite3
        self.call("setup", "configured")
        self.call("heroes", "heroes_listed")
        self.assertEqual(self.event["accounts"], [])
        self.assertFalse((self.root / "characters.db").exists())
        auth = sqlite3.connect(self.root / "auth.db")
        auth.execute("CREATE TABLE accounts (id INTEGER PRIMARY KEY, name TEXT, created INTEGER)")
        auth.execute("INSERT INTO accounts VALUES (1, 'Local', 0)")
        auth.commit()
        auth.close()
        characters = sqlite3.connect(self.root / "characters.db")
        characters.execute("CREATE TABLE heroes (id INTEGER PRIMARY KEY, account_id INTEGER, name TEXT, "
                           "class_gbid INTEGER, hardcore INTEGER, female INTEGER, seasonal INTEGER, solo INTEGER, "
                           "level INTEGER, created INTEGER, last_played INTEGER, progress BLOB)")
        characters.executemany("INSERT INTO heroes VALUES (?, 1, ?, ?, ?, 0, 0, 0, ?, 5, ?, NULL)", [
            (1, 'Aldric "the Bold"', 0x4FB91EE2, 0, 12, 9), (2, "Bryn", 0x1D4681B1, 1, 1, None)])
        characters.commit()
        characters.close()
        self.call("heroes", "heroes_listed")
        account, = self.event["accounts"]
        self.assertEqual(account["name"], "Local")
        self.assertEqual([(h["name"], h["class"], h["level"], h["hardcore"], h["lastPlayed"]) for h in account["heroes"]],
                         [('Aldric "the Bold"', "Barbarian", 12, False, 9), ("Bryn", "Wizard", 1, True, None)])

    def test_backup_and_restore(self):
        self.call("setup", "configured")
        self.saves(["Aldric"])
        self.call("backup", "backed_up")
        first = self.event["backup"]
        self.assertRegex(first, r"^\d{8}-\d{6}$")
        self.assertEqual(self.heroes(self.root / "backups" / first), ["Aldric"])
        self.saves(["Bryn", "Cain"])
        self.call("backup", "backed_up")
        self.assertNotEqual(self.event["backup"], first)

        # A server holding the saves blocks a restore.
        lock = self.root / "in-use" / "game.lock"
        lock.parent.mkdir()
        with open(lock, "a+b") as held:
            if sys.platform != "win32":
                import fcntl
                fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.call("restore", "saves_in_use", 4, "--backup", first)
        self.assertEqual(self.heroes(), ["Bryn", "Cain"])

        self.call("restore", "restored", 0, "--backup", first)
        self.assertEqual(self.event["backup"], first)
        self.assertEqual(self.heroes(), ["Aldric"])
        kept = [path for path in (self.root / "backups").iterdir() if path.name.endswith("-before-restore")]
        self.assertEqual(len(kept), 1)
        self.assertEqual(self.heroes(kept[0]), ["Bryn", "Cain"])

        broken = self.root / "backups" / "broken"
        broken.mkdir()
        (broken / "characters.db").write_bytes(b"not a database")
        self.call("restore", "backup_invalid", 5, "--backup", "broken")
        (self.root / "backups" / "empty").mkdir()
        self.call("restore", "backup_invalid", 5, "--backup", "empty")
        self.assertEqual(self.heroes(), ["Aldric"])

    def test_lifecycle(self):
        self.call("setup", "configured")
        process = self.start()
        self.assertEqual(self.call("status", "running"), "synthetic")
        self.call("start", "already_running", 4, "--synthetic")
        first = self.root
        self.root = first.parent / "second"
        self.call("setup", "configured")
        self.call("stop", "stopped")
        self.root = first
        self.call("doctor", "running")
        self.call("stop", "stopped")
        self.assertEqual(process.wait(timeout=5), 0)
        self.check(process.stdout.read(), "start", "stopped", 0)
        self.call("stop", "stopped")

    def test_crash(self):
        self.call("setup", "configured")
        process = self.start()
        process.kill()
        process.wait(timeout=5)
        self.call("status", "stopped")
        (self.root / "stop.request").touch()
        self.start()
        self.call("status", "running")
        self.call("stop", "stopped")

    # play: stand-ins for every program, so no game files are needed.
    # The smallest message table the gateway accepts.
    TABLE = ("hash\t1\ntype\t0\tDT_INT\t0\ntype\t1\tRequiredMessageHeader\t1\n"
             "field\t0\t1\t0\t0\t10\t17\t-1\t0\t0\nfield\t0\t1\t0\t0\t0\t0\t-1\t0\t0\n")
    LISTENER = (
        "import socket, sys\n"
        f"TABLE = {TABLE!r}\n"
        "args = sys.argv[1:]\n"
        "if sys.argv[0].endswith(('pc_messages.py', 'pc_actors.py')):\n"
        "    open(args[1], 'w').write(TABLE); sys.exit(0)\n"
        "port = int(args[args.index('--listen' if '--listen' in args else '--port') + 1])\n"
        "s = socket.socket()\n"
        "if sys.platform != 'win32': s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)\n"
        "s.bind(('127.0.0.1', port)); s.listen(8)\n"
        "while True: s.accept()[0].close()\n")

    def play_setup(self, **overrides):
        self.call("setup", "configured")
        checkout = self.root / "checkout"
        for script in ("bgs/tls_front.py", "tools/pc_messages.py", "tools/pc_actors.py"):
            (checkout / script).parent.mkdir(parents=True, exist_ok=True)
            (checkout / script).write_text(self.LISTENER, encoding="utf-8")
        decomp = self.root / "decomp"
        attributes = decomp / "src/X/Common/Attributes/FastAttributeDefs.inc"
        attributes.parent.mkdir(parents=True)
        attributes.write_text('    { 1, FastAttribValue(0), -1, 1, 1, "", "", "Fixture", '
                              'AttributeCompressorBoundedInt::Register(-1, 4), 0 },\n')
        (self.root / "switch").mkdir()
        client = self.root / "pc" / "x64" / "Diablo III64.exe"
        client.parent.mkdir(parents=True)
        client.write_bytes(b"not the game")
        config = {"Schema": 1, "Checkout": str(checkout), "Client": str(client),
                  "GameData": str(self.root / "switch"), "Decomp": str(decomp), "Python": sys.executable,
                  "GameServer": FAKE, "Launcher": FAKE}
        config.update(overrides)
        (self.root / "play.json").write_text(json.dumps(config), encoding="utf-8")

    def free_base(self):
        import random
        import socket
        for _ in range(50):
            base = random.randrange(20000, 60000)
            try:
                for port in range(base, base + 5):
                    with socket.socket() as s:
                        s.bind(("127.0.0.1", port))
                return base
            except OSError:
                continue
        self.skipTest("no free ports")

    def play(self, *args, env=None):
        import os
        process = subprocess.Popen(
            [EXE, "play", "--json", "--data-dir", self.root, *args], stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, env=dict(os.environ, **(env or {})))

        def cleanup():
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdout.close()
        self.addCleanup(cleanup)
        return process

    def lines(self, process, until=None):
        events = []
        for line in process.stdout:
            self.assertNotIn("Portal", line)
            event = json.loads(line)
            self.assertEqual(event["schema"], 1)
            self.assertEqual(event["command"], "play")
            events.append(event)
            if until and event.get("event") == until:
                break
        return events

    def test_play_setup_errors(self):
        self.call("setup", "configured")
        self.call("play", "play_unconfigured", 3)
        (self.root / "play.json").write_text("{", encoding="utf-8")
        self.call("play", "play_config_invalid", 3)
        (self.root / "play.json").write_text(json.dumps({"Schema": 1, "Checkout": "relative"}), encoding="utf-8")
        self.call("play", "play_config_invalid", 3)
        self.call("play", "invalid_arguments", 2, "--port-base", "30000")
        self.call("play", "invalid_arguments", 2, "--no-client", "--port-base", "80")
        self.call("start", "invalid_arguments", 2, "--no-client")
        # Friends join only at a private address, with the default ports.
        for address in ("8.8.8.8", "127.0.0.1", "us.actual.battle.net", "192.168.1"):
            self.call("play", "invalid_arguments", 2, "--host", address)
            self.call("play", "invalid_arguments", 2, "--join", address)
        self.call("play", "invalid_arguments", 2, "--host", "192.168.1.20", "--join", "192.168.1.21")
        self.call("play", "invalid_arguments", 2, "--no-client", "--port-base", "30000", "--host", "192.168.1.20")
        self.call("play", "invalid_arguments", 2, "--no-client", "--join", "192.168.1.20")
        self.call("heroes", "invalid_arguments", 2, "--host", "192.168.1.20")
        self.play_setup(GameServer=str(self.root / "missing.exe"))
        self.call("play", "program_missing", 3)
        self.assertEqual(self.event["service"], "game")

    def test_play_outdated_game_server(self):
        self.play_setup()
        config = json.loads((self.root / "play.json").read_text(encoding="utf-8"))
        del config["GameServer"]
        (self.root / "play.json").write_text(json.dumps(config), encoding="utf-8")
        checkout = self.root / "checkout"
        server = checkout / "build/desktop/full" / ("d3_full_server" + (".exe" if sys.platform == "win32" else ""))
        server.parent.mkdir(parents=True)
        server.write_bytes(b"stand-in")
        source = checkout / "game" / "full_main.cpp"
        source.parent.mkdir()
        source.write_bytes(b"one")
        self.call("play", "game_server_outdated", 3)  # Built before the list existed.
        self.assertEqual(self.event["service"], "game")
        sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "game"))
        from link_full import write_sources
        write_sources(checkout, server.parent / "built-from.txt")
        self.assertEqual(self.lines(self.play())[-1]["code"], "client_unsupported")  # Past the check.
        source.write_bytes(b"two")
        self.call("play", "game_server_outdated", 3)

    def test_play_join_setup(self):
        # Joining needs no game data and no NSDiablo3Decomp checkout. The launcher
        # may come from the bin folder of a release package.
        self.play_setup()
        config = json.loads((self.root / "play.json").read_text(encoding="utf-8"))
        for key in ("GameData", "Decomp", "GameServer", "Launcher"):
            del config[key]
        (self.root / "play.json").write_text(json.dumps(config), encoding="utf-8")
        self.call("play", "play_config_invalid", 3)
        self.call("play", "program_missing", 3, "--join", "192.168.1.20")
        self.assertEqual(self.event["service"], "launcher")
        launcher = self.root / "checkout" / "bin" / ("d3-local-launch" + (".exe" if sys.platform == "win32" else ""))
        launcher.parent.mkdir()
        launcher.write_bytes(b"stand-in")
        events = self.lines(self.play("--join", "192.168.1.20"))
        self.assertEqual(events[-1]["code"], "client_unsupported")

    def test_play_unknown_client(self):
        self.play_setup()
        process = self.play("--no-client", "--port-base", str(self.free_base()))
        events = self.lines(process)
        self.assertEqual(process.wait(timeout=10), 3)
        self.assertEqual(events[-1]["code"], "client_unsupported")
        self.assertEqual(events[-1]["service"], "client")
        self.assertIn("2.8.0.99920", next(e["text"] for e in events if e.get("event") == "warning"))

    def test_play_servers(self):
        self.play_setup()
        base = self.free_base()
        process = self.play("--no-client", "--any-client", "--port-base", str(base))
        events = self.lines(process, until="ready")
        self.assertEqual([e["id"] for e in events if e.get("event") == "step"],
                         ["check", "client-build", "tables", "login", "tls", "game", "gateway"])
        self.assertEqual(events[-1]["ports"], {"tls": base, "login": base + 1, "web": base + 2,
                                               "gateway": base + 3, "game": base + 4})
        self.assertEqual(self.call("status", "running"), "playing")
        self.call("play", "already_running", 4)
        self.call("stop", "stopped")
        events = self.lines(process)
        self.assertEqual(process.wait(timeout=10), 0)
        self.assertEqual(events[-1]["code"], "stopped")
        runs = list((self.root / "logs").iterdir())
        self.assertEqual(len(runs), 1)
        self.assertTrue((runs[0] / "game.log").is_file())

        # The tables are kept for the next run.
        process = self.play("--no-client", "--any-client", "--port-base", str(base))
        events = self.lines(process, until="ready")
        self.assertNotIn("tables", [e["id"] for e in events if e.get("event") == "step"])
        self.call("stop", "stopped")
        self.lines(process)
        self.assertEqual(process.wait(timeout=10), 0)

        # A report holds the logs without the data folder's path.
        self.call("bugreport", "report_written")
        import zipfile
        with zipfile.ZipFile(self.root / "bugreports" / self.event["report"]) as report:
            names = report.namelist()
            self.assertIn("about.txt", names)
            self.assertIn("play.txt", names)
            self.assertTrue(any(name.endswith("/game.log") for name in names))
            config = report.read("play.txt").decode()
            self.assertNotIn("Portal", config)
            self.assertIn("Checkout: <data>/checkout", config.replace("\\", "/"))

    def test_play_service_failure(self):
        self.play_setup()
        base = self.free_base()
        process = self.play("--no-client", "--any-client", "--port-base", str(base),
                            env={"FAKE_FAIL_PORT": str(base + 4)})
        events = self.lines(process)
        self.assertEqual(process.wait(timeout=20), 6)
        self.assertEqual(events[-1]["code"], "service_failed")
        self.assertEqual(events[-1]["service"], "game")
        stub = next(e for e in events if e.get("event") == "stub")
        self.assertEqual(stub["name"], "public: void __cdecl SGame::Fixture(int)")
        self.assertEqual(stub["stage"], "SGameUpdate")
        self.assertIn("SGame::Fixture", (self.root / "stubs-reached.txt").read_text())
        self.call("status", "stopped")

    def test_play_client(self):
        import socket
        for port in (1119, 11190, 40100, 6665, 6666):
            with socket.socket() as s:
                try:
                    s.bind(("127.0.0.1", port))
                except OSError:
                    self.skipTest("default ports in use")
        self.play_setup()
        process = self.play("--any-client")
        events = self.lines(process)
        self.assertEqual(process.wait(timeout=30), 0)
        ready = next(e for e in events if e.get("event") == "ready")
        self.assertGreater(ready["clientPid"], 0)
        self.assertIn("client_exited", [e.get("event") for e in events])
        self.assertEqual(events[-1]["code"], "stopped")


if __name__ == "__main__":
    unittest.main()
