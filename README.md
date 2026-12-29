> [!CAUTION]
> Diablo is a registered trademark and Diablo III is the intellectual property of Blizzard Entertainment. D3Sanctuary and its associated repositories are NOT affiliated with or endorsed by Blizzard Entertainment, Nintendo or Sony Interactive Entertainment, and we claim no rights to the game.
>
> **You must own every version of Diablo III that this project works with:** the Windows PC game from Battle.net, and the Nintendo Switch and PlayStation 4 releases whose data it reads. All game data comes from your own copies and is never distributed as part of D3Sanctuary.
> If you enjoy using this server, we highly recommend **buying the game on each platform you play it on**, so that the people who made it still receive the revenue they deserve.

> [!IMPORTANT]
> D3Sanctuary does not in any case sponsor nor support public servers. If you use this project to run a public server and not for testing and learning, it is your own personal choice.
>
> This project is for fun and education only. It is intended for **local gameplay** with no internet, on your own computer, much like playing the game offline on a console. It never connects to Battle.net or any other live service.

# D3Sanctuary

D3Sanctuary is a local Diablo III game server for the Windows retail PC client (2.8.0.99920). It runs the game logic recovered from the Nintendo Switch 2.7.7 release ([NSDiablo3Decomp](https://github.com/loremipsum1077/NSDiablo3Decomp)) with the data from your own console copy, and lets the PC client log in, create heroes and play on loopback, like the console's offline mode.

## How to play?

**Use [D3TownPortal](https://github.com/loremipsum1077/D3TownPortal#quick-start).** It is one Windows program. You choose the folders of your two games and press **Play**; it installs this server, builds the game server on your computer and starts everything together. You need:

- your own Windows PC installation of Diablo III 2.8.0.99920 from Battle.net, and
- your own Nintendo Switch 2.7.7 copy, [unpacked](https://github.com/loremipsum1077/D3TownPortal#unpack-your-switch-game), for the game logic and data.

TownPortal gets the compiler and everything else by itself.

A friend who only joins your game needs the PC game and TownPortal, and builds nothing.

At the game's login page, type any made-up name and password. This server checks them on your computer only. Never type your real Battle.net password.

### Without TownPortal

Install Visual Studio 2022 with the C++, Clang and CMake tools, and Python 3.10 or newer. Instead of Visual Studio you can unpack [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261117 and pass its folder to `tools/Build-GameServer.ps1` with `-Llvm`. Unpack a [release package](docs/RELEASES.md) beside your [NSDiablo3Decomp](https://github.com/loremipsum1077/NSDiablo3Decomp) checkout and run `Build-GameServer.cmd`. Then `d3sanctuary play` starts the servers and the guarded client and stops them when the client closes ([play](docs/PLAY.md)).

## What works

The server is early, but the start of the campaign is playable with the PC client. Checked so far:

- **Characters:** local login, hero creation, the hero list, and saved level, skills, quest steps, gold and items between games and restarts.
- **World:** the Act I road, New Tristram and the Slaughtered Calf Inn, with conversations and quest steps through Leah and Captain Rumford.
- **Combat and loot:** fighting with the hero's own skills, experience and levelling, monster kills, gold and magic item drops, picking up and equipping items.
- **NPCs:** buying and selling with vendors, and the healer.

Not tested yet: crafting at the Blacksmith, areas past the Old Tristram Road, and more than one player. The [status](docs/status/README.md) lists what works in each area, and known gaps are in [PC compatibility](docs/PC-COMPATIBILITY.md#playing-with-the-pc-client).

Accounts and heroes are saved in SQLite databases in the server's data folder, built from SQL kept in this repository, with consistent backups. See [databases](docs/DATABASES.md).

Only the Windows client 2.8.0.99920 with the Switch 2.7.7 data is supported.

## Development

The default build is an independent C++ server with a deterministic simulation that needs no game installation. Build and install it with the [management steps](docs/MANAGEMENT.md), then run:

```sh
build/stage/bin/d3sanctuary simulate --json
build/stage/bin/d3sanctuary simulate --walk --json
```

The walk scenario drives a simulated player around a wall and checks five rejected inputs. TownPortal drives the same executable through the [management CLI](docs/MANAGEMENT.md#server-data), which reads the saved source folders and pack priority directly.

The playable server is the optional [full link](docs/HYBRID.md#full-link-and-first-boot), which compiles the recovered server code from a local NSDiablo3Decomp checkout. The [hybrid headless probe](docs/HYBRID.md) documents how that code was brought up piece by piece, and the [server dependency map](docs/SERVER-DEPENDENCIES.md) guides the independent simulation. The optional [PC protobuf target](docs/PC-COMPATIBILITY.md#private-pc-protobuf-generation) generates private C++ bindings from your local Windows install. No target requires NSD3Recomp.

Read the [implementation plan](docs/PLAN.md) and the [repository rules](AGENTS.md) before contributing. This repository contains no game files, game data or keys, and nothing generated from them.

## Credits

- [@letmeuseduckmail](https://github.com/letmeuseduckmail): extensive testing and bug reports

## License

Licensed under the [GNU General Public License, version 3 or later](LICENSE) (GPL-3.0-or-later), the same license as NSD3Recomp, so code can move between the two.

The license covers only the code written in this repository. It grants nothing for Diablo III, its data, its assets or the recovered game code in other repositories, which stay the property of their owners.

D3Sanctuary was built with the extensive use of LLMs. Pull requests are welcome.
