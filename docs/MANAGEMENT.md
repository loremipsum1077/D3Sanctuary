# D3Sanctuary management CLI v1

D3TownPortal can launch this executable directly and consume standard output. This build supports process supervision, a separate in-memory simulation, and backups of the saves that the login server and the game server keep in the same data folder ([databases](DATABASES.md)). `play` starts the login server, the game server, the gateway and the guarded PC client from the player's own builds ([play](PLAY.md)).

## Build and test

Use CMake 3.20 or newer with a C++17 compiler. Tests use Python 3. Set `-DBUILD_TESTING=OFF` to build without Python. The first configure downloads SQLite from sqlite.org into the build folder. Without internet access, pass `-DSANCTUARY_SQLITE_DIR=<folder with sqlite3.c and sqlite3.h>`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix build/stage
```

### Server data

Install only `d3sanctuary` from the staging directory. TownPortal can configure it through **Finish setup**, **Save source** and **Save packs**. A new instance also works without any data. To try the included synthetic pack in a fresh scratch directory with PowerShell, run from the repository root after installation.

```powershell
$server = "build/stage/bin/d3sanctuary.exe"
$demo = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString()))
& $server setup --data-dir $demo.FullName --json
@{ Schema = 1; Sources = @{ Platform = "None"; Packs = (Resolve-Path examples/packs).Path } } |
    ConvertTo-Json -Depth 5 | Set-Content (Join-Path $demo.FullName "data-sources.json") -Encoding utf8
& $server data --data-dir $demo.FullName --validate --json
& $server data --data-dir $demo.FullName --record sno.25/104 --json
```

The garden pack supplies five usable definitions. The monster references a behavior and a treasure class. A catalog query without either flag reports indexed, missing, loose and custom ID counts. Validation checks winning records and their dependencies. Check the counts and issues even when the catalog opens successfully. A record lookup reports its source, byte count and definition status without printing file contents or paths.

Use absolute paths in the private schema 1 `Sources` object.

| Field | Meaning |
|---|---|
| Platform | `None` (default), `Loose`, `PS4` or `Switch` |
| Base | Export folder or unpacked console folder. Loose scans visit the root, `metadata`, `definitions`, `pack`, `loose`, `2.7.7/loose` and `save/2.7.7/loose` in order. Later folders win. |
| Update | Optional separate PS4 update. Merged layouts and adjacent `-patch` or `-UPDATE` folders are recognized. |
| ConsoleIndex | Optional external 2.7.7 `coretoc.dat`. When omitted, Sanctuary searches the selected layout. Index entries alone supply no record bytes. Archive layouts are checked for the base and patch files. The server does not extract CPK payloads. |
| Packs | Folder of schema 1 JSON packs. An entry supplies an inline `value` or a pack-relative `file`. |
| PackOrder | Array of choices such as `[{"File":"garden.json","Enabled":true}]`, highest priority first. Unlisted files stay disabled. With no choices, later filenames win and each override must name the next provider in `replaces`. |

Startup and diagnostics build the same catalog in memory. The running instance keeps its selection until restart. Diagnostics read the latest saved configuration. Keep external resources accessible because they open on demand. A saved configuration takes precedence over legacy `console.d3p` and `packs.d3p` files. Invalid settings fail before the startup heartbeat. No helper process or temporary provider tables are needed.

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

`version` identifies the CLI build. `ok` indicates command success. State can be `unknown` when a command makes no observation, `unconfigured`, `stopped`, `synthetic` or `playing`. All v1 responses set `playable` to false.

| Command | Behavior |
|---|---|
| setup | Creates the directory and management-v1 marker. Safe to repeat. Returns `configured`. |
| doctor | Checks setup and process health. The top-level `nativeData` flag identifies a combined build. Of the runtime capabilities, synthetic, saves (backup and restore) and play are implemented. |
| data | Opens the catalog. Use either `--validate` for coverage or `--record KEY` for a single lookup. |
| start --synthetic | Runs one foreground heartbeat loop per directory. No child processes or network traffic. |
| play | Starts every program and the client, writes events while it works and ends with `stopped` when the client closes or `stop` is asked ([play](PLAY.md)). Options: `--no-client`, `--port-base N` (needs `--no-client`), `--any-client`, `--host ADDRESS` (friends join at this private address of this computer; accounts need passwords), `--join ADDRESS` (only the client, for a friend's game) ([playing with friends](PLAY.md#playing-with-friends)). |
| bugreport | Writes `bugreports/<UTC time>.zip` with the newest logs, paths and names taken out. Returns its name in `report`. |
| heroes | Lists the local accounts and their heroes in `accounts`, read only, so it works while the servers run: `[{"id":1,"name":"Local","hasPassword":false,"heroes":[{"id":1,"name":"...","class":"Barbarian","level":12,"hardcore":false,"seasonal":false,"female":false,"created":0,"lastPlayed":null}]}]`. Times are Unix seconds. Code `heroes_listed`. |
| account | Changes accounts: `account create --name N`, `account password --name N`, `account rename --name N --new-name M`, `account delete --name N`. Add `--password-stdin` to `create` or `password` to read a password (4 to 128 characters) from the first line of standard input; `password` without it removes the password. Passwords are stored as salted PBKDF2-SHA256 and never printed. Names are 1 to 32 characters, compared without case. `delete` also deletes the account's heroes and is refused with `saves_in_use` while the servers run. Returns `account_created`, `password_set`, `password_removed`, `account_renamed` or `account_deleted` with `accountId`. |
| settings | Seasons and events ([settings](SETTINGS.md)). Lists every allowed setting in `settings` (`id`, `group`, `kind`, `value`, `default`, `low`, `high`, `label`), and with `--set ID=VALUE` or `--reset ID` (or `--reset all`) saves `settings.json` first. They take effect the next time play starts the game server. Returns `settings_listed` or `settings_saved`. |
| status | Reports `stopped` when the OS lock is free. Otherwise checks for a heartbeat within three seconds. |
| stop | Requests shutdown through a local file and waits up to about 2.5 seconds for lock release, or 60 seconds for `play`. Succeeds if already stopped. |
| backup | Copies `auth.db` and `characters.db` into `backups/<UTC time>/` with SQLite's online backup, safe while the servers run. Returns `backed_up` and the folder name in `backup`. |
| restore --backup NAME | Checks the backup, keeps the current saves in `backups/<UTC time>-before-restore/`, then replaces them. Refuses with `saves_in_use` while a login or game server has them open. Returns `restored`. |

| Exit | Codes |
|---|---|
| 0 | simulation_complete, configured, started (event), running, stopped, data_ready, record_loaded, backed_up, restored, report_written, heroes_listed, settings_listed, settings_saved, account_created, password_set, password_removed, account_renamed, account_deleted |
| 2 | invalid_arguments, invalid_name, invalid_password, unknown_setting, invalid_setting_value |
| 3 | setup_required, runtime_unavailable (plain start), saves_unavailable (no saves to back up), backup_missing, account_missing, data_unprepared, indexed_only, record_missing, play_unconfigured, play_config_invalid, settings_invalid (play), host_unavailable, program_missing, game_server_outdated, decomp_missing, game_data_missing, client_missing, client_unsupported |
| 4 | account_exists, busy, already_running, heartbeat_stale, stop_timeout, saves_in_use, port_in_use |
| 5 | storage_error, settings_invalid (settings), invalid_provider, record_unreadable, data_setup_failed, backup_invalid |
| 6 | scene_failed, spawn_failed, schedule_failed, movement_failed, simulation_failed, shutdown_failed, tables_failed, service_failed, service_timeout, client_failed |

Retry `busy` after the current command completes. After a timeout, check status again. Never delete lock files to force a restart. OS ownership ends on process exit, and the next start clears any abandoned stop request. The files are internal implementation details. Use the CLI for all control operations.
