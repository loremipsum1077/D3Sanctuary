# Releases

A release is one zip for Windows x64, `D3Sanctuary-<version>-win-x64.zip`, with its SHA-256 in `SHA256SUMS`. It holds
the source of that version and three programs built from it, in `bin`:

| Program | What it does |
|---|---|
| `d3sanctuary.exe` | The management CLI, `play`, the login server, the TLS front and the gateway. |
| `d3-local-launch.exe`, `loopback_guard.dll` | Start your own PC client and keep it on this computer or your private network. |

It holds no game files, game data or keys, and no program built from recovered game code. The game server is such a
program, so each player builds it on their own computer and keeps it there.

## Use a release

[TownPortal](https://github.com/loremipsum1077/D3TownPortal) does all of this for you. These steps are for playing without
it, or for its **Use my own server folders** option in Advanced mode.

1. Unpack the zip into a folder you can write to, beside your
   [NSDiablo3Decomp](https://github.com/loremipsum1077/NSDiablo3Decomp) checkout named `NSDiablo3Decomp`.
2. Install the tools the game server needs: Visual Studio 2022 or its Build Tools with **Desktop development with C++**
   and **C++ Clang tools for Windows**, and Python 3.10 or newer on the path. CMake comes with Visual Studio.
   Instead of Visual Studio you can use llvm-mingw, as the [README](../README.md) describes.
3. Run `Build-GameServer.cmd`. For a checkout somewhere else, run `Build-GameServer.cmd -Decomp <folder>`. It looks for
   the tools, downloads SIMDe and SQLite with pinned hashes, and builds `build/desktop/full/d3_full_server.exe`. In a
   clone it builds the launcher too. Run it again after every update of the folder.
4. Write `play.json` and run `bin/d3sanctuary.exe play` ([play](PLAY.md#setup)). In TownPortal, choose the unpacked
   folder under **Use my own server folders** instead.

To join a friend's game, only step 1 (without NSDiablo3Decomp) and step 4 are needed.

For a newer release, unpack it into its own folder and repeat steps 3 and 4. Saves live in the data folder, not here.
The programs have no Windows code signature, so Windows may warn the first time. Compare the zip with `SHA256SUMS`.

## Make a release

The [Windows package](../.github/workflows/release.yml) workflow builds the package on every pull request and keeps it
for seven days. The check in `tools/check_package.py` refuses a package with any file that is neither tracked in this
repository nor one of the three programs, and any program that holds a home folder path.

1. Set the version in `CMakeLists.txt` and merge it.
2. Push the matching tag, such as `v0.1.0`. A tag that differs from the version fails.
3. The workflow makes a **draft** release. Read its notes, try the zip, then publish it by hand.
4. Point TownPortal at the tagged commit, so that its bundled server matches this package.

`./tools/New-Package.ps1` makes the same zip in `dist` on a PC with Visual Studio, and with CMake and
Python on the path.
