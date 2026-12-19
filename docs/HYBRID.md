# Local hybrid headless probe

Tested on Windows x64 with MSVC 19.44, Release, and NSDiablo3Decomp dev at `ad7c54475e1869923cc2d5707ac18ed56da30315`. The default build uses no sibling source. This opt-in experiment compiles two unmodified files from the sibling checkout into a separate local executable. It has no install rule, no NSD3Recomp dependency and no game data input. Keep the build directory private.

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
headless: passed ticks=120 timer_cancellations=1 listener=in-memory
```

Use a separate build directory without D3_DECOMP_ROOT for the ordinary standalone CLI. CMake caches the path in the hybrid build.

## What executed

| Source under src/X/Server | Recovered behavior tested | Supplied by the probe |
|---|---|---|
| System/EncounterTypes.cpp | Construction, reset, timer cancellation request, per-player flag clearing dispatch, counter and waypoint reset, destruction | A single opaque participant, ClearFlags callback and one registered timer ID. The source identifies its origin as 2.6.2 even in the current dev tree. |
| Network/SNetwork.cpp | Start, running query and conditional stop. Calling stop twice reaches the host stop function exactly once. | An in-memory listener flag. No sockets or service traffic. |

D3Sanctuary owns all 120 ticks, the scene, one guest, a wall rejection at tick 30 and a successful move at tick 90. The harness explicitly calls encounter reset at tick 60. The timer test verifies cancellation only. No recovered scheduler, map loader, player object, movement engine or replication runs.

The [adapter](../experiments/headless/adapter/X/Common/Player.h) limits the encounter file to two player iteration declarations. Its real encounter and timer headers still come from Decomp. The [MSVC header](../experiments/headless/msvc.hpp) supplies a host state type and drops GNU attributes for this isolated target. Do not assume compatible layouts or apply it to serialized data. The base constructor and destructor can call reset, so the harness registers its guest only while the derived encounter exists.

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

## Next integration test

Timers.cpp depends on SGameManager game context, server time, Sigma memory and data arrays, plus actor and actor-common-data owner lookups. First isolate an ownerless timer and exercise registration, dispatch at a controlled tick and cancellation. Check that invalid owners cannot receive callbacks before adding actor-backed timers. Keep the existing encounter probe as a regression test.
