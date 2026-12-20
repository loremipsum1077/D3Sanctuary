"""Exercise the synthetic protocol over real loopback TCP sockets."""

import socket
import struct
import subprocess
import sys
import unittest


EXE = sys.argv.pop(1)


def exact(peer, size):
    parts = bytearray()
    while len(parts) < size:
        chunk = peer.recv(size - len(parts))
        if not chunk:
            raise AssertionError("socket closed before a complete frame")
        parts.extend(chunk)
    return bytes(parts)


def receive(peer):
    size = struct.unpack("!I", exact(peer, 4))[0]
    if size > 128:
        raise AssertionError("response frame exceeded limit")
    return exact(peer, size).decode("ascii")


def send(peer, value, fragmented=False):
    body = value.encode("ascii")
    frame = struct.pack("!I", len(body)) + body
    if fragmented:
        for byte in frame:
            peer.sendall(bytes([byte]))
    else:
        peer.sendall(frame)
    return receive(peer)


class Loopback(unittest.TestCase):
    def test_join_move_disconnect_rejoin(self):
        process = subprocess.Popen(
            [EXE, "--port", "0", "--sessions", "5"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

        def cleanup():
            if process.poll() is None:
                process.kill()
            process.communicate(timeout=5)

        self.addCleanup(cleanup)
        ready = process.stdout.readline().split()
        self.assertEqual(ready[0], "READY")
        port = int(ready[1])

        with socket.create_connection(("127.0.0.1", port), timeout=3) as peer:
            peer.settimeout(3)
            self.assertEqual(send(peer, "v2 join 1 1 1"), "v1 error bad_version")
            self.assertEqual(send(peer, "v1 step"), "v1 error no_guest")
            self.assertEqual(send(peer, "v1 ticket 0 1 1"), "v1 error ticket_rejected")
            ticket = send(peer, "v1 ticket 1 1 1", fragmented=True).split()
            self.assertEqual(ticket[:2], ["v1", "ticket"])
            self.assertEqual(len(ticket[2]), 32)
            self.assertEqual(send(peer, "v1 join invalid"), "v1 error ticket_rejected")

        with socket.create_connection(("127.0.0.1", port), timeout=3) as peer:
            peer.settimeout(3)
            joined = send(peer, f"v1 join {ticket[2]}", fragmented=True).split()
            self.assertEqual(joined[:2], ["v1", "joined"])
            self.assertEqual(joined[3:], ["0", "1", "1"])
            actor = joined[2]
            self.assertEqual(send(peer, f"v1 join {ticket[2]}"), "v1 error ticket_rejected")
            self.assertEqual(send(peer, "v1 step"), "v1 tick 1")
            self.assertEqual(send(peer, f"v1 move {actor} 1 1 0"), "v1 move wall 1 1 1")
            self.assertEqual(send(peer, f"v1 move {actor} 2 0 1"), "v1 move moved 1 1 2")
            self.assertEqual(send(peer, f"v1 move {actor} 2 0 1"), "v1 move stale 1 1 2")
            self.assertEqual(send(peer, f"v1 leave {actor}"), "v1 left")
            self.assertEqual(send(peer, "v1 state"), "v1 error no_guest")
            ticket = send(peer, "v1 ticket 1 1 1").split()[2]

        with socket.create_connection(("127.0.0.1", port), timeout=3) as peer:
            peer.settimeout(3)
            joined = send(peer, f"v1 join {ticket}").split()
            self.assertEqual(joined[:2], ["v1", "joined"])
            self.assertNotEqual(joined[2], actor)
            self.assertEqual(send(peer, "v1 state"), f"v1 state {joined[2]} 1 1 1")
            # Closing without leave must release the player.

        with socket.create_connection(("127.0.0.1", port), timeout=3) as peer:
            peer.settimeout(3)
            ticket = send(peer, "v1 ticket 1 1 1").split()[2]
            joined = send(peer, f"v1 join {ticket}").split()
            self.assertEqual(joined[:2], ["v1", "joined"])
            self.assertNotEqual(joined[2], actor)
            peer.sendall(struct.pack("!I", 129))
            self.assertEqual(peer.recv(1), b"")

        with socket.create_connection(("127.0.0.1", port), timeout=3) as peer:
            peer.settimeout(3)
            peer.sendall(struct.pack("!I", 10) + b"v1 join")
            peer.shutdown(socket.SHUT_WR)
            self.assertEqual(peer.recv(1), b"")

        self.assertEqual(process.wait(timeout=5), 0)
        self.assertEqual(process.stdout.read(), "")
        self.assertEqual(process.stderr.read(), "")


if __name__ == "__main__":
    unittest.main()
