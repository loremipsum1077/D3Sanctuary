#!/usr/bin/env python3
"""TLS terminator in front of the plaintext bgs WebSocket/RPC listener.

The retail PC client connects to port 1119 with TLS (wss://). The C++ bgs server
speaks plaintext WebSocket, so this forwards:

    client --TLS--> tls_front (127.0.0.1:1119) --cleartext--> bgs_server

A self-signed certificate is generated at runtime into an ignored directory the
first time it is needed; it is never committed. The client accepts it only when
its certificate-trust check is relaxed on the client side (see the local launcher
kept on the test PC) -- this front does not change the client.

Local only. Usage:
    python tls_front.py --listen 1119 --forward 11190 [--certdir .tls]
"""
import argparse
import os
import socket
import ssl
import subprocess
import time
import sys
import threading


CERT_DAYS = 30


def ensure_cert(certdir):
    """Generate a self-signed cert/key into certdir if absent or old. Returns (cert, key)."""
    os.makedirs(certdir, exist_ok=True)
    cert = os.path.join(certdir, "server.pem")
    key = os.path.join(certdir, "server.key")
    fresh = time.time() - (CERT_DAYS - 5) * 86400
    if os.path.exists(cert) and os.path.exists(key) and os.path.getmtime(cert) > fresh:
        return cert, key
    openssl = _find_openssl()
    if not openssl:
        sys.exit("tls_front: openssl not found; cannot generate a test certificate")
    # Git's openssl opens files through the ANSI code page, so a non-ASCII
    # folder name fails. Run it in the folder and pass plain file names.
    subprocess.run(
        [openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", str(CERT_DAYS),
         "-subj", "/CN=local-test", "-addext",
         "subjectAltName=DNS:us.actual.battle.net,DNS:eu.actual.battle.net,"
         "DNS:kr.actual.battle.net,IP:127.0.0.1",
         "-keyout", "server.key", "-out", "server.pem"],
        check=True, cwd=certdir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    return cert, key


def _find_openssl():
    from shutil import which
    for name in ("openssl", r"C:\Program Files\Git\mingw64\bin\openssl.exe",
                 "/mingw64/bin/openssl", "/usr/bin/openssl"):
        p = which(name) if os.sep not in name and "/" not in name else (name if os.path.exists(name) else None)
        if p:
            return p
    return None


def pump(src, dst):
    try:
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    finally:
        for s in (src, dst):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def handle(tls_conn, forward_port):
    try:
        back = socket.create_connection(("127.0.0.1", forward_port))
    except OSError as e:
        print("tls_front: cannot reach bgs server:", e, flush=True)
        tls_conn.close()
        return
    t = threading.Thread(target=pump, args=(tls_conn, back), daemon=True)
    t.start()
    pump(back, tls_conn)
    t.join(timeout=1)
    tls_conn.close()
    back.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--listen", type=int, default=1119)
    ap.add_argument("--forward", type=int, default=11190)
    ap.add_argument("--certdir", default=os.path.join(os.path.dirname(__file__), ".tls"))
    ap.add_argument("--ready-file", help="write this file once listening (for tests)")
    args = ap.parse_args()

    cert, key = ensure_cert(args.certdir)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    try:
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    except ValueError:
        pass

    lsock = socket.socket()
    lsock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    lsock.bind(("127.0.0.1", args.listen))
    lsock.listen(8)
    actual = lsock.getsockname()[1]
    print(f"tls_front: TLS on 127.0.0.1:{actual} -> 127.0.0.1:{args.forward}", flush=True)
    if args.ready_file:
        with open(args.ready_file, "w") as f:
            f.write(str(actual))

    while True:
        raw, _ = lsock.accept()
        try:
            conn = ctx.wrap_socket(raw, server_side=True)
        except ssl.SSLError as e:
            print("tls_front: TLS handshake failed:", e, flush=True)
            raw.close()
            continue
        threading.Thread(target=handle, args=(conn, args.forward), daemon=True).start()


if __name__ == "__main__":
    main()
