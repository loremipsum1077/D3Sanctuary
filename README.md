# D3Sanctuary

A planned standalone Diablo III game server targeting the Windows retail PC client first. The first playable milestone is one player entering a private world, moving, and leaving cleanly on loopback.

**Status**  The [server dependency map](docs/SERVER-DEPENDENCIES.md) guides the first independent C++ simulation. The Windows Release build has run a synthetic world for 120 ticks. [Retail compatibility](docs/PC-COMPATIBILITY.md) is a primary development goal. No retail build has been verified to connect.

Run the deterministic simulation after following the [build and install steps](docs/MANAGEMENT.md).

For a repeatable local test path, use the [local server test guide](docs/LOCAL-SERVER-TEST.md). It covers the clean-checkout simulation and the optional full headless server smoke check with a synthetic guest.

The [synthetic loopback listener](docs/LOOPBACK.md) accepts real local TCP connections to the independent world and uses a single-use test ticket across connections. Its versioned fixture protocol is for transport tests; PC packet decoding and retail session handoff are still separate work.

```sh
build/stage/bin/d3sanctuary simulate --json
build/stage/bin/d3sanctuary simulate --walk --json
```

The walk scenario drives a simulated player around a wall and checks five rejected inputs. The original scenario remains available without `--walk`. One test marker moves four times in an 8 × 8 scene with zero players. The command exits after checking the final position and cleanup. It needs no game installation, configuration or running service.

The [management CLI](docs/MANAGEMENT.md) builds independently and runs a synthetic process for launcher development. It opens no game endpoint. D3TownPortal will live in a separate repository.

The optional [hybrid headless probe](docs/HYBRID.md) runs recovered scheduling, actor lookup, attribute storage and formulas, healing, resource regeneration, [two-actor combat](docs/HYBRID.md#synthetic-duel), encounter, timer, data array and network lifecycle code from a local NSDiablo3Decomp checkout. The default build remains independent. The separate [clang-cl survey](docs/HYBRID.md#compile-survey) compiles 132 unchanged server sources with desktop headers and three with temporary edits. A [desktop executable](docs/HYBRID.md#desktop-link-and-inventory) links nine complete server files and twelve Common and Sigma files. Two offline 120-tick sessions check binary fixture loading and caching, game balance scaling, salvage selection, actor collision, inherited AI broadcast tags and actor-owned timers. The [bulk link inventory](docs/HYBRID.md#bulk-link-inventory) measures the remaining dependencies with whole Common, Sigma and BlizzardCore objects. The optional [PC protobuf target](docs/PC-COMPATIBILITY.md#private-pc-protobuf-generation) generates private C++ bindings from the local Windows install. No target requires NSD3Recomp.

Read the [implementation plan](docs/PLAN.md) and [privacy rules](AGENTS.md). This repository contains no game files.
