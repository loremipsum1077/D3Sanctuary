import importlib.util
from types import SimpleNamespace
import unittest

from pc_protobuf import ROOT, collect, descriptor_end, ordered, validate


class SchemaTests(unittest.TestCase):
    def test_zero_inside_field_and_multibyte_length(self):
        block = b"\x0a\x80\x01" + bytes(128) + b"\x12\x02ok"
        self.assertEqual(descriptor_end(block + b"\0more", 0), len(block))

    def test_reject_invalid_boundaries(self):
        for block in (b"", b"\x0a", b"\x0a\x04x", b"\x0a\x80\x80\x80", b"\xff\0"):
            with self.subTest(block=block), self.assertRaises(ValueError):
                descriptor_end(block, 0)

    def test_dependency_closure(self):
        def schema(*deps):
            return SimpleNamespace(dependency=deps)

        hero = schema()
        account = schema("Hero.proto")
        messages = schema("Hero.proto", "Account.proto")
        files = {ROOT: messages, "Hero.proto": hero, "Account.proto": account, "Other.proto": schema()}
        self.assertEqual(ordered(files), [hero, account, messages])
        for path in ("../escape.proto", "Missing.proto", ROOT):
            files["Hero.proto"] = schema(path)
            with self.subTest(path=path), self.assertRaises(ValueError):
                ordered(files)

    @unittest.skipUnless(importlib.util.find_spec("google") and
                         importlib.util.find_spec("google.protobuf"), "optional PC dependencies")
    def test_synthetic_descriptor_round_trip(self):
        from google.protobuf.descriptor_pb2 import FileDescriptorProto

        blob = bytearray()
        for group in ("Hero", "Account", "GameMessage"):
            desc = FileDescriptorProto(name=group + ".proto", package="D3." + group)
            if group == "GameMessage":
                desc.dependency.extend(["Hero.proto", "Account.proto"])
            else:
                message = desc.message_type.add(name="SavedDefinition")
                message.field.add(name="version", number=103, type=13, label=2)
                desc.message_type.add(name="Attributes")
                message.field.add(name="saved_attributes", number=9, type=11, label=1,
                                  type_name=f".D3.{group}.Attributes")
            blob.extend(desc.SerializeToString() + b"\0")
        schemas = collect(bytes(blob))
        self.assertEqual(schemas[0].message_type[0].field[0].number, 103)
        validate(schemas)
        with self.assertRaises(ValueError):
            collect(bytes(blob + blob))
