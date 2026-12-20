"""Synthetic web challenge and resource endpoint for local BGS client tests."""

import json
import secrets
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


WORD_FILTERS = bytes.fromhex(
    "0a0b0a036261641204283f2129"
    "0a100a0872657365727665641204283f2129"
)
# Status text table ("rprs"). The client's XML reader never returns when it is
# given anything else, so this request must not get the word filters.
RICH_PRESENCE = b'<d><e id="0">Playing</e></d>'


def envelope(data):
    return b"ZpmC" + bytes(4) + len(data).to_bytes(8, "little") + zlib.compress(data)


RESOURCE = envelope(WORD_FILTERS)
RICH_RESOURCE = envelope(RICH_PRESENCE)


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/resource/empty-wordfilters":
            self.reply(RESOURCE, "application/octet-stream")
        elif self.path == "/resource/rich-presence":
            self.reply(RICH_RESOURCE, "application/octet-stream")
        elif self.path == "/battlenet/login":
            self.reply(
                {
                    "type": "LOGIN_FORM",
                    "inputs": [
                        {"input_id": "account_name", "type": "text", "label": "E-mail", "max_length": 320},
                        {"input_id": "password", "type": "password", "label": "Password", "max_length": 128},
                        {"input_id": "log_in_submit", "type": "submit", "label": "Log In"},
                    ],
                }
            )
        else:
            self.send_error(404)

    def do_POST(self):
        if self.path != "/battlenet/login":
            self.send_error(404)
            return
        length = int(self.headers.get("Content-Length", "0"))
        if length > 65536:
            self.send_error(413)
            return
        self.rfile.read(length)  # Discard synthetic credentials without logging them.
        self.reply({"authentication_state": "DONE", "login_ticket": secrets.token_urlsafe(24)})

    def reply(self, value, content_type="application/json;charset=utf-8"):
        data = value if isinstance(value, bytes) else json.dumps(value).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=40100, help="the login server's --web-port")
    port = parser.parse_args().port
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    print(f"loopback_auth: http://127.0.0.1:{port}", flush=True)
    server.serve_forever()
