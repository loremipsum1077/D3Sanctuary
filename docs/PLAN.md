# Roadmap for an independent dedicated server

The first playable milestone is one disposable guest entering a private world, moving and leaving cleanly on loopback. Build the simulation in D3Sanctuary. Target the Windows retail client first. Develop the PC adapter and server core in parallel. Track macOS compatibility separately.

## Project boundaries

| Project | Responsibility |
|---|---|
| NSDiablo3Decomp | Primary source of evidence about 2.7.7 server behavior, data dependencies and ordering. Record findings in the [dependency map](SERVER-DEPENDENCIES.md). |
| NSD3Recomp | Optional comparison for native platform behavior and headless tests. Its PS4-backed empty-world probe at revision `18c0bbbf` reports 120 ticks. We have not independently reproduced it here. |
| D3Sanctuary | Own the C++ simulation, data interfaces, session handling, persistence and [management CLI](MANAGEMENT.md). Build and test with synthetic inputs in a standalone checkout. |
| D3TownPortal | Separate launcher. Manage installation and processes through the CLI. Enable Play only for a verified client and ready world. |

The default build stays independent. The optional [hybrid probe](HYBRID.md) compiles selected server files directly from a local Decomp checkout. No target requires Recomp. Follow [repository rules](../AGENTS.md). Keep recovered code, generated bindings, private data and Recomp implementation out of this tree.

## Hybrid integration track

The Windows probe now runs recovered encounter, timer, data array and network lifecycle code in a synthetic world. The [timer integration](HYBRID.md) uses a host allocator and a single game context. The [queue driver and actor lookups](HYBRID.md#actor-lifecycle-and-update-queue) now run against host-created actors. The [attribute engine](HYBRID.md#recovered-attributes) uses recovered pooled storage and 18 reviewed formulas. [Health and resource updates](HYBRID.md#health-and-resource-updates) now run on the recovered queue. A [synthetic duel](HYBRID.md#synthetic-duel) exercises physical damage, regeneration, damage reduction and two deaths. Use this duel as a regression test while expanding whole-file compilation. Keep the standalone tests as controls. Evaluate each additional subsystem with a compile check, a link check and an observed behavior before using it in a larger simulation.

## Next engineering priorities

1. **Compile complete server files.** The [135-file survey](HYBRID.md#compile-survey) produced x64 objects for 132 unchanged server sources with desktop headers and three more with temporary source ports. The [desktop link](HYBRID.md#desktop-link-and-inventory) runs nine complete server units with twelve Common and Sigma units. The fixture reads two game balance schemas through recovered descriptor methods and uses inherited actor tags for broadcasts. The [bulk link](HYBRID.md#bulk-link-inventory) compiles all 431 translation units across Server, Common, Sigma and BlizzardCore with the desktop overlay. The timing adapter brings the unresolved count to 867. The [full link](HYBRID.md#full-link-and-first-boot) has no unresolved symbols and boots the original server into a populated starting world when given 2.7.7 data. A [synthetic guest](HYBRID.md#synthetic-guest) joins through the original listener, moves, leaves and rejoins with its saved hero. Keep Nintendo support limited to services exercised by the headless runtime. Test each adapter separately.
2. **Read PC data locally.** The [CASC inventory](../tools/data_inventory.py) checks the active Windows build against the local configuration and counts data files. Next decode one scene and its navigation records. Verify the build and schema, reject mismatches and test with synthetic records. Keep installation data local.
3. **Build the PC message adapter.** The [private PC protobuf target](PC-COMPATIBILITY.md#private-pc-protobuf-generation) generates C++ from the installed desktop GameMessage descriptor graph. Next compile the private bindings against a matching runtime and translate PC records at the adapter boundary. Keep console protobuf types separate. Keep the grid world for launcher and regression tests. Develop continuous movement against navigation data in the server runtime.

4. **Battle.net login and lobby.** Track desktop sign-in, lobby readiness, server selection and game admission independently in the [compatibility plan](PC-COMPATIBILITY.md#battlenet-login-and-session-handoff). Define the information the local guest adapter needs for a handoff. Test readiness and failure paths with synthetic messages. Retail sign-in and joining remain untested.

## Delivery sequence

1. **Map dependencies (underway).** Trace the scheduler, world creation, pending joins, movement and visibility. Identify console services and client UI assumptions. Teardown and ground lookup are mapped. Player validation and collision are mapped. Next trace movement replication and corrections. Record source revisions and distinguish observed behavior from design choices.
2. **Independent simulation core (first pass complete).** The C++ [world](../src/world.hpp) runs a fixed scene with stable entity IDs and scheduled movement. The Windows Release build passed a 120-tick run with zero guests and one test marker. Tests cover repeatability, cancellation and stale IDs on reload. The launcher heartbeat remains separate.
3. **Data boundary (in progress).** The in-memory walk fixture checks scene bounds, wall coordinates and spawn occupancy. Provide world, scene, navigation and spawn records through a versioned interface. Use hand-authored fixtures first. Reject unknown formats and dangling references before publishing a world. Evaluate accessible desktop data separately, with provenance and version checks per build. Never silently substitute console layouts.
4. **One guest on loopback.** The [scripted peer](../src/guest.hpp) exercises guest admission, validated movement, disconnect and rejoin in process. A [synthetic TCP listener](LOOPBACK.md) now uses bounded, versioned frames on `127.0.0.1`; its test covers ticket handoff, join, movement, leave, dropped connection and rejoin. Next add a PC payload decoder and retail session path. Return a stable actor ID, scene, position and tick after world readiness. Accept a sequenced movement intent, validate it in the simulation and return a later authoritative position. Reject duplicate joins, premature or stale input, invalid movement, unsupported versions and incomplete frames. Report failing transitions without payloads.
5. **Gameplay and replication.** Add attributes, one monster, one power and a repeatable combat encounter. Compare state transitions against Decomp evidence. Add seeded loot and inventory, then quests and progression. Verify two guests receive the right initial state, changes and removals even when one leaves or falls behind.
6. **Persistence and launcher integration.** Use disposable profiles and versioned scratch saves. Test restart, backup, restore and interrupted writes before exposing save actions. Expose world health separately from process health. Keep production accounts, imported saves, public hosting and matchmaking outside this milestone.

## Client compatibility track

| Target | Evidence | Next decision |
|---|---|---|
| Synthetic peer | In-process and loopback guest admission, movement and rejoin passed; a single-use ticket spans connections. | Add PC framing and message payload tests. |
| [Windows retail](PC-COMPATIBILITY.md) | Manifest and executable agree on 2.8.0.99920. No verified local join. | Confirm launcher version and decode one local scene after the CASC metadata check. |
| macOS retail | Product target 2.8.0.99920. Installation unverified. | Check independently using the same criteria. |
| NSD3Recomp | Optional console-derived client. No D3Sanctuary join verified. | Evaluate a separate opt-in adapter if useful. |

Develop the adapter offline now. Record endpoint selection and session handoff separately for each tested build. Validate framing, identity, world data, movement and reconnect independently. A successful synthetic or Recomp test cannot establish retail compatibility.
