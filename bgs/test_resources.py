"""Check the local name filters and the hash advertised to the client."""
import hashlib
import zlib

from loopback_auth import RESOURCE, WORD_FILTERS


def test_filters():
    assert RESOURCE[:4] == b"ZpmC"
    assert int.from_bytes(RESOURCE[8:16], "little") == len(WORD_FILTERS)
    assert zlib.decompress(RESOURCE[16:]) == WORD_FILTERS
    assert b"bad" in WORD_FILTERS and b"reserved" in WORD_FILTERS
    assert b"foo" not in WORD_FILTERS
    assert hashlib.sha256(RESOURCE).hexdigest() == (
        "42c8ea1ecd2683b07216430dac86c1eb"
        "24cc8abf51455767131d1482afe1e4d0"
    )


if __name__ == "__main__":
    test_filters()
