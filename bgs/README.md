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
- `connection.hpp` — per-connection state machine (upgrade → RPC), including
  local authentication, initial login data, hero creation, and hero listing.
  Socket- and TLS-independent, so it is unit-tested with synthetic bytes.
- `web.hpp` — the web login page. The account name and password typed there are
  checked against `auth.db`; a right answer gets a one-time ticket (ten minutes)
  that the client hands back in `VerifyWebCredentials`, so each connection plays
  as its own account. Start the server with `--require-accounts` to turn away
  unknown names and wrong passwords; without it an empty or unknown name plays as
  the first account, as before.
- `heroes.hpp` — each account's heroes and the PC client's create/list
  message encoding. Set `D3_DATA_DIR` to an absolute folder in private storage
  to keep accounts and heroes in its `auth.db` and `characters.db`
  ([databases](../docs/DATABASES.md)); without it heroes live in memory.
- `bgs_server.cpp` — a loopback TCP listener with a session per connection.
- `test_bgs.cpp` and `test_resources.py` — synthetic protocol and resource tests.

## Build and test

    cmake -S . -B build && cmake --build build && ctest --test-dir build

The first configure downloads SQLite into the build folder (see the
[databases](../docs/DATABASES.md#sqlite-itself)).

## TLS

The listener speaks **plaintext** WebSocket. The retail client uses TLS, so for a
real-client test put a TLS terminator in front on 1119 that forwards cleartext to
this listener. Generate any test certificate into ignored scratch storage and
**never commit a certificate or private key**. A native TLS front is a follow-up.

The message shapes follow the public Battle.net RPC design. This is our own
implementation; do not copy GPL/AGPL server code into it, and keep any generated
`.proto` bindings in ignored storage, not in the repo.

## Current client result

On the guarded Windows 2.8.0.99920 client, a fictional account can create a hero.
The server saves the hero and returns it at fresh login. Selecting that hero opens
the lobby as party leader. Start Game gets a local match, and the client shows the
loading screen and connects to `127.0.0.1:6665`.

The [gateway](../docs/PC-COMPATIBILITY.md#playing-with-the-pc-client) listens there
and connects the client to the Switch-data server. The hero can enter the world.
