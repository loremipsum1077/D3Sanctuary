# D3Sanctuary management CLI v1

D3TownPortal can launch this executable directly and consume standard output. This build supports process supervision and a separate in-memory simulation. It has no worker, game listener, profiles or saves. Keep Play disabled. A future worker must confirm world readiness separately from process health.

## Build and test

Use CMake 3.20 or newer with a C++17 compiler. Tests use Python 3. Set `-DBUILD_TESTING=OFF` to build without Python.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix build/stage
```

### Run the independent world

```sh
build/stage/bin/d3sanctuary simulate --json
```

The default simulation runs the zero-player fixture. It runs without setup, storage, sockets or real-time pacing. An 8 × 8 scene contains one non-player marker starting at (1, 1). At ticks 30, 60, 90 and 120 it advances one cell along the x axis. The command captures the final position, releases the world and reports `simulation_complete` with `ticks=120`, `players=0`, `moves=4` and `finalCell=[5,1]`. The player count is captured before shutdown. State describes this run only.

### Walk a scripted player

```sh
build/stage/bin/d3sanctuary simulate --walk --json
```

This deterministic run issues one input every ten ticks. The grid starts at (0, 0) in the top left. S marks the spawn, # a wall, B a blocking entity, + the path and F the final position.

```text
...F..
.S#+B.
.+#+..
.+++..
......
```

Seven steps succeed. Two attempts hit walls, one tries to skip a cell, one hits the blocker and one leaves the grid. Each rejected move must preserve the player's position. The run ends at tick 120 with one player recorded before shutdown, five rejections and final cell (3, 0).

Walking takes a player handle, increasing sequence number and cardinal unit delta. Every fresh sequence is consumed even on rejection. A player can complete one step per tick, starting on tick 1. Scheduled marker updates execute during the step before the script submits input. The fixture runs in process without a network peer or a retail client.

### Exercise launcher supervision

From the repository root, use a disposable directory for management files. For launcher use, pass an absolute path in private, user-writable local storage. Reserve one directory per instance. Never point it at a game installation or existing save directory.

```sh
build/stage/bin/d3sanctuary setup --data-dir local/demo --json
build/stage/bin/d3sanctuary start --synthetic --data-dir local/demo --json
```

Keep the second command running. In another terminal from the same directory run

```sh
build/stage/bin/d3sanctuary doctor --data-dir local/demo --json
build/stage/bin/d3sanctuary status --data-dir local/demo --json
build/stage/bin/d3sanctuary stop --data-dir local/demo --json
```

## Launcher contract

Pass arguments individually. Read newline-delimited JSON continuously. Each short command emits one object. Foreground `start` flushes a `started` event and emits a terminal event on orderly exit. Treat unexpected EOF or process exit as loss of the instance. Check the schema before consuming fields and ignore unknown fields. Example status while running

```json
{"schema":1,"version":"0.1.0","command":"status","ok":true,"code":"running","state":"synthetic","playable":false}
```

`version` identifies the CLI build. `ok` indicates command success. State can be `unknown` when a command makes no observation, `unconfigured`, `stopped` or `synthetic`. All v1 responses set `playable` to false.

| Command | Behavior |
|---|---|
| setup | Creates the directory and management-v1 marker. Safe to repeat. Returns `configured`. |
| doctor | Checks setup and process health. Adds boolean capabilities for synthetic, retail, nsd3recomp and saves. Only synthetic is implemented. |
| start --synthetic | Runs one foreground heartbeat loop per directory. No child processes or network traffic. |
| status | Reports `stopped` when the OS lock is free. Otherwise checks for a heartbeat within three seconds. |
| stop | Requests shutdown through a local file and waits up to about 2.5 seconds for lock release. Succeeds if already stopped. |
| backup, restore | Reserved until versioned saves exist. Both fail without performing save operations. |

| Exit | Codes |
|---|---|
| 0 | simulation_complete, configured, started (event), running, stopped |
| 2 | invalid_arguments |
| 3 | setup_required, runtime_unavailable (plain start), saves_unavailable |
| 4 | busy, already_running, heartbeat_stale, stop_timeout |
| 5 | storage_error |
| 6 | scene_failed, spawn_failed, schedule_failed, movement_failed, simulation_failed, shutdown_failed |

Retry `busy` after the current command completes. After a timeout, check status again. Never delete lock files to force a restart. OS ownership ends on process exit, and the next start clears any abandoned stop request. The files are internal implementation details. Use the CLI for all control operations.
