"""Check the login server's web page: the login form, a ticket, and the name
filters with the hash the server advertises to the client. Needs the compiled
bgs_server as argv[1]; CTest passes it."""
import hashlib
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
import zlib

WORD_FILTERS = bytes.fromhex("0a0b0a036261641204283f21290a100a0872657365727665641204283f2129")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def get(url, data=None):
    with urllib.request.urlopen(urllib.request.Request(url, data=data), timeout=5) as response:
        return response.read()


def main():
    login, web = free_port(), free_port()
    with tempfile.TemporaryDirectory() as scratch:
        env = dict(os.environ, D3_DATA_DIR=os.path.join(scratch, "data"))
        server = subprocess.Popen([sys.argv[1], str(login), "--web-port", str(web)], env=env,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            base = f"http://127.0.0.1:{web}"
            for _ in range(100):
                try:
                    socket.create_connection(("127.0.0.1", web), timeout=1).close()
                    break
                except OSError:
                    time.sleep(0.05)
            resource = get(base + "/resource/empty-wordfilters")
            assert resource[:4] == b"ZpmC"
            assert int.from_bytes(resource[8:16], "little") == len(WORD_FILTERS)
            assert zlib.decompress(resource[16:]) == WORD_FILTERS
            assert hashlib.sha256(resource).hexdigest() == (
                "42c8ea1ecd2683b07216430dac86c1eb24cc8abf51455767131d1482afe1e4d0")
            rich = get(base + "/resource/rich-presence")
            assert zlib.decompress(rich[16:]) == b'<d><e id="0">Playing</e></d>'
            form = json.loads(get(base + "/battlenet/login"))
            assert form["type"] == "LOGIN_FORM" and len(form["inputs"]) == 3
            done = json.loads(get(base + "/battlenet/login", b'{"account_name":"x","password":"y"}'))
            assert done["authentication_state"] == "DONE" and len(done["login_ticket"]) >= 24
            try:
                get(base + "/missing")
                raise AssertionError("expected 404")
            except urllib.error.HTTPError as error:
                assert error.code == 404
        finally:
            server.kill()
            server.wait()
    print("web page: ok")


if __name__ == "__main__":
    main()
