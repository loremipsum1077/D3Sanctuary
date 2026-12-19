# From a running world to a PC player

Target the latest live Windows and macOS clients. Verify each installed build and treat endpoint selection, session requirements and wire format as unknown. Switch 2.7.7 identifies the simulation baseline only. A successful NSD3Recomp LAN join would establish a useful control but would leave retail PC compatibility unproven.

## First two experiments

Run these independently before investing in a lobby or account service.

1. **Establish a supported PC connection path.** Record the PC build number and platform, then check documented client configuration and permitted development interfaces for endpoint selection, service discovery, sign-in prerequisites and game-session handoff. Record the evidence for each step in a build matrix. Require a supported way for the client to initiate a local session without live credentials or changes to trust checks. If unavailable, mark that build blocked and continue with a synthetic peer. Keep an opt-in NSD3Recomp client as a separate test target. Neither counts as retail success.
2. **Reproduce the empty world.** Follow NSD3Recomp's `docs/DEDICATED-PROBE.md` in a separate build using its private PS4-only setup and fresh scratch saves. Run `tools/run_dedicated_probe.py` against that build on macOS. Require world creation, 120 ticks, zero players, no new hero and clean exit. Keep this network-denied test intact. The sibling project reports a pass. Repeat locally before changing the runtime.

Initial compatibility record, to be updated from verified evidence only

| Target | Build | Endpoint and session | World | First movement |
|---|---|---|---|---|
| [Retail PC](PC-COMPATIBILITY.md) | Windows and macOS, live 2.8.0.99920 target | No supported local handoff identified | Untested | Untested |
| Synthetic peer | Contract v1 proposed | Loopback planned | Untested | Untested |
| Dedicated probe | Console 2.7.7 | Offline | Reported pass, empty | Out of scope |

## Where to reuse the decomp

Source baseline from NSDiablo3Decomp at `ad7c54475e1869923cc2d5707ac18ed56da30315`. Paths below are relative to `src/X/`. Runtime reference from NSD3Recomp at `18c0bbbf56a77976800613287b01e122eb0feb91`.

| Source | What it establishes | Design consequence |
|---|---|---|
| Server/SGameManager.cpp and Server/SGame.cpp | The manager schedules SGameUpdateGame. The update reads network input. A hidden-server check skips ServerSendOutgoingMessages. | Keep the engine's simulation clock. Give a separate dedicated role explicit receive and send behavior. |
| Server/Network/SNetwork.cpp and XServerSocket.cpp | XServerStartListener sets a flag. The accept path calls Console::Online::GameGetServerPendingConnection. | Supply a connection adapter. Flipping the flag alone opens no PC endpoint. |
| Client/Console/ConsoleGameConnection.cpp | Party and connection queues depend on console machinery. | Keep console party management outside the PC interface. |
| Common/Networking/Network.cpp and GameMessage.cpp | NetworkParseGameDataBlock and DecodeMessage handle the console format. | Compare framing, message IDs, field widths and ordering per build before reusing a codec. |
| Server/Network/ServerMessageReceive.cpp and Server.cpp | CMSG_JOIN_CONSOLE_GAME uses controller-specific identity. Join validation precedes gameplay. | Map a local session to one resolved guest and retain engine validation. Never infer PC identity from controller slots. |
| Server/Network/KnownList.cpp, KnownMessage.cpp and ServerMessageSend.cpp | Existing visibility and outbound state machinery provides the replication starting point. | Check initial state and incremental updates separately for each guest. |

## Proposed process boundary

Run a D3Sanctuary gateway and one NSD3Recomp worker per world on the same machine. Keep runtime integration in the sibling project. Build the worker against NSDiablo3Decomp locally. Keep the gateway, launcher, contract tests and build-specific PC adapters here. This lets a synthetic peer exercise the same path as a future PC adapter without requiring a retail client for every test.

Use a private local pipe with a versioned, length-delimited contract. Start with world ready, join, join result, input, snapshot, delta, leave and shutdown. Carry opaque local session IDs, input sequence numbers and authoritative ticks. The gateway owns client framing and connection lifetime. The worker owns player slots, validation, simulation and state. Queue input on the simulation thread and deliver output after each tick. Bound queue sizes and disconnect slow peers without blocking the world. If the worker exits, close its sessions and discard stale handles.

## Delivery sequence and acceptance tests

1. **Contract harness.** Implement a fake worker and scripted peer. Test a successful lifecycle, unsupported version, duplicate join, input before admission, incomplete frames and worker exit. Run in CI without game files. The harness must report which transition failed without logging payloads.
2. **Dedicated worker.** Add a separate opt-in runtime role alongside the probe. Start one configured campaign world without UI, controller, host hero or public listener. Report ready only after world load. Run past 120 ticks and stop on request. Repeat the original probe and normal LAN smoke test to detect regressions.
3. **One real simulated player.** Admit a disposable guest through the worker. Require one occupied slot, a stable actor ID, world and scene state, and an initial player snapshot. Send one movement intent. Verify the engine advances position and returns a later tick. Reject invalid movement through existing validation. Leave, release the slot and rejoin with a fresh session.
4. **PC adapter, conditional on the first experiment.** For the selected build, document supported session setup and a field-by-field mapping for join, world load, actor creation, movement, heartbeat and leave. Mark unknown fields explicitly. Test translation with synthetic examples. Then have the actual PC client enter the loopback world, display the hero, move and reconnect. Confirm the worker observes the same actor and position. Record the build and last successful transition. A socket connection alone does not pass.
5. **Two guests and persistence.** Prove both guests see each other move, one can leave without interrupting the other, and no host slot appears. Only then introduce isolated, versioned local saves with restart tests. Keep production accounts, imported saves, public hosting, matchmaking and seasonal services outside this milestone.

First deliverables are the PC build evidence, an independently reproduced probe result and the synthetic contract tests. Report these separately so a working simulation never masks a blocked client path.
