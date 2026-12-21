# Setup, tooling and tests

## Works

- The management CLI: setup, doctor, status, start and stop of the synthetic instance, data catalog checks ([MANAGEMENT](../MANAGEMENT.md)).
- Backup and restore of the saves through the CLI ([DATABASES](../DATABASES.md#backups)).
- The full-link game server builds from a local NSDiablo3Decomp checkout with 0 unresolved symbols ([HYBRID](../HYBRID.md#full-link-and-first-boot)).
- The guarded launcher keeps the PC client on loopback (`tools/d3-local-launch`).
- CI builds the CLI and runs the synthetic and play tests (with stand-in programs) on Windows and macOS.
- CI builds and checks the Windows release package, which holds no game files ([RELEASES](../RELEASES.md)).
- `play` refuses client builds that are not on the list ([PLAY](../PLAY.md#client-builds)).

## Partly working

- `d3sanctuary play` starts the login server, TLS front, game server, gateway and client, with logs and a redacted bug report ([PLAY](../PLAY.md)). The gateway is native. The web login page is part of the login server. The TLS front is native on Windows. Python still makes the tables on the first run.
- The playable server still lives under `game`, and 253 generated stubs stop the server when reached.

## Not working yet

- One native binary (the Python tools move into `d3sanctuary`).
- A published release.
