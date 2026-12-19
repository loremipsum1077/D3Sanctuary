#!/usr/bin/env python3
"""End-to-end test of the TLS front + bgs server over a synthetic TLS WebSocket
client. Drives the real path a PC client uses (TLS -> WebSocket -> bgs Connect)
without any game. Needs the compiled bgs_server binary as argv[1]; CTest passes
it. Skips (exit 0) if openssl is unavailable to generate a test certificate.
"""
import base64
import os
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tls_front  # noqa: E402


def varint(field, value):
    out = bytearray([field << 3])
    while value >= 0x80:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def fixed32(field, value):
    return bytes([(field << 3) | 5]) + struct.pack("<I", value)


def main():
    if len(sys.argv) < 2:
        sys.exit("usage: test_tls_front.py <bgs_server binary>")
    server_bin = sys.argv[1]
    if not tls_front._find_openssl():
        print("SKIP: openssl not available")
        return 0

    tmp = tempfile.mkdtemp(prefix="bgs_tls_")
    server = subprocess.Popen([server_bin, "11191"], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
    ready = os.path.join(tmp, "ready")
    front = subprocess.Popen(
        [sys.executable, os.path.join(HERE, "tls_front.py"),
         "--listen", "0", "--forward", "11191",
         "--certdir", os.path.join(tmp, "certs"), "--ready-file", ready],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        for _ in range(100):
            if os.path.exists(ready):
                break
            time.sleep(0.05)
        else:
            raise SystemExit("tls_front did not come up")
        port = int(open(ready).read())
        time.sleep(0.3)

        ctx = ssl._create_unverified_context()
        raw = socket.create_connection(("127.0.0.1", port))
        s = ctx.wrap_socket(raw, server_hostname="us.actual.battle.net")
        s.settimeout(5)

        key = base64.b64encode(os.urandom(16)).decode()
        s.sendall((
            "GET / HTTP/1.1\r\nHost: us.actual.battle.net\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Protocol: v1.rpc.battle.net\r\n\r\n").encode())
        time.sleep(0.3)
        resp = s.recv(4096)
        assert b"101 Switching Protocols" in resp, resp[:80]
        assert b"v1.rpc.battle.net" in resp

        hdr = varint(1, 0) + varint(2, 1) + varint(3, 7) + fixed32(11, 0x65446991)
        body = bytes.fromhex("1801")
        msg = struct.pack(">H", len(hdr)) + hdr + body
        mask = os.urandom(4)
        masked = bytes(c ^ mask[i & 3] for i, c in enumerate(msg))
        s.sendall(bytes([0x82, 0x80 | len(msg)]) + mask + masked)
        time.sleep(0.4)

        reply = s.recv(4096)
        op = reply[0] & 0x0F
        ln = reply[1] & 0x7F
        payload = reply[2:2 + ln]
        assert op == 2, f"expected binary frame, got opcode {op}"
        hl = struct.unpack(">H", payload[:2])[0]
        H = payload[2:2 + hl]
        i = 0
        fields = {}
        while i < len(H):
            tag = H[i]; i += 1
            f = tag >> 3; wt = tag & 7
            if wt == 0:
                v = 0; sft = 0
                while True:
                    x = H[i]; i += 1; v |= (x & 0x7F) << sft; sft += 7
                    if not x & 0x80:
                        break
                fields[f] = v
            elif wt == 5:
                fields[f] = struct.unpack("<I", H[i:i + 4])[0]; i += 4
        assert fields.get(1) == 0xFE, f"expected response service_id 254, got {fields}"
        assert fields.get(3) == 7, f"expected echoed token 7, got {fields}"
        s.close()
        print("TLS + WebSocket + Connect path OK:", fields)
        return 0
    finally:
        for p in (front, server):
            p.terminate()
            try:
                p.wait(timeout=3)
            except subprocess.TimeoutExpired:
                p.kill()


if __name__ == "__main__":
    sys.exit(main())
