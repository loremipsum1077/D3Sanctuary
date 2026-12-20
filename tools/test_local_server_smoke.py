"""Synthetic transcript checks for the private full server smoke runner."""

import unittest

from local_server_smoke import passed


LEAVE = "guest: left asked={} messages=68 kinds=65 saves={}\n"
SUCCESS = ("population: worlds=1 scenes=289 actors=0\n"
           + LEAVE.format(1, 1) + LEAVE.format(0, 2) + "full: passed\n")


class LocalServerSmoke(unittest.TestCase):
    def test_success_requires_both_departure_paths(self):
        self.assertTrue(passed(SUCCESS, 0))
        self.assertFalse(passed(SUCCESS, 2))
        self.assertFalse(passed(SUCCESS.replace("full: passed", "full: failed"), 0))
        self.assertFalse(passed(SUCCESS.replace(LEAVE.format(0, 2), ""), 0))
        self.assertFalse(passed(SUCCESS.replace("messages=68", "messages=0", 1), 0))


if __name__ == "__main__":
    unittest.main()
