# Playing with one command

`d3sanctuary play` starts every program the PC client needs, waits until each one answers, starts the guarded client
and stops everything when the client closes. It follows the way LocalExile's launcher starts its servers. [TownPortal](https://github.com/loremipsum1077/D3TownPortal#quick-start)
does the setup below for you and drives it through the JSON events.

## Setup

With a [release package](RELEASES.md), run `Build-GameServer.cmd` once; the launcher is in its `bin` folder. From a
clone, build both programs first ([PC compatibility](PC-COMPATIBILITY.md#playing-with-the-pc-client)): the full-link
game server (`game/link_server.py ... --full`) and the guarded launcher (`tools/d3-local-launch`). Then write
`play.json` in the data folder. Every path is absolute.

```json
{
  "Schema": 1,
  "Checkout": "C:/Games/D3Sanctuary",
  "Client": "C:/Games/Diablo III/x64/Diablo III64.exe",
  "GameData": "C:/Games/Switch/romfs",
  "Decomp": "C:/Games/NSDiablo3Decomp"
}
```

| Key | Meaning |
|---|---|
| Checkout | This repository, or the folder of an unpacked release package. The Python tools are run from here. |
| Client | The unmodified `Diablo III64.exe`. Its folder (or the folder above `x64`) is passed to the gateway. |
| GameData | The Switch game data folder that the game server reads. |
| Decomp | The NSDiablo3Decomp checkout, for the attribute table the gateway reads. |
| Python | Optional, default `python`. |
| GameServer, Launcher | Optional. By default `build/desktop/full/d3_full_server.exe` and `build/local-launch/Release/d3-local-launch.exe` under Checkout, or `bin/d3-local-launch.exe` in a release package. |

The first run makes the message tables and the PC actor list in `generated/` from your own game server and client,
which takes a few minutes. They are made again when either program changes.

The build lists the files it used in `built-from.txt` beside the game server. When one of them has changed since, for
example after a `git pull`, play stops with `game_server_outdated`: run `Build-GameServer.cmd` again. A program named
by `GameServer` is not checked.

## Running

```sh
d3sanctuary play --data-dir DIR [--json]
d3sanctuary play --data-dir DIR --no-client [--port-base N]
```

The programs start in this order. Each must accept a connection on its port before the next starts.

| Id | Program | Port | Port with `--port-base N` |
|---|---|---|---|
| login | `d3sanctuary login` (this program; the same code as `bgs_server`), which also serves the web login page on the web port | 11190, web 40100 | N+1, web N+2 |
| tls | `bgs/tls_front.py` | 1119 | N |
| game | `d3_full_server` | 6666 | N+4 |
| gateway | `d3sanctuary gateway` (this program) | 6665 | N+3 |
| client | `d3-local-launch`, then the client it starts | | |

`--port-base` needs `--no-client`, because the client always connects to 1119. Every program runs hidden, with its
output in `logs/<UTC time>/<id>.log`. The ten newest runs are kept. Play checks readiness by connecting once and closing, so the TLS front logs one failed handshake and the login server one empty connection per run. Both are expected. On Windows the programs and the client run in one
job object, so they all end if `d3sanctuary` ends. When the client closes, play waits five seconds for the game server
to save, then stops the programs in reverse order. `d3sanctuary stop` stops the client and the programs the same way.

## The game you start

When the client starts a game, the login server writes what it asked for (Campaign or Adventure Mode, the act and
quest, the difficulty) to `game-request.txt` in the data folder, and the game server creates the game from it. The
game log shows it as `game request: act=... handicap=...`; act 3000 is Adventure Mode. In a shared game, the first
player's choice counts.

## Playing with friends

Up to four players share one game. The host's computer runs every server; each friend runs only the guarded client.
Nothing is ever opened to the internet: the servers listen on one private address of the host, and friends reach it
over the same home network or over a private network that only invited people can join, such as Tailscale, ZeroTier or
WireGuard. There are no public game lists, no port forwarding and no relays.

```sh
d3sanctuary play --data-dir DIR --host 192.168.1.20   # the host, at its own private address
d3sanctuary play --data-dir DIR --join 192.168.1.20   # each friend, at the host's address
```

- `--host` takes a private IPv4 address of the host: 10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16 on a home network,
  or 100.64.0.0/10 on an overlay such as Tailscale. Play refuses any other address, and refuses with
  `host_unavailable` when the address does not belong to this computer.
- The TLS front, the web login page and the gateway listen on that address instead of 127.0.0.1. The login and game
  servers stay on loopback behind them.
- Hosting turns on `--require-accounts`: everyone signs in on the game's login page with an account name and password
  that the host made (`d3sanctuary account create --name NAME --password-stdin`, or TownPortal's Accounts page).
- `--join` starts only the guarded client. The guard then resolves `*.battle.net` to the host's address and allows
  connections to loopback and that one address, nothing else; the real service never uses those ranges.
  The friend needs the same client build, the launcher and `play.json` with `Client` and `Launcher`
  or `Checkout` (the other keys may be left out). A release package holds the launcher, so a friend builds nothing.
- Windows asks once whether `d3sanctuary.exe` may accept connections. Allow it on private networks only.
- `--host` and `--join` use the default ports, so they do not go with `--port-base`.

### Friends, chat and party invites

The login server keeps the social side for everyone signed in to it, between local accounts only.

- Friends: add a friend by battle tag. A player's battle tag is the account name (letters and digits only) and
  `#1000` plus the account number, for example `Ann#1001`. Requests wait in `auth.db` until answered, so they also
  reach a player who is offline. Friends see each other online or offline.
- Chat: everyone signed in shares the general chat channel. Whispers reach a player who is online.
- Party invites: invite an online friend to your party from the friends list.
- Following the party into a game: when a party member starts a game, the others who are on the hero screen go
  into it with them. Joining the party of someone who is already playing takes you into their game. Every game
  is the one shared game on the game server.

## Client builds

Play checks the SHA-256 of `Diablo III64.exe` against the builds known to work and refuses any other with
`client_unsupported`. Only hashes are kept in the source (`src/play/client_builds.hpp`).

| Build | SHA-256 |
|---|---|
| 2.8.0.99920 (Windows) | `753d5f79d12b035b7268fdb255b5b2502ec858d149b6ebb62969a6e92dd23cc4` |

`--any-client` starts an unknown build anyway, with a warning.

## Events

With `--json`, play writes one JSON object per line while it works, then the terminal object of the
[management contract](MANAGEMENT.md#launcher-contract). Events never contain paths.

```json
{"schema":1,"version":"0.1.0","command":"play","event":"step","id":"login","text":"Starting login"}
{"schema":1,"version":"0.1.0","command":"play","event":"progress","id":"game","text":"Still starting"}
{"schema":1,"version":"0.1.0","command":"play","event":"ready","ports":{"tls":1119,"login":11190,"web":40100,"gateway":6665,"game":6666},"clientPid":4242,"text":"Ready. The game is running."}
{"schema":1,"version":"0.1.0","command":"play","event":"client_exited","text":"The game closed"}
{"schema":1,"version":"0.1.0","command":"play","ok":true,"code":"stopped","state":"stopped","playable":false}
```

| Event | Meaning |
|---|---|
| step | A stage began: `check`, `client-build`, `tables`, then each program id. |
| progress | Every ten seconds while a stage waits. |
| info, warning | The client build that was found, or why it was refused. |
| ready | Everything answers. `clientPid` is left out with `--no-client`. |
| client_exited | The client closed. Play stops the programs next. |
| stub | The game server stopped at a generated stub, a function that is not recovered yet. `name` is the function and `stage` where the server was. Each one is also added to `stubs-reached.txt` in the data folder. |

A failure ends with a terminal object that names the program in `service`, for example
`{"code":"service_failed","service":"game",...}`. The log of that program tells why.

## Leaderboards

Leaderboards are kept on this computer. When a Greater Rift or Challenge Rift ends, the game server posts the score
(console message 527). The PC client has no such message, so the gateway keeps the score in `characters.db`
(`leaderboard_scores`, the best score for each account, board, scope and partition) and logs a `rift score:` line.
The login server answers the client's leaderboard requests (list and fetch scores) from that table.

## Bug reports

`d3sanctuary bugreport --data-dir DIR` writes `bugreports/<UTC time>.zip` with the logs of the newest run, the play
setup and the version, and returns its name in `report`. Before writing, it replaces the data folder, the home folder,
user folders, the user and computer names and email addresses with placeholders. Read the zip before attaching it to
an issue.
