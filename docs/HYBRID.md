# Local hybrid headless probe

Tested on Windows x64 with MSVC 19.44, Debug and Release, and NSDiablo3Decomp dev at `ad7c54475e1869923cc2d5707ac18ed56da30315`. The default build uses no sibling source. This opt-in experiment compiles selected files from the sibling checkout into a separate local executable. It has no install rule, no NSD3Recomp dependency and no game data input. Keep the build directory private.

## How the code was brought up

This summary moved here from the plan. The Windows probe first ran recovered encounter, timer, data array and network lifecycle code in a synthetic world. The [timer integration](#timer-host-boundary) uses a host allocator and a single game context. The [queue driver and actor lookups](#actor-lifecycle-and-update-queue) run against host-created actors. The [attribute engine](#recovered-attributes) uses recovered pooled storage and 18 reviewed formulas. [Health and resource updates](#health-and-resource-updates) run on the recovered queue, and a [synthetic duel](#synthetic-duel) exercises physical damage, regeneration, damage reduction and two deaths. The [compile survey](#compile-survey), the [desktop link](#desktop-link-and-inventory) and the [bulk link](#bulk-link-inventory) then led to the [full link](#full-link-and-first-boot), which has no unresolved symbols, boots the original server into a populated starting world and now serves the PC client through the gateway. Keep the standalone tests as controls. Evaluate each additional subsystem with a compile check, a link check and an observed behavior.

## Reproduce

From D3Sanctuary with the two repositories side by side, CMake, Visual Studio 2022 C++ tools with C++20 support and Python installed, run in PowerShell

```powershell
cmake -S . -B build-hybrid -G "Visual Studio 17 2022" -A x64 "-DD3_DECOMP_ROOT=$((Resolve-Path ../NSDiablo3Decomp).Path)"
cmake --build build-hybrid --config Release
ctest --test-dir build-hybrid -C Release --output-on-failure
./build-hybrid/experiments/headless/Release/d3_headless_probe.exe
```

Expected output

```text
headless: passed ticks=120 callbacks=1 cancelled=1 deaths=2 actors=retired listener=in-memory
```

Use a separate build directory without D3_DECOMP_ROOT for the ordinary standalone CLI. CMake caches the path in the hybrid build.

## What executed

| Source under src/X/Server | Recovered behavior tested | Supplied by the probe |
|---|---|---|
| System/EncounterTypes.cpp | Construction, reset, timer cancellation request, per-player flag clearing dispatch, counter and waypoint reset, destruction | A single opaque participant, ClearFlags callback and the recovered timer registry. The source identifies its origin as 2.6.2 even in the current dev tree. |
| Network/SNetwork.cpp | Start, running query and conditional stop. Calling stop twice reaches the host stop function exactly once. | An in-memory listener flag. No sockets or service traffic. |
| Timers.cpp | Registration, due-time calculation, owner lookup, cancellation, iteration and dispatch | Clock, game context, memory and synthetic owner records |
| ../Sigma/DataStructures/DataArraysTemplated.cpp and header | Tracking list and templated storage, generation IDs, iteration and deletion | Host allocation, string copy and a host hash for seeding IDs |

The [actor and update queue integration](#actor-lifecycle-and-update-queue) also runs selected functions from larger source files.

D3Sanctuary advances 120 ticks, owns the scene and moves one guest. Each step runs the recovered timer pass and queue driver. At tick 20 the first actor update publishes an integer attribute and verifies that 10 vitality at a factor of 4 contributes 40 hit points. At tick 30 a wall blocks the guest. At tick 60 the actor has recovered from 100 to 106 of 160 hit points and from 10 to 22 mana. Encounter reset cancels a timer due at 80. An actor-owned timer fires once at 90 and the guest moves. The [duel](#synthetic-duel) runs alongside these actions. The host marks both actors for removal at tick 119 and checks that all actor and common-data handles expire at 120. No recovered world loader, movement engine or replication runs.

The [adapter](../experiments/headless/adapter/X/Common/Player.h) limits the encounter file to two player iteration declarations. Its real encounter and timer headers still come from Decomp. The [MSVC header](../experiments/headless/msvc.hpp) supplies a host state type and drops GNU attributes for this isolated target. Do not assume compatible layouts or apply it to serialized data. The base constructor and destructor can call reset, so the harness registers its guest only while the derived encounter exists.

## Timer host boundary

The [CMake target](../experiments/headless/CMakeLists.txt) redirects six console-facing includes in Timers.cpp to a [host header](../experiments/headless/timer_host.hpp). It writes the resulting source only into the private build directory and reconfigures when the input changes. The timer function bodies, Timers.h and Sigma data array implementation come from the sibling checkout. The individual-file survey below does not perform this redirection.

The [host](../experiments/headless/timer_host.cpp) supplies one active game context at a time because the recovered data array tracking list is global. The world provides a monotonically increasing 32-bit clock. The game heap and global tracking heap use aligned host allocations through the recovered XMemoryAllocatorInterface. Teardown disposes timers before the tracker and fails on outstanding blocks. Timer IDs are session-local. The host hash and simplified owner records do not establish console ABI compatibility.

The [timer tests](../experiments/headless/timer_tests.cpp) exercise clear, alignment and resize, delayed dispatch, cancellation from a callback, stale handles, owner counts and teardown with pending timers over 16 sessions. Timers.cpp lines 365–379 skip callbacks for missing actor common data (ACD). Actor IDs have no equivalent check there. Register actor timers through the host's actor_timer method so retirement cancels them before the next timer pass. Direct ACD timers rely on the recovered lookup at dispatch. The test removes their owner before the due tick.

## Actor lifecycle and update queue

The [preparation script](../experiments/headless/prepare_queue.py) checks the reviewed source files and attribute definition table against normalized SHA-256 digests before selecting declarations and complete functions in the private build directory. It needs Python even when hybrid tests are disabled. Use the reviewed revision above. On source drift, review the ranges and their dependencies before updating the digests. The default build skips this step.

| Source at ad7c5447 | Recovered behavior used | Host responsibility |
|---|---|---|
| Server/SGame.h and SGame.cpp | Update records, 128 buckets, insertion, earlier rescheduling, removal, update acknowledgement, counters and the queue processing loop | Initialize the queue and clock, close each tick, handle the attribute update kind. Logging, buffs, spawn scripts, inventory and crowd control hooks are inactive. |
| Server/Actors/Actors.cpp | Actor lookup, selection and release of attribute buckets, triggering an attribute update | Allocate a minimal non-item actor, bind common data, cancel owned work and release records. |
| Common/ActorCommonData.h | Checked lookup, direct lookup and owner resolution | Store reduced records in the recovered data arrays. Validate external handles before direct lookup. |
| Common/Attributes/FastAttribute.cpp and FastAttributeStructs.h | Attribute keys, pooled groups, dirty recalculation, aggregation and selected formulas | Bind the actor group and read the published cache between ticks. |

The [actor tests](../experiments/headless/actor_tests.cpp) cover generation changes after slot reuse, separate parameter values, coalescing, invalid keys, deferred deletion, cancellation on shutdown, 100 updates in one bucket, FIFO order across tick 128 and the difference between zero delay during a timer callback and after dispatch. The host advances through every intermediate tick. Explicit delays are limited to 0 through 127. This fixture supports 256 live actors in one session and the scripted timeline stays within 32-bit server time.

## Recovered attributes

The [attribute host](../experiments/headless/attribute_host.cpp) uses the sibling checkout's 1,485-entry definition table directly. Each actor owns a recovered attribute group. The host stages writes through the original setters and calls FastAttribGroupApplyDirty on the scheduled update. The normal engine getter can calculate a dirty value immediately, so the host's published reads use the cache. The integer test API reports no entry when a value returns to its default. The floating-point API falls back to the definition's default.

The probe compiles 18 reviewed expressions from the table. Six actor expressions calculate total strength, dexterity, intelligence, vitality, armor and the hit points contributed by vitality. Five more calculate current health, the level contribution, maximum health and two stages of regeneration. Five resource expressions calculate the current value, maximum, percentage bonus, effective maximum and regeneration rate for a given pool. The two item expressions calculate armor subtotal and total. Other expressions remain disabled. A definition's presence alone does not establish working gameplay behavior.

| Dependency | What runs |
|---|---|
| Common/Attributes/FastAttribute.cpp | Application and game initialization, base and cached values, dependency traversal, dirty and modified keys, group merging and removal, and formula compilation callbacks |
| Common/BBE.cpp and BBEUtil.cpp | Selected tokenizer, expression compiler, evaluator and callback initialization functions. The build converts compound literals to C++20 aggregate syntax for MSVC. |
| Common/Definitions/GameBalanceDefinition.cpp | Function lookup, operand counts, minimum, maximum, clamping and rounding down |
| Sigma/DataStructures and Sigma/Math | Pooled maps and lists, chained group storage and the complete MathGeneral.cpp translation unit |

The adapter resolves ordinary names, aggregate inputs (`.Agg`), shared values (`#NONE`) and the current resource parameter. This lets two pools reference the same actor level while keeping their modifiers separate. It provides a local function table, delegates value resolution to the recovered evaluator, and leaves network compressor registration inactive. No external formula input, arbitrary bytecode, live inventory or game assets are involved. The standalone CLI remains C++17.

The [attribute tests](../experiments/headless/attribute_tests.cpp) verify that shared bonuses propagate through primary stats into hit points, unchanged writes stay out of the modified list, and an armor group raises the test actor's armor from 26 to 41 before removal restores 26. They also test 1,025 groups, handle reuse and teardown across chained storage blocks.

## Health and resource updates

The [host](../experiments/headless/vitals.cpp) opts synthetic actors into recurring attribute updates. Each dispatch publishes dirty inputs, refreshes the actor cache and runs the recovered regeneration functions for living actors using elapsed ticks since activation or the previous update. The host publishes changes again before scheduling the next update. A missing secondary slot is skipped to avoid resolving the primary twice.

The [vitals tests](../experiments/headless/vitals_tests.cpp) cover healing modifiers, suppression, frozen and zero health, reduced caps, reserved capacity, independent Hatred and Discipline, Fury decay, mana recovery outside combat and spending. In this revision the BBE compiler gives the ternary higher precedence than multiplication. The per-pool stop flag removes the flat term while percentage recovery continues. The separate actor-wide check blocks both pools during combat. These observations apply to the pinned source and fixture.

The host supplies combat state and omits player services, achievements, script callbacks, buff effects, combat logging and replication.

## Synthetic duel

The [probe](../experiments/headless/probe.cpp) scripts two actors on the same server clock. Only the guest moves in the synthetic scene. The host supplies attack timing and physical damage amounts. Attacks are independent of range, AI, weapon rolls and skill targeting.

| Tick | Guest HP | Rival HP | Event |
|---|---:|---:|---|
| 60 | 106 | 40 | Before attacks |
| 60 | 6 | 20 | Guest hits for 20 and rival returns 100 |
| 90 | 8 | 26 | Both regenerate on staggered update ticks |
| 90 | 8 | 0 | Guest hits for 30. The host sets guest regeneration to −24 HP per second. |
| 100 | 0 | 0 | The next 20-tick regeneration interval delivers 8 damage |

The [combat adapter](../experiments/headless/vitals.cpp) accepts one immediate health change per payload. It uses the recovered damage eligibility and reduction functions, pooled damage attributes, and selected branches of PowerHelper_DamageInit, PowerAPI_DoDamage and sApplyDamageAttribute. Negative regeneration enters through PowerAPI_DoHitpointRegen. It skips the melee reduction step. A hit publishes the target's dirty attributes immediately and refreshes its alive flag. Death here means zero health, no new attacks and no further regeneration. The host explicitly retires the records. Power instances, timed buffs, death animations, loot and XP are outside this path.

The [combat tests](../experiments/headless/combat_tests.cpp) also check invalid and expired handles, immunity, fake damage, health floors, partial and full damage-reduction recharge, exact lethal damage and overkill.

## Compile survey

On Decomp `ad7c5447`, the [survey](../experiments/headless/survey.py) scanned all 135 server translation units with C++17, exceptions enabled and the x64 Windows SDK. The survey checks for an AMD64 COFF object after each successful compilation and discards temporary files. Counts include empty hooks. The survey does no linking or execution.

| Compiler and inputs | Unchanged .cpp files compiled | Temporarily edited .cpp files compiled | Failed |
|---|---:|---:|---:|
| MSVC 19.44, stock | 4 | 0 | 131 |
| Clang 23.1.6 in clang-cl mode, stock | 6 | 0 | 129 |
| clang-cl with desktop headers | 132 | 0 | 3 |
| Same with optional source ports | 132 | 3 | 0 |

Use an x64 Visual Studio developer shell with Clang available. The test used LLVM's Clang driver with explicit CL mode and the x86_64-pc-windows-msvc target. Pass `--binary` with a compiler path if clang-cl.exe is outside PATH. The Decomp checkout needs its local generated headers and Lua tables. SIMDe is a header-only dependency of the desktop survey. No Recomp source or runtime is required.

```powershell
git clone --depth 1 --branch v0.8.2 https://github.com/simd-everywhere/simde.git build/simde
python experiments/headless/survey.py ../NSDiablo3Decomp --compiler clang-cl
python experiments/headless/survey.py ../NSDiablo3Decomp --compiler clang-cl --desktop build/simde
python experiments/headless/survey.py ../NSDiablo3Decomp --compiler clang-cl --desktop build/simde --port --require-all
```

The stock Clang pass first stopped at the missing multibyte state type in 122 files, zlib layout checks in six and ARM NEON in one. Clang accepts the Nintendo memory fence's non-ARM builtin. The [desktop overlay](../experiments/headless/desktop_overlay.py) keeps the original static assertions active and leaves the checkout untouched.

- Windows uses a 32-bit long. Restore 64-bit storage for zlib counters and the recovered opaque mutex and semaphore records. This does not implement synchronization or establish compatibility with a Windows zlib binary.
- Match actor bit-field packing and reserve script return storage in base-class padding. Provide Windows spellings for string comparisons and the multibyte state type.
- Use SIMDe for Domino's NEON operations in Physics/DominoServer.cpp and SWorld.cpp. Physics behavior still needs numerical tests.
- Only `--port` edits temporary views of three complete sources. LuaScript/ScriptEventParams.cpp assigns inherited storage in the constructor body. LuaScript/LuaScriptInterface_wrap.cpp preserves 64-bit Lua constants. System/SNephalemRift.cpp uses 64-bit hero keys.

The script reports the first diagnostic per failed file. By default a zero exit status means the survey finished. Add `--require-all` for a failing exit status on any missing object. The existing headless probe continues to use its own selected functions and adapters.

### MSVC comparison

Run the original passes against the same checkout.

```powershell
python experiments/headless/survey.py ../NSDiablo3Decomp
python experiments/headless/survey.py ../NSDiablo3Decomp --adapted
```

Of 135 server files, four compiled with stock MSVC. These were Network/SNetwork.cpp and three empty hooks in ItemMail.cpp, Network/ServerMon.cpp and Shell/SConsoleCommand.cpp. The adapted pass added System/EncounterTypes.cpp and the empty LuaScript/LuaDebugger.cpp hook. A separate check using only the MSVC header compiled five files, with the player adapter required for the sixth.

| First diagnostic in adapted pass | Files | Examples |
|---|---:|---|
| string.h line 1121, C3646 | 70 | Timers, SActorMovement, Powers |
| os_MemoryFenceApi-os.horizon.h line 17, C3861 | 52 | SGameManager, SGame, SWorld, ActorAI, Loot |
| zlib.h line 1361, C4430 | 5 | Compression declarations |
| arm_neon.h line 21, C1189 | 1 | Architecture-specific intrinsics |
| interlocked.h line 15, C2065 | 1 | Atomic operations |

These are first errors only. Other compiler, generated input and link requirements may remain. Results describe this checkout and toolchain.

## Desktop link and inventory

From the same x64 Visual Studio shell, use the [desktop builder](../experiments/headless/link_server.py) with the SIMDe checkout above. It needs clang-cl and Microsoft link.exe with the Windows SDK and CRT library paths configured. Use `--binary` to select an alternate Clang driver. Omit `--inventory` for a quick executable build.

```powershell
python experiments/headless/link_server.py ../NSDiablo3Decomp build/simde --inventory
./build/desktop/d3_desktop_headless.exe
```

The builder compiles nine complete, unedited server translation units plus twelve Common and Sigma units covering actor inheritance, collision, sphere arrays, intersections, global SNOs, actor and marker tag tables, math, timing, random selection, pools and data arrays. It also builds BlizzardCore System_Hardware.cpp to test the desktop clock frequency. It requires a successful link and test run before copying the executable into ignored build storage. It uses the desktop header overlay, with two additional offline reservations in SGame.h. The pending join and account kick maps retain their size and alignment without constructing account records or protobuf messages. No code in this target may use those maps.

| Server unit | Behavior exercised |
|---|---|
| SMemoryPools.cpp | Create and dispose four global pools with the shared tracked allocator |
| Timers.cpp | Advance 120 ticks and dispatch once at tick 90 with a live actor owner, then verify its timer count returns to zero |
| System/EncounterTypes.cpp | Reset an empty encounter at tick 60 and cancel the timer due at 80 |
| AI/BrainTranslate.cpp | Allocate the subsystem and clear a pending movement target and delays for a placed actor |
| NoSpawnTree.cpp | Populate the tree from a translated scene and test an exclusion circle |
| sub_71007d4810.cpp | Check world classification and index lookup |
| sub_71007d4d20.cpp | Select a portal SNO and query a world before and after marking it for deletion |
| AI/AIBroadcast.cpp | Activate and disable a broadcast, check recipient filtering and the next update time |
| Network/SNetwork.cpp | Start, query and stop an in-memory listener |

The [desktop host](../experiments/headless/desktop_main.cpp) supplies one thread-local game context, clock advancement and two synthetic monsters per session. It checks teardown after each session. No sockets, player admission, navigation or combat run in this executable. The earlier hybrid probe still tests synthetic combat separately.

### Binary fixture loading and collision

The [placement fixture](../experiments/headless/placement.cpp) seeds a synthetic global SNO table. Four offline group pointers route scene, marker set, actor and game balance requests to a [single-threaded cache](../experiments/headless/desktop_group.hpp). The [source selector](../experiments/headless/placement_sources.py) checks normalized file hashes before extracting reviewed methods into temporary storage. These include serialized block loading, read and release paths adapted to the cache, world lookups and actor bounds.

The [loader](../experiments/headless/definition_loader.cpp) uses a private little-endian fixture format. Its 20-byte header holds version, group, SNO, block offset and byte count. Scenes add six floats for bounds before a list of marker IDs. Marker sets contain a broadcast radius override and exclusion circles. A monster supplies height, collision radius, broadcast radius and AI state. The recovered block loader allocates the payload and calls a bounded memory reader. The host converts values into owned records and resolves scene references before cache insertion. These bytes are generated in memory for the harness.

Tests reject truncated, mismatched and malformed records, invalid circles and missing dependencies. Nested reads reuse one record. Explicit eviction refuses pinned entries and releases unlocked records for lazy reload. The two actors share one decoded definition.

The host checks finite positions, world and scene bounds and exact inclusion in spawn exclusion circles. Rejected placements preserve the previous location. Recovered `LocationSetBounds` computes actor volumes. The complete ActorCollision, XSphereArray and Intersect files handle movement updates and queries. Tests cover sphere candidates outside cylinders, cylinder and line hits, masks, ignored IDs, stale positions and separate worlds. The AI broadcast reaches a living neighbor five units away and skips dead and distant recipients. The AI merge callback only records the recipient.

### Descriptor and tag tests

The [binary reader](../experiments/headless/binary_tables.hpp) runs the recovered complex and variable-array traversal against reviewed game balance field lists. The fixture validates version, ID, offset, byte count and row stride before dispatch. A truncated row, invalid offset, unsupported table and non-finite health fail before cache publication. Only difficulty and salvage tables use this path. Both have a single array of flat rows. The full descriptor runtime, retail archive access and nested allocation remain open.

The complete ActorCommon.cpp resolves an actor's radius of two when its marker is absent or out of range. A valid marker overrides that radius to five and inherits the AI state from the actor. Tag reads use recovered pooled maps and the linked actor and marker metadata. The host builds these maps from fixture fields.

Game balance fast locks pin rows for the session because the recovered difficulty getter returns a pointer after its scoped lock ends. Tests check health, damage, reward values and the high-level clamp. The [salvage check](../experiments/headless/balance_access.cpp) runs the recovered treasure-class routine for four qualities and verifies an item-specific override. Two synthetic item definitions supply the GBID index. Full inventory eligibility, affixes and crafting remain separate dependencies.

### Full server baseline

The optional diagnostic pass builds all 135 server files with the three temporary ports and the standard desktop headers. It links them against the CRT, kernel32 and an empty entry point with `/OPT:NOREF`. It intentionally excludes the desktop host, Common and Sigma implementations to measure what the server files require. Its unresolved count is a baseline before adding services. No partial executable is used.

For Decomp `ad7c5447`, LINK reported **2,440 distinct unresolved symbols** across 8,317 symbol and object pairs. The builder checks the distinct count against LNK1120. The private `build/desktop/inventory.json` maps decorated names to readable signatures and referring source files. Family labels are heuristic. Keep the report local.

A second diagnostic link adds the twelve supporting units, the host heap and [platform bindings](../experiments/headless/desktop_platform.cpp) with selected Common and Sigma methods. It keeps the standard headers and excludes the fixture and partial Server methods. It resolved **95** symbols and introduced **0**, leaving **2,345**. The private `build/desktop/inventory-support.json` lists the support files, resolved and introduced names and remaining references. These counts describe the full diagnostic link. The smaller executable links cleanly.

| External service | Referring server objects | Current desktop coverage |
|---|---:|---|
| ThreadGlobals storage and Blizzard thread lookup | 109 each | Single active context |
| SigmaMemoryFree / SigmaMemoryNew | 103 / 82 | Tracked desktop allocator |
| GroupDefinition::LockR / GlobalSNOGet | 66 / 63 | Offline read adapter and recovered global table lookup |
| GameGetServerTime / ActorCommonData::GetPlace | 61 each | Session clock and recovered location access |
| DisplayInternalError / ExitProgram | 60 each | Fail the harness on assertions |

The largest sets of unresolved references belong to SPlayer.cpp (426), LuaScript/ScriptUtil.cpp (372), Actors/Actors.cpp (308), SGame.cpp (274) and Powers/SpellEffect.cpp (272). Counts overlap. Adding these numbers would count shared services more than once.

## Bulk link inventory

Run the following command in the same developer shell. It also runs the small desktop executable and both earlier inventory passes.

```sh
python experiments/headless/link_server.py ../NSDiablo3Decomp build/simde --bulk
```

At `ad7c5447` the compiler accepted all 209 Common, 75 Sigma and 12 BlizzardCore units. The VFS overlay preserves pointer-width map values and 64-bit integers across the Windows data model. It redirects one 64-bit cast in TypeExtensions.cpp and supplies an alloca compatibility header. The [layout overlay](../experiments/headless/desktop_layouts.py) handles MS ABI base padding in Job and console I/O tasks, including temporary constructor edits in ConsoleIO_Tasks.cpp. ParentTask stores the counter before the event on desktop. Avenger uses a diagnostic representation with separate virtual interfaces and one trailing reference object for the mail sender. Size assertions remain enabled and the overlay also checks selected offsets. These compile checks do not establish binary compatibility with console I/O or DemonWare dispatch.

The bulk passes reuse whole objects and omit partial providers, offline class substitutions and the desktop entry point. They use the same 135 server objects as the server-only pass. Every row below compares against that baseline.

| Providers | Server symbols resolved | Original still missing | New requirements | Total unresolved |
|---|---:|---:|---:|---:|
| Server alone | 0 | 2,440 | 0 | 2,440 |
| Selected support and host | 95 | 2,345 | 0 | 2,345 |
| Common and Sigma | 2,048 | 392 | 554 | 946 |
| Common, Sigma and BlizzardCore | 2,093 | 347 | 524 | 871 |
| Above plus desktop clock | 2,093 | 347 | 520 | 867 |

Compared with Common and Sigma alone, BlizzardCore satisfied 125 references and introduced 50. The [timing adapter](../experiments/headless/desktop_clock.cpp) supplies a monotonic nanosecond clock, its frequency, conversion to a time span and thread sleep. The executable checks elapsed time and the recovered CPU timing query. Simulation time still advances deterministically. Remaining families include 256 classified as D3, 105 Nintendo, 56 Lua and 16 protobuf. These labels are heuristics. Review the actual providers before allocating platform work.

The small executable remains the quick runtime test. The bulk link is diagnostic. See the [full link](#full-link-and-first-boot) for the version that runs. Keep `build/desktop/bulk-compile.json`, `inventory-bulk.json` `inventory-core.json` and `inventory-clock.json` local. They list compilation failures and the remaining symbols for the shared and BlizzardCore passes. A resolved symbol alone does not establish compatible layouts or correct behavior.

## Full link and first boot

`--full` links all 431 recovered units into one executable with the original definition readers, the recovered library sources and a small set of desktop services. Run it in the same developer shell.

```powershell
python experiments/headless/link_server.py ../NSDiablo3Decomp build/simde --full
./build/desktop/full/d3_full_server.exe <game data folder>
```

The build also needs `cmake` on the path: it embeds the [SQL files](DATABASES.md) and, the first time, downloads SQLite into the build folder. The folder can also come from `D3_GAME_DATA`. It is the console 2.7.7 data layout with a `CPKs` folder, extracted from your own copy. It is opened read-only. Without it the program stops cleanly with exit code 4 when it needs the archives. No window opens. The host opens a socket only when `D3_SERVE_PORT` is set, and only on 127.0.0.1. Keep the executable, the report and the logs in ignored build storage.

### How missing symbols are handled

The linker reports what is missing and [the stub generator](../experiments/headless/link_stubs.py) writes a source file into the build directory. The generated file is never committed. Every missing symbol falls into one of four groups.

| Group | Count | Behavior |
|---|---:|---|
| Forwarded | 13 | The function exists, but its declaration differs in return type or class spelling. The console ABI ignores that and the Windows one does not. The call goes to the real function. |
| Absent | 84 | Rendering, sound, menu and console party services in a [reviewed list](../experiments/headless/server_absent.txt). The body is empty and returns zero. |
| Stub | 253 | Logs `unimplemented: <name>` with a call stack, then aborts. |
| Zeroed data | 8 | Zero-initialized and listed at startup. |

The link finishes with **0** unresolved symbols. The bulk inventory above had 867. Linking extra original units removed most of the difference. Set `D3_STUB_SKIP=1` to continue past stubs for a survey. A run with that setting is not a valid test result.

### What runs

The original startup completes. All startup subsystems initialize, the archives and hotfix patches load and the in-memory listener starts. One game is created and the application's own server thread updates it. The starting world is generated from the game data with 289 scenes and runs for 120 ticks. Then a synthetic guest visits twice and the host disposes the game and stops the listener. Five runs in a row passed without reaching a stub.

Two host choices affect what this proves.

- Preload lists skip fonts, textures, sounds, shaders and other kinds that only a client reads.
- The host completes the queue of background loads before it creates a game. The client frame loop did this before. Fast definition locks return blank fallback data without an error while a record is still queued. The first attempts created an empty world for this reason, so the host now fails unless the world has scenes and actors appear around the guest.

### Synthetic guest

The [guest](../experiments/headless/full_guest.cpp) uses an in-memory link instead of a socket. The original listener accepts the link as a normal remote connection. Both directions carry the recovered console message encoding with its packet framing. The hero is a level 1 barbarian built in memory. No save file is read or written.

| Step | What the original server does |
|---|---|
| Join request | Resolves the account and hero, validates the request and admits the player |
| Setup finished | Loads the hero, places it at the act's start point and sends the world, quests, inventory and nearby actors |
| Loading finished | Removes the loading buff that holds the hero still |
| One step | Checks speed, time and path, then moves the hero. The guest receives no correction. |
| Logout | Saves the hero through the original save path, ends the session and frees the connection |
| Rejoin | Loads the saved hero on a new connection and repeats the checks |
| Lost connection | The second visit ends without a logout. The server saves and removes the hero on its own. |

Scenes sleep until a player is near. The world holds no actors before the join and about 225 around the start point afterwards. The guest learned about 56 to 65 of them and decoded every message it received, from 65 to 71 kinds per visit. An earlier run kept every scene awake and created about 2,477 actors across the whole world.

### Blockers in the order they appeared

| # | Blocker | Status |
|---:|---|---|
| 1 | Nintendo local network address helper in a static initializer | Desktop version |
| 2 | Console language and default locale | Fixed to en-US |
| 3 | Secondary definition heap is null | Shares the main definition heap |
| 4 | Console network interface and address helpers | Reports no interface |
| 5 | Process sleep, account and save-data services | Desktop sleep, no user |
| 6 | Null type descriptors for client definition groups | Original definition units linked |
| 7 | Game archives | Read from the supplied folder |
| 8 | Client network statistics, image collections and game records | Original unit or empty record |
| 9 | Sound bank and UI setup during preload | Absent |
| 10 | Console party calls, network timestamp and pending connections | Absent, local clock, none pending |
| 11 | Host and server thread updating the same game | Host takes the original lock |
| 12 | Background loads never complete | Host advances the queue |
| 13 | Blank act definition and empty world | Host waits for preload |
| 14 | Appearance buffers, streamed sounds and fonts in the full preload | Absent or skipped |
| 15 | Online item blacklist and controller query while spawning | Absent |
| 16 | Console library allocator and base class of connections | Host memory |
| 17 | Application mode unset, so the server refuses to send | Set to the original dedicated server mode |
| 18 | Party lookups for the account and hero | One synthetic hero |
| 19 | Hero held still after joining | Guest reports that loading finished |
| 20 | Logout ignored | Guest starts the logout timer first, as the original client does |
| 21 | Now and then a step got lost or the game worker crashed | The host read game data while the game worker changed it. The host now stops both server threads first, as the original application could. |

### Next to implement

1. **PC data.** This boot reads console 2.7.7 data, optionally with [PC 2.8.0 values on top](PC-COMPATIBILITY.md#console-data-with-pc-values). A PC installation alone lacks the server's part. Next compare actors, animations and collision meshes.
2. **PC messages.** The [gateway](PC-COMPATIBILITY.md#playing-with-the-pc-client) translates them, and the PC client enters the world. Most messages have been seen only in the first area.
3. **More than one player.** The loopback server accepts one client at a time and starts a new game for each.
4. **More than one player or game.** The party lookups describe one hero. `SGameManager::MAX_SGAMES` is 1 in this source, so plan for one process per game.

## Remaining dependencies

The probe supplies a focused substitute for SGameManager, SigmaMemory and the server clock. The full SigmaMemory.cpp pulls in local, remote and virtual heaps and Nintendo SDK types. Next trace power ownership, timed effects and death event delivery. Verify each expression and its inputs before expanding the supported set.
