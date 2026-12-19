# Local hybrid headless probe

Tested on Windows x64 with MSVC 19.44, Debug and Release, and NSDiablo3Decomp dev at `ad7c54475e1869923cc2d5707ac18ed56da30315`. The default build uses no sibling source. This opt-in experiment compiles selected files from the sibling checkout into a separate local executable. It has no install rule, no NSD3Recomp dependency and no game data input. Keep the build directory private.

## Reproduce

From D3Sanctuary with the two repositories side by side, CMake, Visual Studio 2022 C++ tools and Python installed, run in PowerShell

```powershell
cmake -S . -B build-hybrid -G "Visual Studio 17 2022" -A x64 -DD3_DECOMP_ROOT=../NSDiablo3Decomp
cmake --build build-hybrid --config Release
ctest --test-dir build-hybrid -C Release --output-on-failure
./build-hybrid/experiments/headless/Release/d3_headless_probe.exe
```

Expected output

```text
headless: passed ticks=120 callbacks=1 cancelled=1 listener=in-memory
```

Use a separate build directory without D3_DECOMP_ROOT for the ordinary standalone CLI. CMake caches the path in the hybrid build.

## What executed

| Source under src/X/Server | Recovered behavior tested | Supplied by the probe |
|---|---|---|
| System/EncounterTypes.cpp | Construction, reset, timer cancellation request, per-player flag clearing dispatch, counter and waypoint reset, destruction | A single opaque participant, ClearFlags callback and the recovered timer registry. The source identifies its origin as 2.6.2 even in the current dev tree. |
| Network/SNetwork.cpp | Start, running query and conditional stop. Calling stop twice reaches the host stop function exactly once. | An in-memory listener flag. No sockets or service traffic. |
| Timers.cpp | Registration, due-time calculation, owner lookup, cancellation, iteration and dispatch | Clock, game context, memory and synthetic owner records |
| ../Sigma/DataStructures/DataArraysTemplated.cpp and header | Tracking list and templated storage, generation IDs, iteration and deletion | Host allocation, string copy and a host hash for seeding IDs |

D3Sanctuary advances 120 ticks, owns the scene and moves one guest. Every step calls the recovered GameTimersUpdate. At tick 30 a wall blocks the guest. At tick 60 encounter reset cancels a timer due at 80. The other timer fires once at 90 and the guest moves. The probe checks the callback count every tick and requires both handles to expire. No recovered world loader, movement engine or replication runs.

The [adapter](../experiments/headless/adapter/X/Common/Player.h) limits the encounter file to two player iteration declarations. Its real encounter and timer headers still come from Decomp. The [MSVC header](../experiments/headless/msvc.hpp) supplies a host state type and drops GNU attributes for this isolated target. Do not assume compatible layouts or apply it to serialized data. The base constructor and destructor can call reset, so the harness registers its guest only while the derived encounter exists.

## Timer host boundary

The [CMake target](../experiments/headless/CMakeLists.txt) redirects six console-facing includes in Timers.cpp to a [host header](../experiments/headless/timer_host.hpp). It writes the resulting source only into the private build directory and reconfigures when the input changes. The timer function bodies, Timers.h and Sigma data array implementation come from the sibling checkout. The individual-file survey below does not perform this redirection.

The [host](../experiments/headless/timer_host.cpp) supplies one active game context at a time because the recovered data array tracking list is global. The world provides a monotonically increasing 32-bit clock. The game heap and global tracking heap use aligned host allocations through the recovered XMemoryAllocatorInterface. Teardown disposes timers before the tracker and fails on outstanding blocks. Timer IDs are session-local. The host hash and simplified owner records do not establish console ABI compatibility.

The [timer tests](../experiments/headless/timer_tests.cpp) exercise clear, alignment and resize, delayed dispatch, cancellation from a callback, stale handles, owner counts and teardown with pending timers over 16 sessions. Timers.cpp lines 365–379 skip callbacks for missing actor common data (ACD). Actor IDs have no equivalent check there. The test cancels the actor timer before removing its actor so the owner count can be decremented. General actor teardown remains unimplemented.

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

The probe supplies a focused substitute for SGameManager, SigmaMemory and the server clock. The full SigmaMemory.cpp pulls in local, remote and virtual heaps and Nintendo SDK types. Investigate actor teardown and scheduled work before connecting longer-lived actors. Keep the timer regression test isolated from that work.
