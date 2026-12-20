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
| start --synthetic | Loads configured providers via a short-lived data service, then runs a foreground heartbeat loop. No network traffic. |
| data | Reports saved provider totals or checks a single record. |
| status | Reports `stopped` when the OS lock is free. Otherwise checks for a heartbeat within three seconds. |
| stop | Requests shutdown through a local file and waits up to about 2.5 seconds for lock release. Succeeds if already stopped. |
| backup, restore | Reserved until versioned saves exist. Both fail without performing save operations. |

| Exit | Codes |
|---|---|
| 0 | simulation_complete, configured, started (event), running, stopped, data_ready, record_loaded |
| 2 | invalid_arguments |
| 3 | setup_required, runtime_unavailable (plain start), saves_unavailable, data_unprepared, indexed_only, record_missing |
| 4 | busy, already_running, heartbeat_stale, stop_timeout |
| 5 | storage_error, data_setup_failed, invalid_provider, record_unreadable |
| 6 | scene_failed, spawn_failed, schedule_failed, movement_failed, simulation_failed, shutdown_failed |

Retry `busy` after the current command completes. After a timeout, check status again. Never delete lock files to force a restart. OS ownership ends on process exit, and the next start clears any abandoned stop request. The files are internal implementation details. Use the CLI for all control operations.

## Configured data at startup

For a self-contained installation with source configuration, point CMake at a .NET 10 SDK. The native-only build still supports the synthetic process without configured sources and the legacy provider tables.

```powershell
cmake -S . -B build -DD3_DOTNET="$((Get-Command dotnet).Source)"
cmake --build build --config Release
cmake --install build --config Release --prefix build/stage
```

Keep the trusted `d3data` executable beside `d3sanctuary`. TownPortal installs both and saves `data-sources.json` under the instance directory. An example with no external dependencies follows.

```json
{
  "Schema": 1,
  "Sources": {
    "Platform": "None",
    "Base": "",
    "Update": "",
    "ConsoleIndex": "",
    "Packs": "",
    "PackOrder": []
  }
}
```

Use absolute paths for active sources. Platforms are `Switch`, `PS4`, `Loose` and `None`. A PS4 base may have a separate update. A reference index works without archives. A loose export can contain numbered records in category folders under the root, metadata, definitions, pack or loose folders. Archive directories alone supply no gameplay payloads.

Set `Packs` to a folder of schema 1 JSON packs. Each pack has a unique `pack` name and a `datasets` object keyed by category, then ID. A record supplies a JSON `value` or a relative `file`. With explicit `PackOrder`, entries such as `{"File":"balance.json","Enabled":true}` are highest priority first. Unlisted files are disabled. An empty order uses the legacy filename order with explicit replacement validation.

```sh
d3sanctuary setup --data-dir local/demo --json
d3data scan local/demo
d3data coverage local/demo
d3sanctuary data --data-dir local/demo --json
d3sanctuary data --data-dir local/demo --record sno.25/10 --json
d3sanctuary start --synthetic --data-dir local/demo --json
```

Before reporting `started`, the server asks the sibling tool to build a private snapshot from the configuration. The tool validates enabled packs, discovers loose records and resolves priorities using the same Sanctuary library as the launcher previews. No launcher process or prepared cache is required. The native provider retains this snapshot for the process lifetime. Bad sources or a missing tool return `data_setup_failed` before the heartbeat begins. The configuration takes precedence over legacy tables. Each diagnostic invocation sees the latest saved selection. Restart the server to apply edits.

The [C++ provider](../src/data_provider.hpp) exposes `categories()`, `indexed(key)`, `sources(key)` and `load(key)`. Startup reports indexed IDs, winning loose and custom keys, and missing indexed IDs. Language variants count once. An explicit locale suffix such as `@frFR` selects a variant. The default uses a neutral file, then enUS, then the first available locale alphabetically. Custom overrides precede those choices.

Lookup reads only the winning value or file, up to 256 MiB per record. Loose reads check the signature and embedded ID. A missing winning file fails explicitly. The CLI reports source type, byte count and number of providers without printing private paths or values. Keep original folders available. A synthetic server loads these providers but does not simulate the gameplay rules inside them.

### Shared definitions

The [session registry](../src/definitions/registry.hpp) decodes the winning provider lazily. An invalid override stays visible and blocks lower layers. Use `session.definitions().inspect(key)` for source, status, typed values and unresolved keys. Use `find<T>(group, id)`, `balance<Difficulty>(tableId, zeroBasedRow)` and `item(tableId, gbid)` for usable records. Returned pointers live until the session closes. Restart after changing a source. The [loader](../src/definitions/loader.hpp) and [balance helpers](../src/definitions/balance.hpp) are independent of the optional experimental ABI. The headless adapter still exercises its generated serialized block and lock calls.

```sh
d3sanctuary data --data-dir local/demo --validate --json
d3sanctuary data --data-dir local/demo --record sno.20/10 --json
```

The first command reads every winning base key once, including media, and can be expensive. The second checks one key and follows its dependencies. The existing catalog counters cover the whole selection in both cases. The additional counters apply to the requested scope.

| Counter | Meaning |
| --- | --- |
| checked | Keys examined, excluding extra dependency lookups |
| available | Successful raw reads |
| parsed | Records decoded into known types |
| usable | Active typed records with all references satisfied |
| invalid | Failed reads or malformed recognized definitions |

The JSON report also separates `blocked` (unresolved dependencies), `inactive` (no active entries) and `unsupported` (opaque formats). A record query adds `definitionStatus`. The `issues` array gives up to 12 examples, sorted by direct errors before blocked records and then by key. Each includes a record ID, source owner, custom flag, status, first unresolved dependency and reason where applicable. Only identifiers are included. Folder paths and record values stay out of these diagnostics.

A successful raw read still reports `record_loaded` for opaque or invalid data. Check `usable` before consuming a definition. A single lookup also reports type, balance row count and distinct reference and unresolved counts. Unsupported versions, arbitrary JSON and opaque payloads remain accessible through the provider. An index alone supplies no payload.

The [gameplay reader](../src/definitions/gameplay.hpp) accepts these little-endian loose SNO layouts. The file version selects the layout, including when a pack supplies a file. Unsupported versions remain opaque.

| Group | PS4 | Switch | Decoded fields |
| --- | --- | --- | --- |
| 20 GameBalance | 2466 | 2467 | Item rows (kind 2), difficulty (28), salvage (29) |
| 52 Treasure class | 58 | 59 | Choice, no-drop and level settings, modifiers, child classes, specific items and affixes |
| 25 Monster | 1498 | 1499 | Skill ranges and timers, treasure slots, flee settings, behaviors, movement and target styles, attacker cap state |
| 3 AI behavior | 20 | 21 | Eight state slots |
| 4 AI state | 34 | 35 | Two decision lists, priority, timing, conditions, power, target, movement and state transitions |

The PS4 item reader was exercised on local loose exports. Switch and the monster, AI and treasure layouts were checked against synthetic records. Archive-only selections still need loose files or packs. These decoders do not run AI, roll drops or evaluate item formulas. Power, condition, actor, affix, label and style IDs are retained as data. Usability covers the supported reference graph only.

Monster dependencies include behavior, attacker cap state and treasure class. Behavior slots link to AI states. Treasure classes check child classes and specific item GBIDs. Cycles, missing children and ambiguous item IDs block those references. The first specific item lookup indexes winning balance records by GBID. Console item IDs are computed from the serialized ASCII name. `item(gbid)` requires an unambiguous ID across tables. `item(tableId, gbid)` looks within one table. Both check the selected row's salvage and random treasure references independently. A specific-item drop checks that the item exists without following its eventual salvage rewards.

A trailing zero-health, zero-damage difficulty row is counted but excluded from row access. A salvage table containing only absent IDs is inactive.

#### Typed custom packs

A schema 1 example with a difficulty override and a scene linked to a marker set follows.

```json
{
  "schema": 1,
  "pack": "garden",
  "datasets": {
    "sno.20": {"10": {"value": {"$definition": "difficulty", "rows": [
      {"scalars": [1, 1, 0, 0, 0, 1]}
    ]}}},
    "sno.33": {"11": {"value": {"$definition": "scene", "bounds": [0, 0, 0, 12, 12, 4], "rows": [12]}}},
    "sno.24": {"12": {"value": {"$definition": "markers", "broadcast": 5, "rows": [[1, 2, 3]]}}}
  }
}
```

Use a decimal SNO as the record key and up to 1,024 rows. Pack priority applies to the entire definition. File entries can also supply a supported loose binary or the compact version 1 format. Compact actor, marker and scene fields cover the experimental subset only. Existing six-word compact items remain readable.

| Group | $definition | Fields |
| --- | --- | --- |
| 20 | difficulty | Each row has six `scalars` in health, damage, magic find, gold find, XP bonus and crushing blow order, plus optional unsigned `platinum` and `flags` |
| 20 | salvage | Each row lists normal, magic, rare and legendary treasure class IDs in level order starting at 1. Use -1 for absent IDs |
| 20 | items | Rows require a unique signed `gbid` and nonnegative required `level`. Optional fields are `overrides` in salvage quality order, `actor`, `type`, `itemLevel`, `sockets`, `stack`, `gold`, `base`, `set`, `randomTreasure` and `flags` |
| 52 | treasure | `choose` (0 one, 1 all, 2 shared all, 3 shared one), `noDrop`, `level`, `ancient` and `rows`. Each row has `kind` (0 child, 1 label, 2 item, 3 legendary, 4 targeted legendary). Use `child` for a class SNO or `item` for an item GBID. Other fields include `chance`, `weight`, `quantity`, `delta`, `affixes` and `condition` |
| 25 | monster | Up to six `behaviors`, eight `skills` (min, max, weight, timer), eight `movement` IDs, three `targets`, `capState` and five `treasure` slots (first kill, normal, rare, champion, light champion) |
| 3 | behavior | `states` in idle, suspicious, aggressive, fleeing, custom A/B/C and setup order |
| 4 | state | `decisions` contains one or two action arrays. Actions support `priority`, `warmup`, `warmupDelta`, `weight`, `power`, `movement`, `target`, `cooldown`, `cooldownDelta`, `cooldownType`, `nextState` (slot 0–7) and up to five `conditions` with kind, target, power and four numeric parameters |
| 33 | scene | `bounds` holds three coordinates followed by three positive extents. Each row is a marker set ID |
| 24 | markers | Nonnegative `broadcast` and exclusion rows of x, y and positive radius |
| 1 | actor | `bounds` holds height, radius and broadcast radius. `state` is an AI state ID. Omit rows |

Try the [standalone example pack](../examples/packs/garden.json) with no console selection. All five definitions should be usable. Inspect `sno.25/104` to follow the monster's two direct dependencies. Use -1 for absent ID slots. Short slot arrays are padded. See [GameplayPack.cs](../src/ServerData/GameplayPack.cs) for the complete field names and defaults.

### Local format D3P1

The Sanctuary data tool writes `packs.d3p` in enabled priority order and `console.d3p` with reference and loose entries. Each starts with ASCII `D3P1` and an unsigned 32-bit entry count. Integers are little-endian. Text is UTF-8 with a 32-bit byte length. Each entry has a one-byte tag and text key. Tag 0 is an index entry with no other fields. The other tags add an owner name and a text field holding an absolute loose path (1), inline JSON (2) or absolute pack resource path (3). Tag 4 holds the original inline JSON followed by a 32-bit byte count and a compact typed definition. A base pack key also overrides its registered localized variants. A missing manifest contributes no records.
