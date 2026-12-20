import unittest

from pc_gateway import (Attributes, FormatError, Frames, Reader, Session, Table, Writer, frame, to_pc)

ATTRIBUTES = '''
    { 1, FastAttribValue(0), -1, 1, 1, "", "", "Pet_Owner", AttributeCompressorBoundedInt::Register(-1, 4), 0 },
    { 2, FastAttribValue(0), -1, 1, 1, "", "", "With Space", AttributeCompressorFloatVariable::Register(), 0 },
'''


def table(limit, players, second, ranges=()):
    """A made-up table: a join, a version, a text message and an attribute."""
    end = "field\t1\t1\t0\t0\t0\t0\t-1\t0\t0"
    header = "field\t3\t1\t0\t0\t0\t1\t-1\t0\t0"

    def number(low=0, high=0, flags=1):
        return f"field\t0\t1\t0\t{low}\t{high}\t{flags}\t-1\t0\t0"
    parts = ["hash\t7", "type\t0\tDT_INT\t0", "type\t1\tDT_NULL\t0", "type\t2\tDT_CHARARRAY\t0",
             "type\t3\tRequiredMessageHeader\t1", number(0, limit, 17), *second, end,
             "type\t4\tJoin\t1", header, *[number()] * 6, end,
             "type\t5\tVersionsMessage\t1", header, number(), number(), "field\t2\t1\t0\t0\t0\t1\t32\t0\t0", end,
             "type\t6\tPlayerText\t1", header, number(0, players, 17), "field\t2\t1\t0\t0\t0\t1\t16\t0\t0", end,
             "type\t7\tNetAttributeKeyValue\t1", "field\t8\t0\t0\t0\t1048575\t17\t-1\t0\t0", number(0, 1485, 17), end,
             "type\t8\tDT_OPTIONAL\t0",
             "type\t9\tAttributeSetValueMessage\t1", header, number(), "field\t7\t1\t0\t0\t0\t1\t-1\t0\t0", end,
             "type\t10\tGameAccountHandle\t1", number(), number(), end,
             "type\t11\tNewPlayerMessage\t1", header, number(), number(), "field\t10\t1\t0\t0\t0\t1\t-1\t0\t0", end,
             "type\t12\tActorMessage\t1", header, number(), number(), end]
    parts += [f"message\t{n}\t{t}" for n, t in ((16, 4), (18, 4), (20, 5), (30, 6), (46, 11), (63, 12), (64, 12), (80, 9), (436, 6))]
    return Table("\n".join(parts), Attributes(ATTRIBUTES, ranges))


class GatewayTests(unittest.TestCase):
    def setUp(self):
        self.console = table(595, 3, ["field\t0\t1\t0\t0\t255\t17\t-1\t0\t0"])
        self.pc = table(560, 7, [], {"Pet_Owner": (-1, 8)})
        self.session = Session(self.console, self.pc, lambda text: None)

    def test_bits_fill_from_the_low_end(self):
        writer = Writer()
        writer.put(16, 10)
        writer.put(1, 3)
        self.assertEqual(bytes(writer.data), bytes([0x04, 0x04]))
        reader = Reader(bytes(writer.data))
        self.assertEqual((reader.get(10), reader.get(3)), (16, 1))

    def test_message_numbers(self):
        self.assertEqual([to_pc(n) for n in (434, 435, 436, 505, 534, 582, 589, 595)],
                         [434, None, 435, 504, 505, 553, 554, 560])
        self.assertIsNone(to_pc(249))

    def test_text_and_header_are_translated(self):
        packet = frame(self.console, 30, [[30, 0], 3, b"Hello"])
        sent, = self.session.from_server(packet[4:])
        number, value, _ = self.pc.decode(Reader(sent[4:]))
        self.assertEqual((number, value), (30, [[30], 3, b"Hello"]))

    def test_attribute_values_are_repacked(self):
        for key, packed in ((1, (None, 4)), (2, (1, 0x3C00)), (2, (0, 0x3F800000))):
            packet = frame(self.console, 80, [[80, 0], 9, [None, key]], [packed])
            sent, = self.session.from_server(packet[4:])
            self.assertEqual(self.pc.decode(Reader(sent[4:]))[2], [packed])

    def test_console_only_message_is_dropped(self):
        packet = frame(self.console, 436, [[436, 0], 0, b""])
        self.assertEqual(self.session.from_server(packet[4:]), [])

    def test_join_answers_both_sides(self):
        packet = frame(self.pc, 16, [[16], 1, 1, 0, 2, 7, 99])
        back, out = self.session.from_client(packet[4:])
        self.assertEqual(self.pc.decode(Reader(back[0][4:]))[1][1:3], [99, 7])
        self.assertEqual(self.console.decode(Reader(out[1][4:]))[0], 18)
        self.assertEqual(out[0], bytes(7) + b"\x01")

    def test_own_player_gets_the_login_account(self):
        self.session.from_client(frame(self.pc, 16, [[16], 5, 1, 0, 2, 7, 99])[4:])
        for hero, account, shown in ((6, 800, 800), (5, 900, 1), (5, 900, 1)):
            packet = frame(self.console, 46, [[46, 0], 0, hero, [account, 17459]])
            sent, = self.session.from_server(packet[4:])
            self.assertEqual(self.pc.decode(Reader(sent[4:]))[1], [[46], 0, hero, [shown, 17459]])
        back, out = self.session.from_client(frame(self.pc, 46, [[46], 0, 5, [1, 17459]])[4:])
        self.assertEqual(self.console.decode(Reader(out[0][4:]))[1][3], [900, 17459])

    def test_actors_that_the_pc_lacks_are_hidden(self):
        session = Session(self.console, self.pc, lambda text: None, frozenset({100}))

        def sent(number, value, extra=None):
            return len(session.from_server(frame(self.console, number, [[number, 0], *value], extra)[4:]))
        attribute = [None, 1]
        self.assertEqual([sent(63, [7, 100]), sent(63, [8, 200])], [1, 0])
        self.assertEqual([sent(80, [7, attribute], [(None, 4)]), sent(80, [8, attribute], [(None, 4)])], [1, 0])
        self.assertEqual([sent(64, [8, 0]), sent(63, [8, 100])], [0, 1])

    def test_damaged_input(self):
        with self.assertRaises(FormatError):
            list(Frames().feed(b"\xff\xff\xff\xff"))
        with self.assertRaises(FormatError):
            self.pc.decode(Reader(frame(self.pc, 30, [[30], 3, b"Hello"])[4:7]))
        frames = Frames()
        self.assertEqual(list(frames.feed(b"\0\0\0")), [])
        self.assertEqual(list(frames.feed(b"\x05A")), [b"A"])


if __name__ == "__main__":
    unittest.main()
