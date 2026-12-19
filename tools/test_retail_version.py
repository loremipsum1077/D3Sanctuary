import unittest

from retail_version import releases


class ReleaseTests(unittest.TestCase):
    header = "Region!STRING:0|BuildId!DEC:4|VersionsName!String:0"

    def test_regional_rollout(self):
        rows = [self.header, "## seqn = 1", "us|4|1.2.3.4", "eu|5|1.2.3.5"]
        self.assertEqual(releases(rows), {"us": "1.2.3.4", "eu": "1.2.3.5"})

    def test_reject_ambiguous_or_invalid(self):
        good = "us|4|1.2.3.4"
        for rows in ([], [good, good], ["us|5|1.2.3.4"], ["us|4"]):
            with self.assertRaises(ValueError):
                releases([self.header] + rows)
