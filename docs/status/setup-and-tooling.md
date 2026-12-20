# Setup, tooling and tests

## Works

- The management CLI: setup, doctor, status, start and stop of the synthetic instance, data catalog checks ([MANAGEMENT](../MANAGEMENT.md)).
- Backup and restore of the saves through the CLI ([DATABASES](../DATABASES.md#backups)).
- The full-link game server builds from a local NSDiablo3Decomp checkout with 0 unresolved symbols ([HYBRID](../HYBRID.md#full-link-and-first-boot)).
- The guarded launcher keeps the PC client on loopback (`tools/d3-local-launch`).
- CI builds the CLI and runs the synthetic tests on Windows and macOS.

## Partly working

- Playing takes five programs started by hand: TLS front, login server, game server, gateway and client ([PC-COMPATIBILITY](../PC-COMPATIBILITY.md#playing-with-the-pc-client)).
- The playable server still lives under `experiments/headless`, and 253 generated stubs stop the server when reached.
- TownPortal installs and configures the CLI but has no Play button yet.

## Not working yet

- One command that starts everything, with logs and a bug report.
- A check that refuses other client builds before starting.
- Release packages.
