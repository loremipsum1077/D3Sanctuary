# Server dependency map

Static inspection of NSDiablo3Decomp at `15034faa724ae1c5cc39187f6e4d813f17c122de`, Switch 2.7.7.92380. Paths below start at `src/X/Server/`. The tree has 135 tracked C++ source files. This first pass follows selected calls in the normal update path and admission flow. It does not establish full link dependencies, runtime timing or desktop protocol equivalence.

The [hybrid compile survey](HYBRID.md) uses the newer dev revision ad7c5447. Line references below remain pinned to the earlier snapshot.

## From a scheduled update to output

| Source anchor | Observed dependency | D3Sanctuary design |
|---|---|---|
| SGameManager.cpp:639,693 and SGame.cpp:6267,6218 | Manager passes a scheduled count to SGameUpdateGame. It enters game context and calls sRunServerIdle, which delegates to sServerIdle. | Give each simulation its own state and pass ticks explicitly. Keep the process heartbeat separate. |
| SGame.cpp:3535,3758–3869 | The idle function has multiple branches with different receive and send behavior. | Start with a single running state. Test loading, paused and stopping behavior separately before claiming parity. |
| SGame.cpp:3869–3918 | Pending players and incoming messages precede actor garbage collection and SWorldCreateUpdate. | Queue bounded input. Keep guests pending while scene data loads. |
| SGame.cpp:3931–3949 and Timers.cpp:343 | Navigation locks surround timer processing and scheduled updates. | Hold a stable navigation view across the step. Test timers and movement due on the same tick. |
| SGame.cpp:1909,2364–2468,2221 | Updates use a tick bucket and dispatch by kind. Flagged actor and buff cleanup occurs before dispatch. | Schedule by due tick and stable sequence. Cancel invalidated targets. The switch cases alone do not establish execution order. |
| SGame.cpp:3963–3996 and Network/Server.cpp:1738–1825 | Script updates precede client updates. Activation, forced refresh, deleted entries and current/previous visibility sets affect output. | Derive per-guest snapshots and changes from authoritative state. Test a removed entity disappears exactly once. |
| SGame.cpp:4024–4050 and Network/Server.cpp:2424 | Flagged worlds and level areas are cleaned up before the outgoing send. Hidden-server mode gates that send. | Make outbound delivery explicit. Never retain pointers into a deleted world in queued output. |

## What blocks a first move

| Source anchor | Observed dependency | First independent substitute |
|---|---|---|
| Network/XServerSocket.cpp:428,1100 | Listener startup and accepting a connection are separate. Acceptance consults Console::Online in the client tree. | Scripted local peer with a session handle. No console discovery dependency. |
| Network/ServerMessageReceive.cpp:1065,1087,4821 and SGame.cpp:5765 | Console join messages enter outside-game processing and validation. | Validate session, version and admission state before spawning a guest. Keep protocol translation outside simulation. |
| SGame.cpp:1735,5837–5969 | A resolved hero reaches pending admission. Start-world lookup checks data availability, finds or creates a world and can defer the join. Connection, slot lookup, player setup and crafting state follow. | Use a disposable guest identity. Reject missing worlds, wait for loading and allocate one slot only once. Defer crafting. |
| SWorld.cpp:2254–2369 | World creation references loading-screen state, staged loading, world initialization, markers, dungeon generation and scene activation. | Drive loading from data readiness. Start with one fixed scene, one spawn and walkable bounds. Defer procedural generation. |
| SGame.cpp:2245 and Movement/SActorMovement.cpp:165–219,238–267 | Movement resolves actor common data (ACD) and owner, updates movement and applies dirty attributes. The send helper selects players who know the ACD. Initialization depends on server time and validation state. | Use stable handles, position and tick metadata. Test unknown actors, bounds, visibility and removal during scheduled movement. |
| Network/Server.cpp:1680,1738 and SGame.cpp:3982–3984 | Input processing and visibility refresh are distinct. The latter can run on an interval. | Track input sequence independently of simulation tick. Send a full snapshot on admission before deltas. |

## Gameplay dependencies to trace next

| Dispatch site | Downstream evidence | Open question |
|---|---|---|
| SGame.cpp:2249 | AI/ActorAI.cpp:1678 resolves actor and ACD, reschedules AI, advances animation, runs decisions and applies dirty attributes. | Which animation events affect combat timing without rendering? |
| SGame.cpp:2237,2289 | Powers/Powers.cpp:3736 handles power lookup and deletion. Scripted powers have a separate dispatch case. | Which effect and attribute paths turn one cast into damage? |
| SGame.cpp:2241,2265 | Quests/SQuests.cpp:670 and SPlayer.cpp:4041 are distinct scheduled updates. | Which quest and player state is required before a campaign spawn? |
| Loot/Loot.cpp:698,746,813,828,991 | Eligible-player processing calls per-looter drop logic with shared state. | Trace one defeat to item creation, ownership and inventory insertion. |

## Teardown, cancellation and navigation

| Source anchor | Observed dependency | Independent core decision |
|---|---|---|
| SGame.cpp:4024 and SWorld.cpp:588–657,431–467 | World cleanup checks timers and flags before dispatching deletion and disposal. | Use explicit stop for the single fixture. Automatic world expiry remains future work. |
| SWorld.cpp:1345–1362, Actors/Actors.cpp:1476–1488 and SScene.cpp:178–188 | World disposal deletes actors and paths before scenes. Both actor and scene cleanup select by world. World data and visibility removal follow. | Each World owns a scene and entity registry. Clear scheduled work, then positions, then the scene. |
| Movement/SActorMovement.cpp:288–291 and SGame.cpp:1829–1853,2449–2468 | Movement disposal removes its scheduled update. Dispatch takes the head of the current list before invoking the update. | Despawn cancels all moves for that entity. Keep equal-tick moves in insertion order and never reuse IDs on reload within a World. |
| Actors/Actors.cpp:3262–3280,2843–2866 | Spawn handling consults a navigation handle. Movement-related surface checks use scene identity, square index and static flags. | The fixture has one implicit scene. Integer coordinates inside its rectangle are walkable. |
| Movement/SActorMovement.cpp:1059–1064 | Ground snapping looks up a navigation node from the world position and queries height and normal. | Assume a flat floor. Bounds checks alone do not validate a path, movement speed or terrain. |

The [world tests](../tests/world.cpp) check cancellation, same-tick order, invalid cells and two full lifecycles. These are independent design tests. They do not compare against running console code.

## Player input and collision

These checks come from distinct paths in the same snapshot. A movement message does not necessarily reach every collision routine listed here.

| Source anchor | Observed dependency | Synthetic rule |
|---|---|---|
| Network/ServerMessageReceive.cpp:2191–2218 | Normal translation checks flags, resolves the sending player's actor and movement state, and invokes validation for remote players. | Resolve a live player handle. Ordinary entities cannot submit walking input. |
| Movement/SActorMovement.cpp:2784,2812–2864 | Validation considers the player, prediction horizon, base tick, finite coordinates, world and whether movement is permitted. | Accept only increasing positive sequences and unit cardinal integer deltas. Allow one successful step per player per tick starting at tick 1. |
| ../Common/Movement/ActorMovement.cpp:1879–1927 | The vector collision overload uses position, radius, collision settings and a swept circle query. | Restrict the player to one adjacent cell. Reject diagonal and long steps before coordinate arithmetic. |
| ../Common/WorldCommonCollision.cpp:147–197,230 | The sweep can test navigation geometry and use broad and narrow collision checks for actor common data. It also references a navigation cell. | Check bounds, static walls and live occupancy in that order. Reject the move without changing position. |

The [walk fixture](MANAGEMENT.md) uses point occupancy on a flat grid. Continuous sweeps, actor radii, slopes and client prediction remain outside the fixture. The existing scheduled marker API places non-player entities at a destination and checks occupancy on execution. Player handles cannot use it.

## Hybrid actor lifecycle at ad7c5447

These anchors refer to the newer hybrid checkout. The [host implementation](../experiments/headless/actor_host.cpp) supplies a narrow lifecycle around the recovered functions.

| Phase | Evidence | Consequence |
|---|---|---|
| Allocate | Actors/Actors.cpp:3086,3155–3159 and ../Common/ActorCommonData.cpp:508–539 | Allocate the actor and common data separately and bind the owner. The full creation path also touches performance tracking and client updates. |
| Resolve | Actors/Actors.cpp:4890–4904 and ../Common/ActorCommonData.h:730–756 | Checked lookups validate the generation. Direct access assumes the caller already owns a live handle. |
| Schedule | SGame.cpp:1814–1857,1909–1963,2072–2076 and Actors/Actors.cpp:3780–3821,7210–7248 | The earliest outstanding update wins. Balance attribute work over 20 buckets. Zero delay after the tick closes is deferred. |
| Drain | SGame.cpp:2364–2509 and Actors/Actors.cpp:4007–4109 | Process flagged deletions before draining and after each update. Full attribute processing reaches regeneration, powers and damage over time. The host dispatches selected regeneration handlers for synthetic actors. |
| Resolve attributes | ../Common/Attributes/FastAttribute.cpp:40–56,476–509,1183–1205 | Key operations can run alone. Dirty recalculation needs pooled maps, dependencies, cached entries and attribute definitions. |
| Retire | Actors/Actors.cpp:1387–1468,6234–6251 and ../Common/ActorCommonData.cpp:1102–1197 | Removal includes bucket accounting, timed effects, AI, movement, visibility, attribute groups and inventory. Timed effect disposal alone does not establish cancellation of arbitrary actor timers. The host cancels its own timers and queued update before releasing the ACD and actor. |

## Common and Sigma attribute dependencies at ad7c5447

The [hybrid probe](HYBRID.md#recovered-attributes) now follows this path on a scheduled attribute update. Paths in this table start at src/X.

| Stage | Source anchors | Integration boundary |
|---|---|---|
| Bind storage | Common/Attributes/FastAttribute.cpp:370–405,1183–1250 and Sigma/DataStructures/ChainedDataArrayTemplated.h | Create the application dependency lists before game pools. Dispose actor groups before game pools and then dispose application state. Sigma/Math/MathGeneral.cpp supplies the block-size calculation. |
| Compile dependencies | Common/Attributes/FastAttribute.cpp:354–368,923–1017 and Common/BBE.cpp:760–1532 | Compile reviewed expressions from FastAttributeDefs.inc and discover dependencies through the original callback. A host adapter resolves names, aggregate references, shared values and resource parameters. |
| Apply updates | Common/Attributes/FastAttribute.cpp:476–509,596–688,765–811 | The engine propagates dirty keys, calculates totals and records changes. Reading the cache preserves the last published tick until dispatch. |
| Resolve a formula | Common/BBE.cpp:385–672 and Common/Attributes/FastAttribute.cpp:1143–1180 | Evaluate local arithmetic and follow references to other totals. The host exposes Min, Max, Pin and FLOOR from Common/Definitions/GameBalanceDefinition.cpp. |
| Merge modifiers | Common/Attributes/FastAttribute.cpp:551–563,869–879,1123–1138 | A child group contributes values according to each definition's aggregation operator. Removing the child invalidates the affected parent keys. |
| Refresh actor state | Common/ActorAttributes.cpp:31–168,403–410 | Bind the group and refresh cached health and alive state before deciding whether to regenerate. |
| Restore health | Server/Powers/PowerAPI.cpp:636–664 and Common/ActorCommonData.cpp:3082–3243,7803–7823 | Positive rates reach Heal and SetHitPoints. Negative rates use the immediate damage list with the damage-over-time delivery flag. |
| Update pools | Server/Actors/Actors.cpp:3837–3899 and Common/ActorCommonData.cpp:5641–5667,5711–5817 | Resolve each active resource, clamp to effective capacity and apply regeneration through the actor setter. The host supplies elapsed ticks and combat state. |
| Build damage | Common/Powers/PowersStruct.h:71–79, Server/Powers/Powers.cpp:4434–4440 and PowerHelper.cpp:488–559 under Server/Powers | Bind a per-session Sigma pool. Select the no-power initialization branch and append a single health delta. |
| Check and reduce | Server/ActorIsAffected.cpp:29–45 and Server/Powers/PowerAPI.cpp:2292–2349 | Synthetic non-gizmos use the original target gates. Physical hits use channel zero and the recovered 30-tick recharge. |
| Apply and refresh | Server/Powers/PowerAPI.cpp:232–303,314–595 and Common/ActorAttributes.cpp:31–55 | Select immediate application, game-over and eligibility checks, fake-damage filtering and list traversal. Refresh cached life state after SetHitPoints. The host handles removal separately. |

## Next trace and verification

Trace how accepted movement updates the player's visible state and how a rejected move is corrected. Track visibility removal separately from local entity disposal.

To check the snapshot from a separate Decomp checkout, run the following read-only commands. Use symbol names to relocate anchors when the source revision changes.

```sh
git rev-parse HEAD
git ls-files 'src/X/Server/*.cpp'
git grep -n -E 'SGameUpdateGame\(|sServerIdle\(|sServerProcessUpdate\(|SWorldCreateUpdate\(|SGameJoinPendingPlayer\(' -- src/X/Server/SGame.cpp src/X/Server/SGameManager.cpp src/X/Server/SWorld.cpp
```

Distinguish declarations from executable calls. Record only relative references and behavior here. Keep source, generated tables and game data in their original locations.

## Desktop placement path

At `ad7c5447`, the [offline executable](HYBRID.md#desktop-link-and-inventory) exercises these dependencies with hand-authored records.

| Consumer | Recovered path | Host boundary |
|---|---|---|
| World queries | GlobalSNOGet, world iteration and server world lookup | A resident SNO array and one world without physics |
| NoSpawnTree | Scene and marker read locks, circle transforms, pool allocation and rectangle queries | Binary fixture cache, one scene iterator and exact point test |
| Actor placement | Actor and ACD arrays, ActorLocationInit, LocationSetBounds, GetPlace and distance queries | Bounds checks and scene ID assignment |
| AIBroadcast | Activation, recipient filtering and scheduling | Binary fixture tag values and recording merge callback |
| GameTimersUpdate | Actor lookup, owner count and callback dispatch | Session clock and callback assertions |

### Definition and collision dependencies

- `Common/Definitions/Definitions.cpp` dispatches binary reads through type descriptors and a merged offset map. The fixture supplies a private format for four groups. The recovered `sLoadSerializedTracked` in `Common/D3TypeDescriptor/D3DescribedType.cpp` calls `SNOFileLoadSerializedTracked` in `Common/SNO/SNOFiles.cpp` for separate array storage. The host reads bounded ranges from memory. The game balance fixture exercises complex fields and variable arrays. File discovery and archive access remain open.
- `Common/ActorCommonData.cpp` calculates monster bounds from a locked actor definition. Item topology still requires inherited tag data. The host supplies initial transforms and explicitly updates the sphere after movement.
- `Common/Actors/ActorCollision.cpp` owns per-world normal, fast-mover and item collections. `Sigma/DataStructures/XSphereArray.cpp` refreshes a dense array after changes and scans it for sphere candidates. `Sigma/Math/Intersect.cpp` performs the precise cylinder checks. The harness populates the normal collection and tests the other masks with empty collections.

### Inherited tags and game balance

| Consumer | Recovered code | Desktop boundary |
|---|---|---|
| AI broadcasts | Server actor wrappers, complete `Common/ActorCommon.cpp`, TagMap lookups and tag metadata | Pooled maps for two actor tags and one marker override. Named defaults, formula evaluation and global tag deduplication remain open. |
| Difficulty | Game.cpp level lookup, damage and reward scalars, ActorCommon.cpp health scalar | A two-row synthetic table reached through GlobalSNO. Fast reads pin the record for the session. |
| Salvage | Game balance ID map lookup, row address calculation and Salvage.cpp treasure class selection | The index covers two synthetic items. Missing IDs return null. The fixture supplies quality and skips affixes and crafting. Inventory eligibility and socket rules remain open. |

The [binary descriptor adapter](../experiments/headless/binary_tables.hpp) supplies a small interface for the recovered binary read methods. The source selector pulls table metadata from GameBalanceDefinition.cpp and the desktop overlay gives the merged-offset map pointer-width values on Windows. Both tested tables contain flat rows. Nested allocation, merged offsets and arbitrary game definitions are unverified.
