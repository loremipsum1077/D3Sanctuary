import importlib.util
from pathlib import Path
import unittest

source = Path(__file__).resolve().parents[1] / "game/link_stubs.py"
spec = importlib.util.spec_from_file_location("link_stubs", source)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class StubTests(unittest.TestCase):
    def test_classifies_code_data_and_imports(self):
        for symbol, readable, expected in (
            ("?Tick@@YAXH@Z", "void __cdecl Tick(int)", "code"),
            ("??0World@@QEAA@XZ", "public: __cdecl World::World(void)", "code"),
            ("lua_test", "lua_test", "code"),
            ("__imp_library_call", "__imp_library_call", "import"),
            ("?group@@3PEAVGroup@@EA", "class Group * group", "data"),
            ("?one_@World@@0PEAV1@EA", "private: static class World * World::one_", "data"),
            ("??_7World@@6B@", "const World::`vftable'", "data"),
            # The repeated argument type puts a digit after @@.
            ("?Hit@@YAXPEAVActor@@0@Z", "void __cdecl Hit(class Actor *,class Actor *)", "code"),
            ("?callback@@3P6AXXZEA", "void (__cdecl* callback)(void)", "data"),
            ("?SetHook@@YAP6AXXZP6AXXZ@Z",
             "void (__cdecl*__cdecl SetHook(void (__cdecl*)(void)))(void)", "code"),
        ):
            with self.subTest(symbol=symbol):
                self.assertEqual(module.classify(symbol, readable), expected)
        self.assertEqual(module.classify("DT_END", "variable DT_END"), "data")

    def test_defines_every_symbol_once(self):
        text = module.generate({"?Tick@@YAXH@Z": "void __cdecl Tick(int)", "?group@@3HA": "int group",
                                "__imp_library_call": "__imp_library_call"})
        for symbol in ("?Tick@@YAXH@Z", "?group@@3HA", "__imp_library_call"):
            self.assertEqual(text.count(f'.globl "{symbol}"'), 1)
            self.assertEqual(text.count(f'\n"{symbol}":'), 1)
        self.assertEqual(text.count("jmp d3_unimplemented"), 2)
        # Only the variable appears in the startup table, by readable name.
        names = dict(zip(*[iter(text.split('"dr"')[1].split("\n")[1:7])] * 2))
        listed = text.split("d3_stub_data:")[1].split()
        self.assertEqual(listed[0::2], [".quad", ".quad"])
        self.assertEqual(listed[3], "0")
        self.assertEqual(names[listed[1] + ":"].strip(), '.asciz "int group"')

    def test_constructor_returns_its_object(self):
        self.assertIn("movl $1, %r8d", module.generate({"??0World@@QEAA@XZ": "public: __cdecl World::World(void)"}))
        self.assertIn("movl $0, %r8d", module.generate({"?Tick@@YAXXZ": "void __cdecl Tick(void)"}))

    def test_forwards_functions_that_differ_only_in_spelling(self):
        missing = {"?Use@@YAXPEAVItem@@@Z": "void __cdecl Use(class Item *)",
                   "?Drop@@YAXH@Z": "void __cdecl Drop(int)",
                   "?Add@@YAXPEAI@Z": "void __cdecl Add(unsigned int *)",
                   "?item@@3HA": "int item"}
        defined = {"?Use@@YAHPEAUItem@@@Z": "int __cdecl Use(struct Item * __ptr64)",
                   "?Use@@YAHH@Z": "int __cdecl Use(int)",
                   "?Drop@@YAXM@Z": "void __cdecl Drop(float)",
                   "?Add@@YAXQEAI@Z": "void __cdecl Add(unsigned int * const)"}
        aliases = module.find_aliases(missing, defined)
        self.assertEqual(aliases, {"?Use@@YAXPEAVItem@@@Z": "?Use@@YAHPEAUItem@@@Z",
                                   "?Add@@YAXPEAI@Z": "?Add@@YAXQEAI@Z"})
        text = module.generate(missing, aliases)
        self.assertIn('"?Use@@YAXPEAVItem@@@Z":\n    jmp "?Use@@YAHPEAUItem@@@Z"', text)
        self.assertEqual(text.count("jmp d3_unimplemented"), 1)

    def test_leaves_an_ambiguous_function_alone(self):
        self.assertEqual(module.find_aliases(
            {"a": "void __cdecl Use(class Item *)"},
            {"b": "int __cdecl Use(struct Item *)", "c": "bool __cdecl Use(class Item *)"}), {})

    def test_empties_only_listed_services(self):
        listed = module.read_absent("# Sound\nSound::Stop\n\nDraw\nOther\n")
        missing = {"a": "public: static void __cdecl Sound::Stop(int)", "b": "float __cdecl Draw(void)",
                   "c": "void __cdecl Drawn(void)"}
        absent = module.find_absent(missing, listed)
        self.assertEqual(absent, {"a": "Sound::Stop", "b": "Draw"})
        text = module.generate(missing, {}, absent)
        self.assertEqual(text.count("xorl %eax, %eax"), 2)
        self.assertEqual(text.count("jmp d3_unimplemented"), 1)
        for result in ("struct Item", "class Item &"):
            with self.assertRaises(ValueError):
                module.find_absent({"a": f"{result} __cdecl Draw(void)"}, listed)
        self.assertTrue(module.find_absent({"a": "struct Item * __cdecl Draw(void)"}, listed))
        with self.assertRaises(ValueError):
            module.read_absent("Draw\nDraw\n")

    def test_quotes_names_and_rejects_control_characters(self):
        self.assertIn(r'.asciz "a\"b\\c"', module.generate({"plain": 'a"b\\c'}))
        with self.assertRaises(ValueError):
            module.generate({"plain": "two\nlines"})


if __name__ == "__main__":
    unittest.main()
