# Local client launcher

This Windows tool starts a locally owned Diablo III client against an offline
test server on loopback. It applies changes only to the memory of the client it
starts; it never modifies the installed executable. The source contains byte
signatures for the tested client build, but no client binary or certificate.

The guarded login flow has been tested with Diablo III 2.8.0.99920 and a
synthetic account. With an empty hero list, the client reaches **Choose Your
Class**. Character creation and entering a world remain separate work.

## Build

From a Visual Studio Developer PowerShell or Command Prompt:

```text
cmake -S tools/d3-local-launch -B build/local-launch
cmake --build build/local-launch --config Release
```

This builds `d3-local-launch.exe` and `loopback_guard.dll` together. Keep the
DLL beside the launcher, or pass its path after `--guard`.

## Use

Start your own loopback login server, then run:

```text
d3-local-launch.exe --server 127.0.0.1 --guard --login-gate --exe "<path to Diablo III64.exe>"
```

`--guard` redirects the client's login hostnames to loopback and blocks
non-loopback connections from the client process. `--login-gate` enables the
additional in-memory change needed for the synthetic login flow. The launcher
stops if a required client signature is missing. Use fictional login
credentials and a separate scratch save. The server must provide its own local
TLS and login responses; this launcher does not run a server.

To join a friend's game, pass the host's private IPv4 address instead of
`127.0.0.1` (home network ranges 10/8, 172.16/12 and 192.168/16, or 100.64/10
for overlays such as Tailscale). That needs `--guard`: the guard then resolves
the login hostnames to that address and allows connections to loopback and that
one address only. Any other address is refused. `d3sanctuary play --join`
does this for you ([playing with friends](../../docs/PLAY.md#playing-with-friends)).

Without `--guard`, the launcher requires the login hostnames to resolve to
loopback through a local hosts-file redirect. `--allow-missing-redirect` is only
for a fully offline setup where those names do not resolve at all.

The changes are specific to the tested client build. A different build may
require new signatures, and the launcher will stop if a required signature is
not found.
