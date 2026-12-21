# Plan

D3Sanctuary lets the Windows PC client (2.8.0.99920) play locally against the game logic recovered from the
Nintendo Switch 2.7.7 release, like the console's offline mode. The start of Act I is playable. Before more
play testing, the foundation is being made solid, in the spirit of LocalExile. What works now is in the
[status](status/README.md).

## Project boundaries

| Project | Responsibility |
|---|---|
| NSDiablo3Decomp | The recovered Switch 2.7.7 code that the full-link game server compiles, and evidence about server behavior and data. Record findings in the [dependency map](SERVER-DEPENDENCIES.md). |
| NSD3Recomp | Same license (GPL-3.0-or-later). Its own source, such as its mods, may be brought over; its game-derived data may not. |
| D3Sanctuary | The login server, the game server host, the PC gateway, the saves and the [management CLI](MANAGEMENT.md). |
| D3TownPortal | The separate launcher. It drives Sanctuary only through the CLI. |

Follow the [repository rules](../AGENTS.md). Keep recovered code, generated bindings, game data and saves out of
this tree.

## Roadmap

1. **Tell the truth in the docs.** One [status file per area](status/README.md), this short plan, and the bring-up
   history in [HYBRID](HYBRID.md). *Done.*
2. **SQLite saves.** `auth.db` and `characters.db` built from SQL in git, with a versioned updater, shared safely by
   the login server and the game server, and consistent backups ([DATABASES](DATABASES.md)). *Done, checked in game
   on the test PC.*
3. **One way to start everything.** A `d3sanctuary play` command that starts the TLS front, login server, game
   server and gateway in order, waits for each, starts the guarded client and stops everything when it exits.
   Port base and session options, JSON events for TownPortal, a `logs/` folder and a redacted bug report. Refuse any
   client other than 2.8.0.99920. *Done ([play](PLAY.md)).*
4. **Make the server a real target.** Move the full-link server out of `experiments/`, track the generated stubs
   that play reaches, move the TLS front and the gateway into the native build, run the synthetic tests and SQL
   checks in CI, and add an end-to-end smoke test on the test PC. Play testing resumes here. *In progress: the server
   is in `game/`, play reports the stub that stops a game, the gateway and the Windows TLS front are native, the login
   server serves the web page, and CI builds the login server.*
5. **TownPortal at Waypoint parity.** Play, Logs, Accounts and Backups pages over the CLI, then Versions and release
   downloads.
6. **More than one player.** Local accounts at login, one game server process per game, then two clients in one
   party.
7. **Releases.** Packages with the native servers and SHA-256 sums, nothing from the game. *The pipeline is ready ([releases](RELEASES.md)). The game
   server stays a separate program that each player builds.*

## Client compatibility

| Target | State |
|---|---|
| Windows 2.8.0.99920 | Logs in, creates heroes and plays the start of Act I ([PC compatibility](PC-COMPATIBILITY.md#playing-with-the-pc-client)). |
| macOS 2.8.0.99920 | Not checked. |
| Other builds | Not supported. |
