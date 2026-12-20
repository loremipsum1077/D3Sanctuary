# Local server test

[Blizzless DiIiS](https://github.com/blizzless/blizzless-diiis#installation) documents a local test path: prepare PostgreSQL (or Docker Compose), publish the .NET server, start it, create an account and connect its supported 2.7.4.84161 client. Its [Compose file](https://github.com/blizzless/blizzless-diiis/blob/test-stable/docker-compose.yml) starts the database and server together. D3Sanctuary has a different current test boundary: the default build runs a standalone simulation, and the optional full headless build boots server code and admits an in-memory synthetic guest. The latter uses console 2.7.7 messages and game data. It has no retail login, database, external game socket or account creation flow.

## Fast check in a clean checkout

Run this on Windows or macOS with CMake 3.20+, a C++17 compiler and Python 3. It uses synthetic data and is also run in CI.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

For a visible one-player walk, run `build/stage/bin/d3sanctuary simulate --walk --json` after the install step in [Management](MANAGEMENT.md). The CTest `guest` and `management` cases exercise admission and the synthetic process lifecycle without a client or game installation. The `loopback` case runs a [local TCP listener](LOOPBACK.md) and checks a synthetic client over sockets.

## Full local server smoke check on Windows

This check runs the server's original startup, a populated starting world for 120 ticks, two guest visits, movement, an orderly logout, a dropped connection and shutdown. The synthetic guest uses an in-memory link. Nothing is exposed on the network. It requires your own console 2.7.7 game data, a local NSDiablo3Decomp checkout, SIMDe, and an x64 Visual Studio developer shell with `clang-cl` and `link.exe`. Keep the data, generated executable and all output private. See [Full server baseline](HYBRID.md#full-server-baseline) for build details.

```powershell
python experiments/headless/link_server.py ../NSDiablo3Decomp build/simde --full
$env:D3_GAME_DATA = '<private console data directory>'
python tools/local_server_smoke.py
```

The data directory must contain `CPKs`. The runner exits 0 and prints `server_smoke: passed` only if the host exits successfully and both guest departure modes complete with decoded messages and saves. It exits 1 on a runtime failure or timeout, and 2 for missing prerequisites. It prints no game paths or raw server output. For a failure, run `build/desktop/full/d3_full_server.exe $env:D3_GAME_DATA` directly in your private shell to inspect the host's stage and reason. The runner clears export, replacement and stub-skip environment overrides for a repeatable baseline. Set `--timeout` if the data load takes longer than 180 seconds.

## Retail client milestone

The [PC compatibility plan](PC-COMPATIBILITY.md) tracks the desktop build and the missing login, PC message and session handoff work. A successful full smoke check proves the in-memory console guest flow; it does not establish a retail client connection. The [synthetic loopback listener](LOOPBACK.md) verifies a separate transport path into the independent world. Before a client test, implement and verify PC framing and session handoff, then record the client build, endpoint, join, movement, reconnect and shutdown results separately. Keep local certificates, client changes, credentials and captures outside this repository.
