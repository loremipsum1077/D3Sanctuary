import importlib.util
from pathlib import Path
import unittest

source = Path(__file__).resolve().parents[1] / "experiments/headless/link_inventory.py"
spec = importlib.util.spec_from_file_location("link_inventory", source)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class InventoryTests(unittest.TestCase):
    def test_distinct_symbols_and_consumers(self):
        log = """a.obj : error LNK2019: unresolved external symbol "void Tick(int)" (?Tick1) referenced in function main
b.obj : error LNK2001: unresolved external symbol "void Tick(int)" (?Tick1)
b.obj : error LNK2001: unresolved external symbol "void Tick(float)" (?Tick2)
a.obj : error LNK2019: unresolved external symbol lua_test referenced in function main
test.exe : fatal error LNK1120: 3 unresolved externals"""
        report = module.inventory(log, {"a.obj": "a.cpp", "b.obj": "b.cpp"})
        self.assertEqual(report["unresolved"], 3)
        self.assertEqual(report["symbols"]["?Tick1"]["objects"], ["a.cpp", "b.cpp"])
        self.assertEqual(report["symbols"]["lua_test"]["family"], "lua")

    def test_rejects_incomplete_and_unrelated_diagnostics(self):
        for log in ("", "fatal error LNK1120: 2 unresolved externals",
                    "fatal error LNK1104: cannot open file\nfatal error LNK1120: 0"):
            with self.subTest(log=log), self.assertRaises(ValueError):
                module.inventory(log, {})
