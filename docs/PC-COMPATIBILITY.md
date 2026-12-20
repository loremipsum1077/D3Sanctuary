# Phase 1 — Retail PC compatibility

**Decision**  Target Windows retail **2.8.0.99920** for the first local adapter. Use a personal installation and separate scratch data. Track actual connectivity separately. Track endpoint selection and session admission separately. A region selector alone establishes neither.

## Live desktop targets

Track the latest production releases of Windows and macOS separately. Exclude PTR and console releases. On 2026-12-18 the [Blizzard d3 manifest](https://us.version.battle.net/v2/products/d3/versions) at sequence 2938946 listed **2.8.0.99920** for US, EU, KR and TW. [BlizzTrack](https://www.blizztrack.com/view/d3) corroborated the product build. The feed distinguishes regions but has no OS column. Treat this as a shared target pending independent launcher checks on each platform.

| Platform | Product target | Installed version | Local join |
|---|---|---|---|
| Windows | 2.8.0.99920 | 2.8.0.99920 (manifest and executable, launcher pending) | Untested |
| macOS | 2.8.0.99920 | Unverified | Untested |

Refresh before testing. Compare the intended region with the local report and launcher. If a rollout splits regions or platforms, keep separate results for each version. Check message layouts and world data independently for each desktop release. The Decomp baseline is console 2.7.7.

```sh
curl -fsS https://us.version.battle.net/v2/products/d3/versions | python3 tools/retail_version.py
```

## Evidence

| Step | Published evidence | What remains unknown |
|---|---|---|
| Startup | [Battle.net product requirements](https://kr.shop.battle.net/en-us/product/diablo-iii-eternal-collection) list internet access, a Battle.net account and the desktop app. | How this build selects its game endpoint and starts a session. |
| Endpoint | [Global Play in patch 1.0.4](https://news.blizzard.com/en-us/article/7029347/patch-1-0-4-now-live) describes regional login and patch parity. | Whether a player can specify a local host and port. |
| Discovery | [Patch 1.0.8](https://news.blizzard.com/en-gb/article/10039209/patch-1-0-8-now-live) describes public game search and matchmaking tags. | Whether a private server can participate in a supported discovery or direct join flow. |
| Handoff | [Blizzard developer overview](https://news.blizzard.com/en-us/article/15318054/attention-web-developers) describes website sign-in and game data APIs. | No game-session creation or server handoff interface was identified in that overview. |

The patch notes are historical evidence. They do not establish the current retail protocol.

## Local Windows check and comparison

On 2026-12-18 the active installation manifest and the 64-bit executable's file version both indicated 2.8.0.99920. The launcher display remains unchecked. No client was launched, no connection was attempted and no settings were changed.

[Blizzless](https://github.com/blizzless/blizzless-diiis) documents **2.7.4.84161** and uses the [AGPL-3.0 license](https://github.com/blizzless/blizzless-diiis/blob/master/LICENSE). Use it for architectural reference only. Keep its implementation and artifacts out of D3Sanctuary. Verify all protocol assumptions separately for 2.8.0.99920. Keep local certificates and client patches outside the repository.

## Reproduce the build check

From the repository root, point the checker at a single game installation directory. Keep its path out of tracked files.

```sh
python3 tools/client_build.py "$D3_INSTALL"
python3 -m unittest discover -s tools
```

The checker looks for a Windows game executable or macOS game bundle marker, then reads the local .build.info manifest. It returns a candidate only when the active rows agree on a four-part version. It never runs the game or contacts a service. Missing markers, unsupported metadata and ambiguous versions return exit code 1. Confirm the candidate against the launcher before recording it. A stale manifest can describe a different build.

## Windows data inventory

Run `python3 tools/data_inventory.py "$D3_INSTALL"` against the same installation. On 2026-12-19 the active manifest and local CASC configuration agreed on Windows 2.8.0.99920. The reader found 16 nonempty index files and 16 nonempty data archives. It checks product, build name and the shape of root and encoding references. It emits counts and status without recording paths or identifiers. The comparison below goes further.

## PC definitions

Compared on 2026-12-19: a Windows 2.8.0.99920 installation and the console 2.7.7 data. The [reader](../tools/casc_storage.py) opens the local storage without changing it. It supports plain and zlib blocks, holds no keys and reports encrypted blocks.

**Format.** All 36,994 compared PC files carry the PC version number that the recovered 2.7.7 source gives for their kind. The PC storage also includes a table of structure sizes and field offsets. Most structures match the console layout. Where they differ, PC usually stores a readable name and console stores its hash.

**Missing on PC.** The client ships without the parts that only a server reads.

| Data | PC client | Full count |
|---|---|---|
| AI behaviors, AI states | 0 | 786, 1,144 |
| Scripts | 0 | 1,055 |
| Treasure classes | 0 | 1,295 |
| Conductors, timed events | 0 | 633, 72 |
| Conversation lists, flag sets, dungeon finder | 0 | 385, 3, 5 |
| Game balance tables | 43 | 52 |

The PC files also omit the server block of all 659 worlds, all 665 level areas and the globals. Each file still records the size of that block. The world block holds the rules for building a world, so **a PC installation alone cannot create the starting world**. The console copy has all of these blocks in the files that exist on both.

**Shared definitions.** Field by field, without counting float rounding:

| Kind | PC files | Absent on console | No difference found | Different |
|---|---|---|---|---|
| Marker sets | 19,534 | 376 | 19,158 | 0 |
| Scenes | 3,911 | 77 | 3,652 | 182 |
| Monsters | 3,217 | 19 | 3,133 | 65 |
| Powers | 3,237 | 18 | 3,134 | 85 |
| Quests | 1,146 | 1 | 1,145 | 0 |
| Conditions | 835 | 0 | 835 | 0 |
| Level areas | 665 | 15 | 650 | 0 |
| Worlds | 659 | 35 | 616 | 8 |
| Game balance | 43 | 1 | 30 | 12 |
| 12 other kinds | 3,747 | 11 | 3,735 | 1 |

The PC files leave out the compiled script of 2,597 powers. PC also writes about 15,800 tags that the console files of powers lack. Nearly all hold the one value that PC always writes for that tag, which looks like the default. The table ignores such tags. The balance differences are in recipes, affixes, items and the handicap table. The navigation squares of all 3,834 shared scenes that have any are the same once unpacked, flags included. One scene differs in height. Some power text and the later fields of each item were not compared. Textures, sounds and other client kinds were left out.

To repeat this, write everything below `build`. The server writes the recovered layouts and the console definitions.

```powershell
python tools/compare_definitions.py list build/pc-compare --install $env:D3_INSTALL
$env:D3_WRITE_LAYOUTS = "$PWD/build/pc-compare/layouts.tsv"
$env:D3_EXPORT_LIST = "$PWD/build/pc-compare/list.txt"
$env:D3_EXPORT_FOLDER = "$PWD/build/pc-compare/console"
Push-Location build/desktop/full
./d3_full_server.exe $env:D3_GAME_DATA
Pop-Location
python tools/compare_definitions.py report build/pc-compare
```

## Console data with PC values

The server keeps the player's own console data as its base and can load PC 2.8.0 values on top of it. The [merge tool](../tools/merge_definitions.py) starts from the folder above and writes complete console files to `merged`. A host needs both games. Never commit these files or the log.

```powershell
python tools/merge_definitions.py build/pc-compare
Remove-Item Env:D3_WRITE_LAYOUTS, Env:D3_EXPORT_LIST, Env:D3_EXPORT_FOLDER
$env:D3_REPLACE = "$PWD/build/pc-compare/merged"
```

Start the server as before. A compile-time change to the definition lookup makes the original loader read these files first. Without `D3_REPLACE` the server reads console data only. `decisions.tsv` records the decision for every file, and for every balance row that stayed.

| Kind | Files with PC values | Values | Console version kept although PC differs |
|---|---|---|---|
| Game balance | 12 | 2,391 | 0 |
| Globals | 1 | 10 | 0 |
| Monsters | 16 | 32 | 49: loot table that the PC client does not ship and the console lacks |
| Powers | 12 | 13 | 73: the PC file lacks the compiled script |
| Scenes | 174 | 333 | 8: marker set or collision mesh that the console lacks |
| Worlds | 8 | 8 | 0 |
| Marker sets | 127 added | whole files | 249 others that only PC has: not needed, or they place missing actors |

- A file, or one named balance row, changes completely or not at all. Rows match by name, not by position.
- The difficulty table starts one row later on PC. Copying it by position would give each level the values of the level below it, and monsters on Normal no health. The tool proves the shift with the highest levels. Normal keeps its console values because PC leaves that row empty.
- A marker set that only PC has is converted if a shared scene or world needs it. The converter gave the console's own content for 19,089 of the 19,158 shared sets. The other 69 differ only in the bounds. The loader registers such files as new definitions.
- The model of a scene may be missing, as no server source reads it. The same goes for the sounds, lights and particles that a marker set places.
- All other files that only PC has are left out. World and level area files among them lack the server's part.
- Seven tags on powers exist only on PC and hold a rare value. They are logged and not merged.
- Actors, animations, models and other kinds outside the table above were not compared.

Checked on 2026-12-19: the original loader returned the 46 files of the first merge and all 36,395 other exported files unchanged. The 350 files of the current merge were not exported again. The running server reports monster health of 1, 2, 3.2 and 5.12 for the first four levels, where console data gives 1, 1.5, 2.5 and 4. The starting world and the guest run passed on this data. This does not show that combat, crafting or loot behave as on PC.

## Private PC protobuf generation

Use the [PC generator](../tools/pc_protobuf.py) with the player's own Windows 2.8.0.99920 installation. Set `D3_INSTALL` locally to its root. The optional CMake target reads that variable at build time. Keep installation paths out of the CMake cache and logs.

```powershell
python -m venv build/pc-tools
./build/pc-tools/Scripts/python.exe -m pip install -r tools/pc-requirements.txt
cmake -S . -B build-pc-schema -DD3_PC_PROTO=ON "-DPython3_EXECUTABLE=$((Resolve-Path build/pc-tools/Scripts/python.exe).Path)"
cmake --build build-pc-schema --target pc_protobuf --config Release
./build/pc-tools/Scripts/python.exe -m unittest discover -s tools
```

The manifest must match the target. The tool reads the installed x64 executable as data. It selects the D3 GameMessage import graph, validates the descriptors in a private pool and generates C++ with protoc. On the local build, 18 files yielded 36 generated headers and sources under ignored `build/pc-protobuf/2.8.0.99920/`. The temporary descriptor set is discarded. Never publish bindings or the source executable.

Synthetic Hero and Account saved definitions passed serialization round trips using the PC descriptors. In both, the version field is 1. Preserve each embedded field number. Do not assume a universal field offset from observations of other save formats. A synthetic descriptor test also exercises a version field numbered 103. The PC adapter must use these PC types in isolation from the recovered console classes. The generated C++ has not been compiled into the simulation. Descriptor generation does not verify the game message envelope or a live join.

## Provisional game message comparison

The supplied 2026-12-19 static comparison pairs Windows 2.8.0.99920 with Switch 2.7.7 at NSDiablo3Decomp `ad7c5447`. The Windows client was read as a file and never launched. The comparison used order, descriptor names, structure sizes and field lists because Windows lacked the console message labels. No executable bytes, dumps or generated tables accompany these notes. Windows results have not been independently reproduced. There is no earlier PC build in the comparison to separate platform changes from version changes.

### Corrected lookup counts

Run `python3 tools/message_counts.py ../NSDiablo3Decomp` to compare the enum in `Common/Networking/GameMessage.h` against `GetGameMessageTypeAndSize` in `ByteswapMessage.cpp`. The local check found **594** distinct Switch cases through 595, with only 15 absent. The supplied report counted 591 and classified three IDs as PC-only. All three have Switch cases with namespace-qualified descriptors, at lines 909 and 1026–1027. They are 39 (combat log entry), 387 (request promotion to public) and 388 (promotion to public). Lookup presence alone does not prove runtime delivery.

Windows reportedly has 557 entries through 560. If the supplied ranges hold, all 557 are shared, 431 retain their ID and 126 move. This revises the original estimates of 554 shared and 428 unchanged. Do not extrapolate the mapping to other builds.

| Switch IDs | Provisional Windows IDs |
|---|---|
| 1–434 | Same for shared entries. Exclude 15, 249 and 250. |
| 436–505 | 435–504 |
| 534–582 | 505–553 |
| 589–595 | 554–560 |

The 37 reported Switch-only IDs comprise camera controls 249 and 250, camera defaults 435, difficulty, mail, gifts and related features 506–533, and Amiibo 583–588. Windows reportedly leaves the two control IDs unused.

### Reading the formats from an installed client

`python tools/pc_messages.py "<install>/x64/Diablo III64.exe" build/messages.tsv` reads the message numbers, types and fields from the program file. It never starts the program. `D3_WRITE_MESSAGES` makes the recovered server write its own types in the same form. Both outputs are generated. Keep them below `build`.

A comparison of both outputs confirmed the ranges and the layout differences in this section. The protocol hash from the tool equals the result of the program's own hash code, interpreted from the file. Three attributes also use wider ranges on PC: `Pet_Owner`, `Pet_Creator` and `Heavens_Fury_Attacker`.

### Layout observations

The original comparison estimated that about 210 of 240 shared descriptor types matched apart from the header. Recheck that estimate with qualified names included. Sizes below describe structures in memory. Encoded lengths remain untested.

| Area | Reported Windows difference from Switch |
|---|---|
| Header | Omits `nControllerIndex`. |
| Player indices | Upper bound 7 instead of 3 in 20 types. Three bits instead of two is an inference. |
| NewPlayerMessage | 18,504 versus 18,672 bytes. Omits the last seven fields from gamer tag through Amiibo timers, and boss kill flags. |
| HirelingInfoUpdateMessage | 24 versus 104 bytes. Omits skills, items and player index. |
| RiftJoinMessage | 20 versus 24 bytes. Omits `nPlayerKeyTiers`. |
| Armory loadouts | Omits original item IDs and soul shard ID. |
| TradeMessage | Five item slots versus four. |
| UIElementMessage | Maximum value 17 versus 0. |

The size of `RareItemNameMessage` and one colour field in `DebugDrawPrimMessage` were not compared. Switch `Common/Networking/Network.cpp` uses `CreateFieldHash` on message descriptors for a protocol fingerprint. Layout differences may affect compatibility. See [the client run](#playing-with-the-pc-client) for the confirmed Windows fingerprint.

## Playing with the PC client

On 2026-12-20 the guarded Windows 2.8.0.99920 client entered a game run by the Switch 2.7.7 server code and data. A level 1 hero loaded on the Act I road, walked to the New Tristram gate and gained experience while the guards fought there. Conversation lines played. The server stayed up after the client left.

1. Build the [full server](HYBRID.md#full-link-and-first-boot).
2. Write both message tables below `build`: run the server once with `D3_WRITE_MESSAGES`, and run `tools/pc_messages.py`.
3. Start the server with `D3_SERVE_PORT=6666` and `D3_HERO_STORE` set to the file that the login server has in `BGS_HERO_STORE`.
4. Run `python tools/pc_gateway.py build/console-messages.tsv build/messages.tsv <Decomp>/src/X/Common/Attributes/FastAttributeDefs.inc --install "$D3_INSTALL"`.
5. Start the [login services](../bgs/README.md) and the guarded client, pick the hero and press Start Game.

Facts that the run confirmed:

- The game connection is plain TCP. Each packet is a four-byte length and the recovered bit packing.
- The client sends its protocol hash when it joins. The table tool computes the same value now that it applies enum limits as the client does at startup.
- The PC client ends the game with "The game assets between the client and the server don't match" for **any message it does not handle**. The text does not prove a data mismatch. The gateway drops the messages that only consoles use.
- The Switch data places a few objects that the PC game does not have, for example outside the New Tristram gate. The client draws them as pink "BAD DATA" shapes. With `--install`, the gateway leaves them out.

Progress is saved beside the hero store: `hero-<number>.bin` for each hero, `account.bin` for normal heroes and `account-hardcore.bin` for hardcore heroes. The server saves once a minute and when the client leaves. The previous save stays in a `.old` file. On the same day the hero finished the New Tristram gate fight with its own attacks and reached level 2. After all services and the client restarted, it resumed in town with its level, new skill and quest step.

Checked on 2026-12-20 with the Switch data and the PC client:

- The hero entered the Slaughtered Calf Inn, followed the first quest through Leah and Captain Rumford, and killed the first Wretched Mother.
- A vendor sold back a weapon at the price it paid, and the healer restored health.
- Gold and a magic item dropped on the Old Tristram Road. The hero picked both up and equipped the item. Both were still there after the game server, the login server and the client restarted.

For a hidden test window, note that the client ignores targets unless the real mouse pointer is over the window. Posted clicks then only walk.

Known gaps:

- Crafting, the stash, areas past the Old Tristram Road and more than one player have not been tested.
- The server sends the console tip about evading. The PC client shows it with an empty button name.
- Embedded hero, quest and crafting data is passed on unchanged. Its fields have not been compared.

## Battle.net login and session handoff

Track desktop sign-in, lobby readiness, game endpoint selection and world admission as separate milestones. Define the local adapter boundary with synthetic guest identities. The in-process admission tests exercise only the last step. The desktop login and lobby are unimplemented. No retail client has been redirected or launched for this work.

## Offline adapter work

| Area | First check | Evidence still needed |
|---|---|---|
| Installation | Identify a single active build with the local checker. | Confirm the launcher version and decode one versioned scene from local storage. |
| Session and lobby | The in-process guest test checks readiness, admission, stale movement, disconnect and rejoin. | Verify loopback transport separately from retail session handoff. |
| Game messages | Keep a platform and build identifier with each message definition. Test world entry, movement and correction with synthetic fixtures. | Reproduce the provisional Windows comparison and validate field encodings separately. |

Report installation detection, data loading, offline adapter tests and retail joins as separate results. Keep the CLI retail capability disabled until a real join has been verified.

## Retail test record

For each build, record the launcher version, how the game endpoint was selected, which component admitted the guest and the last successful step. Distinguish session acceptance, world load and acknowledged movement. Keep identifiers, payloads and logs private. The current Windows retail result is **untested**. Track synthetic guest results independently in the [plan](PLAN.md).
