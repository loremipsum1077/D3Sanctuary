#!/usr/bin/env python3
"""Make everything that play_native.py needs out of the player's own two games.

    setup_play.py --pc FOLDER --ps3 FOLDER --home FOLDER --lifter FOLDER --clang FILE [--elf FILE] [--json]

--pc is the PC game, 1.0.8.16603. --ps3 is the PS3 game: the folder with PS3_GAME in it, or
PS3_GAME itself. EBOOT.ELF, the decrypted program, is looked for in USRDIR and beside PS3_GAME.
--lifter is ps3recomp at the commit in research/ppu/batch.py. Both games are only read.

The home folder gets the server, the message tables, the animations, a patched copy of the PC
game and settings.json. All of it is made from game files, so never share it. Running this
again does only what is out of date. See docs/one-click-play.md.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RESEARCH, TOOLS = ROOT / "research", ROOT / "tools"
sys.path[:0] = [str(TOOLS), str(RESEARCH / "pc_v1")]
from setup_login import BLANKED, patched  # noqa: E402

GAME_EXE = "Diablo III.exe"
MPQS = Path("Data_D3", "PC", "MPQs")
PC_FILES = ("CoreData.mpq", "ClientData.mpq", "Texture.mpq", "Sound.mpq")
# What the server opens. It speaks British English to itself; the PC game shows its own language.
ARCHIVES = ("Common.cpk", "CacheCommon.cpk", "enGB_CacheCommon.cpk",
            *(f"CacheAct{act}.cpk" for act in range(1, 5)))
ACTS = [f"Act{act}.cpk" for act in range(1, 5)]
UPDATE_CACHE = MPQS / "Cache"           # the PC game changes these files while it runs
# The sources that each part is made with. A change there makes that part again.
SERVER_SOURCES = ("research/ppu", "research/player", "research/game_start", "research/unpack",
                  "research/pc_v1/connection.hpp", "research/pc_v1/fixes.hpp",
                  "config/reference.json", "tools/analyze_elf.py", "tools/function_inventory.py", "tools/server_reach.py")
TABLE_SOURCES = tuple(f"research/pc_v1/{name}.py" for name in (
    "asset_names", "attr3", "cmp2", "codec", "convert", "dump", "game", "ids", "lib", "packets", "pair",
    "pc", "pcd", "pch", "potion", "ps3", "ps3d", "ps3x", "where", "wire", "xlate")) + ("tools/ppu.py", "tools/cpk.py", "tools/mpq.py")
ACT_SOURCES = ("tools/animsets.py", "tools/cpk.py", "tools/mpq.py", "research/pc_v1/asset_names.py")
QUIET = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}


class Trouble(Exception):
    """Something the player has to know, in plain words."""


def sha(data):
    return hashlib.sha256(data).hexdigest()


# --- the two games ---
def check_pc(folder):
    folder = Path(folder)
    exe = folder / GAME_EXE
    if not exe.is_file():
        raise Trouble(f'There is no "{GAME_EXE}" in {folder}. Choose the folder of the original PC game, 1.0.8.')
    try:
        patched(GAME_EXE, exe.read_bytes())         # a copy that was patched for this before is fine
    except ValueError as error:
        raise Trouble("This PC game has another version. The original game needs exactly 1.0.8.16603.") from error
    missing = [name for name in PC_FILES if not (folder / MPQS / name).is_file()]
    try:
        for name in BLANKED:
            patched(name, (folder / name).read_bytes())
    except OSError as error:
        missing.append(Path(error.filename).name)
    except ValueError as error:
        raise Trouble(f"The PC game is not 1.0.8.16603: {error}.") from error
    if missing:
        raise Trouble(f"The PC game is not complete. Missing: {', '.join(missing)}")
    return folder


def check_ps3(folder, elf=None):
    """(archives, program, PARAM.SFO or None)"""
    folder = Path(folder)
    game = next((path for path in (folder / "PS3_GAME", folder, folder.parent, folder.parent.parent)
                 if (path / "USRDIR" / "CPKs").is_dir()), None)
    if not game:
        raise Trouble(f"There is no PS3 game in {folder}. Choose the folder that has PS3_GAME in it.")
    archives = game / "USRDIR" / "CPKs"
    missing = [name for name in ARCHIVES if not (archives / name).is_file()]
    if missing:
        raise Trouble(f"The PS3 game is not complete. Missing in {archives}: {', '.join(missing)}")
    places = [Path(elf)] if elf else [place / "EBOOT.ELF" for place in (game / "USRDIR", game, game.parent)]
    program = next((path for path in places if path.is_file()), None)
    if not program:
        raise Trouble("The PS3 game's program is still encrypted. Decrypt EBOOT.BIN to EBOOT.ELF first and put it "
                      f"in {game / 'USRDIR'}.")
    wanted = json.loads((ROOT / "config" / "reference.json").read_text(encoding="utf-8"))["sha256"]
    if sha(program.read_bytes()) != wanted:
        raise Trouble(f"{program} is from another edition or version of the PS3 game. This works with the European "
                      "disc, BLES01921, version 01.00.")
    parameters = game / "PARAM.SFO"
    return archives, program, parameters if parameters.is_file() else None


def parameter_file():
    """A PARAM.SFO as the disc has it, for copies of the game that lack it."""
    values = [("APP_VER", "01.00", 8), ("BOOTABLE", 1, 4), ("CATEGORY", "DG", 4), ("PARENTAL_LEVEL", 0, 4),
              ("PS3_SYSTEM_VER", "04.4600", 8), ("RESOLUTION", 63, 4), ("SOUND_FORMAT", 279, 4),
              ("TITLE", "Diablo III", 128), ("TITLE_ID", "BLES01921", 16), ("VERSION", "01.00", 8)]
    rows, keys, data = b"", b"", b""
    for key, value, room in values:
        text = isinstance(value, str)
        raw = value.encode() + b"\0" if text else struct.pack("<I", value)
        rows += struct.pack("<HHIII", len(keys), 0x204 if text else 0x404, len(raw), room, len(data))
        keys, data = keys + key.encode() + b"\0", data + raw.ljust(room, b"\0")
    keys = keys.ljust(len(keys) + 3 & ~3, b"\0")
    return struct.pack("<4sIIII", b"\0PSF", 0x101, 20 + len(rows), 20 + len(rows) + len(keys), len(values)) \
        + rows + keys + data


# --- what is up to date ---
def digest(sources, *more):
    """One value for the sources of a part, whatever their line ends."""
    total = hashlib.sha256()
    for source in sources:
        path = ROOT / source
        files = [path] if path.is_file() else sorted(
            p for p in path.rglob("*") if p.suffix in (".py", ".cpp", ".hpp", ".inc") and not p.match("test_*.py") and p.name != "allowed.inc")
        for file in files:
            total.update(file.relative_to(ROOT).as_posix().encode() + b"\0" + file.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    for value in more:
        total.update(str(value).encode() + b"\0")
    return total.hexdigest()


class Stamps:
    """Which parts are finished, and what they were made from."""
    def __init__(self, file):
        self.file, self.lock = file, threading.Lock()
        try:
            self.values = json.loads(file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.values = {}

    def done(self, part, mark, *files):
        return self.values.get(part) == mark and all(Path(file).exists() for file in files)

    def set(self, part, mark):
        with self.lock:
            if mark is None:
                self.values.pop(part, None)
            else:
                self.values[part] = mark
            new = self.file.with_name(self.file.name + ".part")
            new.write_text(json.dumps(self.values, indent=1), encoding="utf-8")
            os.replace(new, self.file)


# --- making the parts ---
class Setup:
    def __init__(self, options, say):
        self.say, self.home = say, Path(options.home).resolve()
        self.lifter, self.clang = Path(options.lifter).resolve(), options.clang
        self.pc = check_pc(options.pc).resolve()
        archives, elf, parameters = check_ps3(options.ps3, options.elf)
        self.archives, self.elf, self.parameters = archives.resolve(), elf.resolve(), parameters
        self.logs, self.work = self.home / "logs", self.home / "work"
        self.logs.mkdir(parents=True, exist_ok=True)
        self.work.mkdir(exist_ok=True)
        self.stamps = Stamps(self.home / "made.json")
        self.children, self.stopped = set(), False
        self.lock = threading.Lock()
        self.server, self.tables = self.home / "server.exe", self.home / "tables.pkl"
        self.acts, self.client = self.home / "acts", self.home / "client"

    def run(self, log, *command, cwd=None):
        env = os.environ | {"PYTHONUTF8": "1", "PYTHONDONTWRITEBYTECODE": "1", "D3_WORK": str(self.work), "D3_ELF": str(self.elf)}
        with open(self.logs / log, "ab") as file, self.lock:
            if self.stopped:
                raise Trouble("Stopped.")
            child = subprocess.Popen([str(part) for part in command], cwd=cwd or ROOT, env=env, stdin=subprocess.DEVNULL,
                                     stdout=file, stderr=subprocess.STDOUT, **QUIET)
            self.children.add(child)
        code = child.wait()
        with self.lock:
            self.children.discard(child)
        if self.stopped:
            raise Trouble("Stopped.")
        if code:
            raise Trouble(f"A part of the setup failed. {self.logs / log} has the details.")

    def stop(self):
        with self.lock:
            self.stopped = True
            children = list(self.children)
        for child in children:
            if os.name == "nt":         # with everything that it started
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(child.pid)], capture_output=True, **QUIET)
            else:
                child.kill()

    def make_server(self):
        mark = digest(SERVER_SOURCES)
        if self.stamps.done("server", mark, self.server):
            return
        self.stamps.set("server", None)
        log = "server.txt"
        (self.logs / log).unlink(missing_ok=True)
        out = ROOT / "build" / "ppu"
        for old in ("whole", "replay", "optimized"):    # the lifter keeps what it finds there
            shutil.rmtree(out / old, ignore_errors=True)
        self.say("Translating the PS3 server")
        ppu = RESEARCH / "ppu"
        # Lists made from the game, which Town Portal's copy of our source leaves out.
        if not (ROOT / "analysis" / "functions.csv").is_file():
            (ROOT / "analysis").mkdir(exist_ok=True)
            self.run(log, sys.executable, TOOLS / "function_inventory.py", "--elf", self.elf)
        if not (RESEARCH / "game_start" / "allowed.inc").is_file():
            if not (ROOT / "analysis" / "opd.csv").is_file():
                self.run(log, sys.executable, TOOLS / "analyze_elf.py", "--elf", self.elf)
            self.run(log, sys.executable, TOOLS / "server_reach.py", "--elf", self.elf, "--write")
        self.run(log, sys.executable, ppu / "batch.py", self.elf, self.lifter)
        self.run(log, sys.executable, ppu / "audit.py", self.elf, self.lifter)
        shutil.rmtree(out / "replay", ignore_errors=True)
        self.say("Building the PS3 server. This takes the longest")
        self.run(log, sys.executable, ppu / "build_replay.py", self.lifter, self.clang, self.elf, "--optimized")
        part = self.server.with_name("server.part")
        shutil.copyfile(out / "optimized" / "replay.exe", part)
        os.replace(part, self.server)
        for old in ("whole", "optimized"):
            shutil.rmtree(out / old, ignore_errors=True)
        self.stamps.set("server", mark)
        self.say("The PS3 server is ready")

    def make_tables(self):
        mark = digest(TABLE_SOURCES, self.archives)
        if self.stamps.done("tables", mark, self.tables):
            return
        self.stamps.set("tables", None)
        log = "tables.txt"
        (self.logs / log).unlink(missing_ok=True)
        self.say("Comparing the two games' messages")
        shutil.copyfile(self.elf, self.work / "ps3.elf")
        shutil.copyfile(self.pc / GAME_EXE, self.work / "pc.exe")
        folder, made = RESEARCH / "pc_v1", self.work / "tables.pkl"

        def script(name, *arguments):
            self.run(log, sys.executable, folder / f"{name}.py", *arguments, cwd=folder)
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(lambda side: script("dump", side), ("pc", "ps3")))
        script("pair")
        script("codec", "make", made)
        names = self.work / "names.json"
        script("asset_names", self.archives, self.pc / MPQS, names)
        script("ids", "make", names, made)
        script("packets", "add", made)
        os.replace(made, self.tables)
        shutil.rmtree(self.work, ignore_errors=True)
        self.stamps.set("tables", mark)
        self.say("The message tables are ready")

    def make_acts(self):
        mark = digest(ACT_SOURCES, self.archives, self.pc)
        if self.stamps.done("acts", mark, *(self.acts / name for name in ACTS)):
            return
        self.stamps.set("acts", None)
        (self.logs / "animations.txt").unlink(missing_ok=True)
        self.acts.mkdir(exist_ok=True)
        self.run("animations.txt", sys.executable, TOOLS / "animsets.py", self.archives, self.pc / MPQS, self.acts)
        self.stamps.set("acts", mark)
        self.say("The monsters' animations are ready")

    def make_client(self):
        mark = digest(["research/pc_v1/setup_login.py"], self.pc)
        if self.stamps.done("client", mark, self.client / GAME_EXE):
            return
        self.stamps.set("client", None)
        files = [path for path in sorted(self.pc.rglob("*")) if path.is_file()]
        sizes = {path: path.stat().st_size for path in files}
        wanted = {path: self.client / path.relative_to(self.pc) for path in files}
        to_copy = [path for path in files if not (
            wanted[path].is_file() and wanted[path].stat().st_size == sizes[path]
            and wanted[path].stat().st_mtime_ns == path.stat().st_mtime_ns)]
        total, copied, told = sum(sizes[path] for path in to_copy), 0, 0.0
        self.client.mkdir(exist_ok=True)
        if shutil.disk_usage(self.client).free < total + (3 << 30):
            raise Trouble(f"The copy of the PC game needs {(total + (3 << 30)) / 2**30:.0f} GB of free space on the "
                          f"drive with {self.home}.")
        for path in to_copy:
            target = wanted[path]
            target.parent.mkdir(parents=True, exist_ok=True)
            with open(path, "rb") as source, open(target, "wb") as file:
                while block := source.read(16 << 20):
                    if self.stopped:
                        raise Trouble("Stopped.")
                    file.write(block)
                    copied += len(block)
                    if time.monotonic() - told > 3:
                        told = time.monotonic()
                        self.say(f"Copying the PC game: {copied / 2**30:.1f} of {total / 2**30:.1f} GB")
            shutil.copystat(path, target)
        for name in BLANKED:
            path = self.client / name
            os.chmod(path, 0o666)
            path.write_bytes(patched(name, path.read_bytes()))
        self.stamps.set("client", mark)
        self.say("The copy of the PC game is ready")

    def finish(self):
        parameters = self.home / "PARAM.SFO"
        parameters.write_bytes(self.parameters.read_bytes() if self.parameters else parameter_file())
        settings = {
            "elf": self.elf.as_posix(), "archives": self.archives.as_posix(), "parameters": "PARAM.SFO",
            "preferences": "D3Prefs.txt",
            "acts": "acts", "save": None, "tables": "tables.pkl", "sessions": "sessions",
            "server": ["server.exe", "{elf}", "{archives}", "{session}", "{acts}"], "ready": "^READY", "quit": "quit",
            "game": [f"client/{GAME_EXE}", "-launch", "OnlineService.Host=127.0.0.1:{login_port}"],
            "server_port": 28013, "game_port": 6112, "login_port": 1119}
        part = self.home / "settings.part"
        part.write_text(json.dumps(settings, indent=1), encoding="utf-8")
        os.replace(part, self.home / "settings.json")

    def all(self):
        with ThreadPoolExecutor(4) as pool:
            jobs = [pool.submit(job) for job in (self.make_server, self.make_tables, self.make_acts, self.make_client)]
            try:
                for job in jobs:
                    while not job.done():
                        failed = next((j for j in jobs if j.done() and j.exception()), None)
                        if failed:
                            failed.result()
                        time.sleep(0.2)
                    job.result()
            except BaseException:
                self.stop()
                raise
        self.finish()


def reporter(as_json):
    lock = threading.Lock()

    def say(text, **more):
        with lock:
            if as_json:
                print(json.dumps({"schema": 1, "command": "setup", "event": "progress", "text": text} | more), flush=True)
            else:
                print(text, flush=True)
    return say


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("pc", "ps3", "home", "lifter", "clang"):
        parser.add_argument(f"--{name}", required=True)
    parser.add_argument("--elf")
    parser.add_argument("--json", action="store_true", help="one JSON object a line, for Town Portal")
    options = parser.parse_args(arguments)
    say = reporter(options.json)
    try:
        Setup(options, say).all()
    except (Trouble, OSError, ValueError) as error:
        say(f"{error}", event="failed")
        return 1
    except KeyboardInterrupt:
        say("Stopped.", event="failed")
        return 1
    say("Everything is ready to play.", event="done")
    return 0


if __name__ == "__main__":
    sys.exit(main())
