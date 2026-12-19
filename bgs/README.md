# bgs transport

The PC Diablo III client reaches Battle.net over **TLS on port 1119 → WebSocket
(subprotocol `v1.rpc.battle.net`) → the "bgs" RPC**. Each WebSocket binary frame
carries one RPC message:

    [2-byte big-endian header length][Header protobuf][body protobuf]

The Header names the target service (by hash on first contact), the method, a
correlation token, and the body size. The client's very first message is
`ConnectionService.Connect` (service hash `0x65446991`, method 1), carrying its
own component info ("BGS C++ SDK"). This was confirmed from a real client
capture.

This directory implements that transport with no external dependencies:

- `proto.hpp` — minimal protobuf wire reader/writer.
- `websocket.hpp` — WebSocket accept-key (self-contained SHA-1 + Base64) and
  frame encode/decode.
- `bgs.hpp` — the RPC header/framing and the connection message shapes.
- `connection.hpp` — per-connection state machine (upgrade → RPC), answers
  `ConnectionService.Connect` and logs every other call so the login sequence can
  be mapped. Socket- and TLS-independent, so it is unit-tested with synthetic
  bytes.
- `bgs_server.cpp` — a loopback TCP listener that runs a `Session` per client.
- `test_bgs.cpp` — unit tests, including the real captured Header bytes.

## Build and test

    cmake -S . -B build && cmake --build build && ctest --test-dir build

## TLS

The listener speaks **plaintext** WebSocket. The retail client uses TLS, so for a
real-client test put a TLS terminator in front on 1119 that forwards cleartext to
this listener. Generate any test certificate into ignored scratch storage and
**never commit a certificate or private key**. A native TLS front is a follow-up.

The message shapes follow the public Battle.net RPC design. This is our own
implementation; do not copy GPL/AGPL server code into it, and keep any generated
`.proto` bindings in ignored storage, not in the repo.
