import unittest

from message_counts import compare


class MessageCountsTests(unittest.TestCase):
    def test_qualified_names_and_gap(self):
        report = compare("One = 1, Three = 3,", """BOOL GetGameMessageTypeAndSize() {
            MESSAGE_CASE(One, TYPE_ONE, First)
            MESSAGE_CASE(Three, Other::TYPE_THREE, Other::Third)
}""")
        self.assertEqual(report["lookup_cases"], 2)
        self.assertEqual(report["qualified_descriptors"], 1)
        self.assertEqual(report["gaps"], [2])

    def test_reject_partial_parse(self):
        for case in ("MESSAGE_CASE(B, unsupported(), Second)", "MESSAGE_CASE(B, T, Second)"):
            with self.assertRaises(ValueError):
                compare("A = 1, B = 1,", "BOOL GetGameMessageTypeAndSize() {\nMESSAGE_CASE(A,T,First)\n" + case)
