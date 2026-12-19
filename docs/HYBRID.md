# Local hybrid headless probe

Tested on Windows x64 with MSVC 19.44, Debug and Release, and NSDiablo3Decomp dev at `ad7c54475e1869923cc2d5707ac18ed56da30315`. The default build uses no sibling source. This opt-in experiment compiles selected files from the sibling checkout into a separate local executable. It has no install rule, no NSD3Recomp dependency and no game data input. Keep the build directory private.

## Reproduce

From D3Sanctuary with the two repositories side by side, CMake, Visual Studio 2022 C++ tools and Python installed, run in PowerShell

```powershell
cmake -S . -B build-hybrid -G "Visual Studio 17 2022" -A x64 "-DD3_DECOMP_ROOT=$((Resolve-Path ../NSDiablo3Decomp).Path)"
cmake --build build-hybrid --config Release
ctest --test-dir build-hybrid -C Release --output-on-failure
./build-hybrid/experiments/headless/Release/d3_headless_probe.exe
```

Expected output

```text
headless: passed ticks=120 callbacks=1 cancelled=1 actor=retired listener=in-memory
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

D3Sanctuary advances 120 ticks, owns the scene and moves one guest. Each step runs the recovered timer pass and queue driver. At tick 20 the first actor update publishes a synthetic integer attribute. At tick 30 a wall blocks the guest. At tick 60 encounter reset cancels a timer due at 80. An actor-owned timer fires once at 90 and the guest moves. The host marks the actor for removal at tick 119 and checks that actor and common-data handles expire at 120. The probe checks the callback count every tick and requires both handles to expire. No recovered world loader, movement engine or replication runs.

The [adapter](../experiments/headless/adapter/X/Common/Player.h) limits the encounter file to two player iteration declarations. Its real encounter and timer headers still come from Decomp. The [MSVC header](../experiments/headless/msvc.hpp) supplies a host state type and drops GNU attributes for this isolated target. Do not assume compatible layouts or apply it to serialized data. The base constructor and destructor can call reset, so the harness registers its guest only while the derived encounter exists.

## Timer host boundary

The [CMake target](../experiments/headless/CMakeLists.txt) redirects six console-facing includes in Timers.cpp to a [host header](../experiments/headless/timer_host.hpp). It writes the resulting source only into the private build directory and reconfigures when the input changes. The timer function bodies, Timers.h and Sigma data array implementation come from the sibling checkout. The individual-file survey below does not perform this redirection.

The [host](../experiments/headless/timer_host.cpp) supplies one active game context at a time because the recovered data array tracking list is global. The world provides a monotonically increasing 32-bit clock. The game heap and global tracking heap use aligned host allocations through the recovered XMemoryAllocatorInterface. Teardown disposes timers before the tracker and fails on outstanding blocks. Timer IDs are session-local. The host hash and simplified owner records do not establish console ABI compatibility.

The [timer tests](../experiments/headless/timer_tests.cpp) exercise clear, alignment and resize, delayed dispatch, cancellation from a callback, stale handles, owner counts and teardown with pending timers over 16 sessions. Timers.cpp lines 365–379 skip callbacks for missing actor common data (ACD). Actor IDs have no equivalent check there. Register actor timers through the host's actor_timer method so retirement cancels them before the next timer pass. Direct ACD timers rely on the recovered lookup at dispatch. The test removes their owner before the due tick.

## Actor lifecycle and update queue

The [preparation script](../experiments/headless/prepare_queue.py) checks five source files against normalized SHA-256 digests before selecting declarations and complete functions in the private build directory. It needs Python even when hybrid tests are disabled. Use the reviewed revision above. On source drift, review the ranges and their dependencies before updating the digests. The default build skips this step.

| Source at ad7c5447 | Recovered behavior used | Host responsibility |
|---|---|---|
| Server/SGame.h and SGame.cpp | Update records, 128 buckets, insertion, earlier rescheduling, removal, update acknowledgement, counters and the queue processing loop | Initialize the queue and clock, close each tick, handle the attribute update kind. Logging, buffs, spawn scripts, inventory and crowd control hooks are inactive. |
| Server/Actors/Actors.cpp | Actor lookup, selection and release of attribute buckets, triggering an attribute update | Allocate a minimal non-item actor, bind common data, cancel owned work and release records. |
| Common/ActorCommonData.h | Checked lookup, direct lookup and owner resolution | Store reduced records in the recovered data arrays. Validate external handles before direct lookup. |
| Common/Attributes/FastAttribute.cpp and FastAttributeStructs.h | Parameterized attribute key construction and decoding | Stage integer writes by key, coalesce duplicates and publish on dispatch. No definition tables, derived values, regeneration or network sync. |

The [actor tests](../experiments/headless/actor_tests.cpp) cover generation changes after slot reuse, separate parameter values, coalescing, invalid keys, deferred deletion, cancellation on shutdown, 100 updates in one bucket, FIFO order across tick 128 and the difference between zero delay during a timer callback and after dispatch. The host advances through every intermediate tick. Explicit delays are limited to 0 through 127. This fixture supports 256 live actors in one session and the scripted timeline stays within 32-bit server time.

## Compile survey

From an x64 Visual Studio developer shell, run both passes against the same checkout. The script compiles individual objects in temporary storage, prints relative paths with the first diagnostic, then removes the objects. It does not link them. A successful survey command means the scan finished. Inspect the compiled count for actual successes.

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

## Remaining dependencies

The probe supplies a focused substitute for SGameManager, SigmaMemory and the server clock. The full SigmaMemory.cpp pulls in local, remote and virtual heaps and Nintendo SDK types. Next isolate attribute definitions, pooled groups and dirty dependency evaluation. The synthetic attribute map remains the test control.
