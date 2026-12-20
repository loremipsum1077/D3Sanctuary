# Synthetic loopback listener

`d3_loopback` connects the independent `World` and `Guest` classes to a real TCP socket. It binds **only** to IPv4 `127.0.0.1`, accepts one client at a time, and keeps one synthetic 6 × 5 world across sessions. Each connection owns one guest. Closing the socket releases that guest. It uses no game installation, account, save, certificate or retail message.

## Build and run

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target d3_loopback
ctest --test-dir build -C Release --output-on-failure
```

On Windows, run `build/Release/d3_loopback.exe --port 0 --sessions 2` from a separate terminal. On a single-configuration build, use `build/d3_loopback` instead. Port `0` chooses an available loopback port. The first output line is `READY <port>`. Set `--sessions` to the number of client connections you want to serve (1–100); the process exits after that many connections close. The executable is also installed to `bin` by CMake.

The CTest `loopback` case starts the process itself, uses its announced port and checks fragmented input, an unsupported version, ticket handoff across sockets, join, movement rejection and acceptance, leave, dropped-connection cleanup, rejoin, and oversized and incomplete frames. It needs no fixed port. The `handoff` case checks expiry and one-use behavior without waiting for real time.

## Test protocol

This is a synthetic protocol for the transport milestone, **not** Diablo III's protocol. Each request and response is UTF-8 text preceded by a four-byte unsigned length in network byte order. The body must be 1–128 bytes. Commands have whitespace-separated fields and start with `v1`. An empty, incomplete or oversized frame closes the connection. The listener waits up to five seconds for the next bytes on an open client socket.

| Request | Response | Meaning |
|---|---|---|
| `v1 ticket 1 x y` | `v1 ticket token` | Issue a local test handoff for a spawn cell. The second `1` is the guest API version. |
| `v1 join token` | `v1 joined actor tick x y` | Consume the token and admit one guest at its requested free cell. |
| `v1 step` | `v1 tick tick` | Advance the synthetic world one tick after join. This replaces a real-time clock for deterministic tests. |
| `v1 state` | `v1 state actor tick x y` | Read the guest's authoritative position. |
| `v1 move actor sequence dx dy` | `v1 move result tick x y` | Validate a cardinal one-cell move. The returned position is authoritative even when the move is rejected. |
| `v1 leave actor` | `v1 left` | Release the guest. |

Failures return `v1 error reason`. Each 32-character ticket expires after 30 seconds, can be redeemed once, and is replaced by the next issued ticket. Issuing one does not reserve a spawn cell; the join can still fail if it is occupied. The world rejects stale sequences, movement before the first tick, blocked cells, out-of-bounds moves and unknown actors. A new connection receives a new actor ID. Tickets exist only in memory and are never printed by the server. They are a synthetic session boundary, not an account identity or Battle.net login.

## Next boundary

Keep the transport and world API behind an adapter. The next step is a PC payload decoder and a retail session path. The [PC message schema loader](../tools/pc_message_schema.py) resolves IDs and checks a private descriptor table against the installed client, but it does not parse network packets. A retail client needs its own endpoint selection, login and lobby path, PC framing and messages, and server-side world data. See the [PC compatibility plan](PC-COMPATIBILITY.md). Do not point a retail client at this synthetic port; its bytes will be rejected by the fixture protocol.
