#!/usr/bin/env python3
"""Play the PC v1 game on the native PS3 server, from start to saved hero.

    play_native.py [--from-ps3] [--settings FILE] [--hero NUMBER] [--json]
    play_native.py heroes | new NAME CLASS [--female] [--hardcore] | delete NUMBER  [--settings FILE]

Copies the save, prepares the hero, starts the bridge with its login server, the PS3 server and
the PC game, and stops them when the PC game closes. The new save goes next to the copy. The
PS3 save itself is only read. The next time the hero goes on from the newest new save;
--from-ps3 starts again from the PS3 save. Without a PS3 save, "new" makes the first hero.
--json is for Town Portal: it gets one JSON object a line, and stops the game with a line "stop".
See docs/one-click-play.md.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
from collections import deque
from pathlib import Path

HERE = Path(__file__).resolve().parent
RESEARCH = HERE.parent
sys.path += [str(RESEARCH / name) for name in ("player", "save", "pc_v1")]
import heroes  # noqa: E402
import play  # noqa: E402
from login_server import CLASSES, FEMALE  # noqa: E402
from savefile import CLASSES as KINDS, HERO, Format, Save, gbid  # noqa: E402

WINDOWS = os.name == "nt"
GAME_EXE, EMULATOR = "Diablo III.exe", "rpcs3.exe"
MAYBE = "parameters", "preferences"         # paths that settings.json may leave out
PATHS = "elf", "archives", "acts", "save", "tables", "sessions"
ACT_FILES = [f"Act{act}.cpk" for act in range(1, 5)]
PREFERENCES = 44                # the PreferencesVersion that 1.0.8 writes
LOOK = "gbid", "dye_type", "item_effect_type", "effect_level"
CLOSE_SECONDS, SAVE_SECONDS, BRIDGE_SECONDS = 15, 120, 15
REMIND_SECONDS = 30
NOTICE_SECONDS = 2              # for the bridge's last words to arrive here
GAME_OVER = "game ended on departure"       # the server's line when it ends the game by itself
FINISHED = "campaign completed"             # the same, after the last conversation of the game
LEAVING_SECONDS = 10            # the save for a player who leaves is at most this much older
# A window of their own, which is not shown: Ctrl+C or closing our window does not reach the
# server, so that it can save first. It sees that its input ends.
APART = {"creationflags": subprocess.CREATE_NO_WINDOW} if WINDOWS else {"start_new_session": True}


class Trouble(Exception):
    """Something the player has to know, in plain words."""


# --- settings and checks ---
def read_settings(path):
    path = Path(path).resolve()
    try:
        settings = json.loads(path.read_text(encoding="utf-8"))
        for name in (*PATHS, *MAYBE):           # a new player has no PS3 save
            value = settings.get(name) if name in ("save", *MAYBE) else settings[name]
            settings[name] = path.parent / value if value else None
        for name in ("server", "game"):
            settings[name][0] = str((path.parent / settings[name][0]).resolve())
        re.compile(settings["ready"])
        settings["quit"].encode()
        for name in ("server_port", "game_port", "login_port"):
            settings[name] = int(settings[name])
    except (OSError, ValueError, LookupError, TypeError, AttributeError, re.error) as error:
        raise Trouble(f"The settings in {path} can't be used: {error!r}") from error
    return settings


def running(name):
    """Whether a program with this file name runs."""
    if not WINDOWS:
        return False
    found = subprocess.run(["tasklist", "/FO", "CSV", "/NH", "/FI", f"IMAGENAME eq {name}"],
                           capture_output=True, text=True, errors="replace", **APART)
    return f'"{name.lower()}"' in found.stdout.lower()


def in_use(port):
    """Whether something listens on the port. On Windows we ask the system: a second program may
    be able to bind the same port, and connecting would count as a player."""
    if WINDOWS:
        table = subprocess.run(["netstat", "-ano", "-p", "TCP"], capture_output=True, text=True,
                               errors="replace", **APART).stdout
        rows = (line.split() for line in table.splitlines())
        return any(len(row) > 3 and row[1].endswith(f":{port}") and row[2].endswith(":0") for row in rows)
    with socket.socket() as sock:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            sock.bind(("127.0.0.1", port))
        except OSError:
            return True
    return False


def check(settings):
    wanted = [("the PS3 server program", settings["server"][0]), ("the PC game", settings["game"][0]),
              ("the PS3 game's program", settings["elf"]), ("the PS3 game's archives", settings["archives"]),
              ("the message tables", settings["tables"])]
    missing = [f"  {what}: {path}" for what, path in wanted if not Path(path).exists()]
    if missing:
        raise Trouble("Something is missing. Put it there, or correct settings.json:\n" + "\n".join(missing))
    if running(GAME_EXE):
        raise Trouble("Diablo III is already running. Close it first.")
    if settings["save"] and running(EMULATOR):
        raise Trouble("RPCS3 is running and may be using the save. Close it first.")
    for name, what in (("game_port", "the bridge"), ("login_port", "the login server"),
                       ("server_port", "the PS3 server")):
        if in_use(settings[name]):
            raise Trouble(f"Port {settings[name]}, for {what}, is in use. Is another play window still "
                          "open or saving? Close it, or wait a minute, and try again.")


def missing_acts(folder):
    """What to tell the player about the monsters' animations, or None. The server says nothing."""
    if not folder.is_dir():
        return f"The folder with the monsters' animations is missing, so many monsters will be invisible: {folder}"
    missing = [name for name in ACT_FILES if not (folder / name).is_file()]
    if missing:
        acts = ", ".join(name[3] for name in missing)
        return f"Many monsters will be invisible in act {acts}. Missing in {folder}: {', '.join(missing)}"
    return None


# --- saves ---
def contents(folder):
    return {path.relative_to(folder).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(Path(folder).rglob("*")) if path.is_file()}


def copy_save(source, target):
    before = contents(source)
    shutil.copytree(source, target)
    if not before == contents(target) == contents(source):
        raise Trouble(f"The save {source} changed while it was copied. Try again.")


class Session:
    """One time of playing: a folder with the copy, the new save and the logs."""
    def __init__(self, folder):
        self.folder, self.logs = folder, folder / "logs"
        self.before, self.after = folder / "save-before", folder / "save-after"
        self.server, self.note = folder / "session", folder / "play.json"
        self.fault = self.server / "fault.txt"      # the server's report, if it met a fault
        self.stall = self.server / "stall.txt"      # and if it froze. It may have gone on after that

    def read(self):
        try:
            return json.loads(self.note.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def write(self, **changes):
        part = self.note.with_name("play.json.part")
        part.write_text(json.dumps(self.read() | changes, indent=1), encoding="utf-8")
        os.replace(part, self.note)

    def saves(self):
        return len(list(self.server.glob("saved-*.bin")))

    def finish(self, form):
        """Write the new save. Returns how often the server saved, 0 if there is no new save."""
        count = self.saves()
        if count and not self.after.exists():
            new, count = play.finish(Save.read(form, self.before), self.server)
            new.write(self.after)
        self.write(done=True)
        return count


def earlier(settings):
    """All sessions, the newest last."""
    folder = settings["sessions"]
    return [Session(path.parent) for path in sorted(folder.glob("*/play.json"))]


def hero_of(form, folder):
    """What the login server tells the PC game of the hero last played."""
    save = Save.read(form, folder)
    return shown(save.messages[save.hero_file()]["digest"])


def shown(digest):
    """The same from a hero's summary."""
    kinds = [gbid(name) for name in CLASSES]
    kind = digest["gbid_class"]
    return {"name": digest["hero_name"].split("\0")[0], "class": kinds.index(kind) if kind in kinds else 1,
            "level": digest["level"], "flags": digest["player_flags"] & FEMALE,
            "act": digest["last_played_act"], "difficulty": digest["last_played_difficulty"],
            "quest": digest["last_played_quest"], "step": digest["last_played_quest_step"],
            "gear": [[item[part] for part in LOOK] for item in digest["visual_equipment"].all("visual_item")]}


def ask(question, answers):
    while True:
        try:
            answer = input(f"{question} ({' or '.join(answers)}): ").strip().lower()
        except EOFError:
            raise Trouble("There was a question, but nobody to answer it.") from None
        if answer in answers:
            return answer


def recover(settings, form, say, ask=ask):
    """Write the saves of sessions that were cut off, for example by closing the window."""
    for session in earlier(settings):
        if session.read().get("done"):
            continue
        if not session.saves():
            session.write(done=True)
            continue
        say(f"The play of {session.folder.name} was cut off. Writing its save now.")
        if session.fault.exists():
            say(f"The PS3 server had met a fault then. Its report is {session.fault}")
        if session.stall.exists():
            say(f"The game had frozen for a while then. The report is {session.stall}")
        try:
            session.finish(form)
        except (OSError, ValueError) as error:
            say(f"That did not work: {error}\nIts files stay in {session.folder}")
            if ask("Play without the progress of that time?", ("y", "n")) == "n":
                raise Trouble("Nothing was started. Send us the folder named above.") from None
            session.write(done=True, given_up=str(error))


def newest(settings):
    return next((s for s in reversed(earlier(settings)) if s.after.is_dir()), None)


def new_session(settings):
    """A folder that no other one has, and that sorts last."""
    settings["sessions"].mkdir(parents=True, exist_ok=True)
    while True:
        session = Session(settings["sessions"] / time.strftime("%Y-%m-%d_%H-%M-%S"))
        if not session.folder.exists():
            session.logs.mkdir(parents=True)
            return session
        time.sleep(0.2)


def current(settings, form):
    """The save that the next game would go on from, and the mark of the PS3 save then."""
    last = newest(settings)
    if last:
        return Save.read(form, last.after), last.read().get("ps3_save")
    ps3 = settings["save"]
    if ps3 and ps3.is_dir():
        return Save.read(form, ps3), contents(ps3)
    return heroes.empty(form), None


def change_heroes(settings, form, options):
    """Make or delete a hero, in a new save. The save before it stays where it is."""
    save, mark = current(settings, form)
    if options.command == "new":
        save = heroes.add(save, options.name, options.kind, options.female, options.hardcore)
    elif options.command == "delete":
        save = heroes.delete(save, options.number)
    if options.command:
        session = new_session(settings)
        save.write(session.after)
        session.write(done=True, ps3_save=mark, heroes=options.command)
    return heroes.heroes(save), save


def list_heroes(found, save):
    last = save.messages["ACCOUNT.DAT"]["digest"]["last_played_hero_id"]
    return [heroes.describe(number, digest) | {"last": digest["hero_id"] == last} for number, digest in found]


def choose(settings, form, from_ps3, say, ask=ask):
    """The save to start from, and a mark that tells later whether the PS3 save has changed."""
    ps3 = settings["save"]
    mark = contents(ps3) if ps3 and ps3.is_dir() else None
    last = newest(settings)
    if not (last or mark):
        raise Trouble(f"There is no save at {ps3}" if ps3 else "There is no hero yet. Make one first.")
    if from_ps3 and not mark:
        raise Trouble(f"There is no PS3 save at {ps3}")
    if from_ps3 or not last:
        return ps3, mark
    if mark and mark != last.read().get("ps3_save"):
        say("There are two heroes to go on with, because the PS3 save has changed since then:")
        for number, folder, what in ((1, last.after, f"from here, {last.folder.name}"), (2, ps3, "from the PS3 save")):
            hero = hero_of(form, folder)
            say(f"  {number}. {hero['name']}, level {hero['level']}, {what}")
        if ask("Which one?", ("1", "2")) == "2":
            return ps3, mark
    return last.after, mark


# --- programs ---
class Program:
    """A program without a window. Its text goes to a log. It stops when its input ends."""
    def __init__(self, what, command, log, on_line=None, env=()):
        self.what, self.log, self.on_line = what, log, on_line
        self.last = deque(maxlen=6)
        try:
            self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=subprocess.STDOUT, cwd=log.parent,
                                            env=os.environ | {"PYTHONUTF8": "1", "PYTHONUNBUFFERED": "1"} | dict(env), **APART)
        except OSError as error:
            raise Trouble(f"{what} could not be started: {error}") from error
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        with self.process.stdout, open(self.log, "ab", buffering=0) as log:
            for line in self.process.stdout:
                log.write(line)
                text = line.decode("utf-8", "replace").rstrip()
                if text:
                    self.last.append(text)
                    if self.on_line:
                        self.on_line(text)

    def ended(self):
        return self.process.poll() is not None

    def check(self, when):
        if self.ended():
            raise Trouble(f"{self.what} stopped {when}.{self.words()}")

    def words(self):
        """Its last lines, for a message."""
        self.reader.join(2)
        lines = "".join(f"\n    {line}" for line in self.last)
        return f" Exit code {self.process.returncode}." + (f" It said last:{lines}" if lines else "")

    def tell_to_stop(self, text=b""):
        try:
            self.process.stdin.write(text)
            self.process.stdin.close()      # sends what was written
        except OSError:                     # it has gone already
            pass

    def wait(self, seconds):
        """Whether it has ended by then."""
        try:
            self.process.wait(seconds)
        except subprocess.TimeoutExpired:
            return False
        self.reader.join(2)
        return True

    def kill(self):
        self.process.kill()
        self.process.wait()


class Game:
    """The PC game. It is never killed, only asked to close."""
    def __init__(self, command):
        try:
            self.process = subprocess.Popen(command, cwd=Path(command[0]).parent, stdin=subprocess.DEVNULL,
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError as error:
            raise Trouble(f"The PC game could not be started: {error}") from error
        self.may_restart = Path(command[0]).name.lower() == GAME_EXE.lower()

    def is_open(self):
        return self.process.poll() is None or self.may_restart and running(GAME_EXE)

    def ask_to_close(self):
        if WINDOWS:                 # without /F: the same as clicking the cross
            subprocess.run(["taskkill", "/PID", str(self.process.pid)], capture_output=True, **APART)
        else:
            self.process.terminate()

    def close(self):
        if self.process.poll() is None:
            self.ask_to_close()
        end = time.monotonic() + CLOSE_SECONDS
        while self.is_open() and time.monotonic() < end:
            time.sleep(0.2)
        return not self.is_open()


def documents():
    """The player's Documents folder, wherever Windows has it."""
    if WINDOWS:
        import ctypes
        path = ctypes.create_unicode_buffer(260)
        if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, path) == 0:
            return Path(path.value)
    return Path.home() / "Documents"


class Preferences:
    """Keeps the PC game's settings apart from those of the current Diablo III.

    Both games use one file, and each throws the other's away. While this game runs, its own
    file is there, and the other game's waits next to our copy. If that one is still there at
    the next start, we were cut off, so it goes back first."""
    def __init__(self, ours, live=None):
        self.ours, self.live = ours, live or documents() / "Diablo III" / "D3Prefs.txt"
        self.other, self.none = ours.with_name("D3Prefs-other.txt"), ours.with_name("D3Prefs-other-none.txt")

    @staticmethod
    def version(file):
        found = re.search(rb'PreferencesVersion "(\d+)"', file.read_bytes()) if file.is_file() else None
        return int(found[1]) if found else None

    def swap_in(self):
        self.swap_back()
        if not self.live.is_file():
            self.none.write_bytes(b"")
        elif self.version(self.live) != PREFERENCES:
            self.put(self.live, self.other)
        else:                   # ours already, from playing without this
            if not self.ours.is_file():
                self.put(self.live, self.ours)
            return
        if self.ours.is_file():
            self.put(self.ours, self.live)
        else:
            self.live.unlink(missing_ok=True)

    def swap_back(self):
        if not (self.other.is_file() or self.none.is_file()):
            if self.version(self.live) == PREFERENCES:
                self.put(self.live, self.ours)
            return
        if self.version(self.live) in (PREFERENCES, None):   # else the other game has run since, and made its own
            if self.live.is_file():
                self.put(self.live, self.ours)
            if self.other.is_file():
                self.put(self.other, self.live)
            else:
                self.live.unlink(missing_ok=True)
        self.other.unlink(missing_ok=True)
        self.none.unlink(missing_ok=True)

    @staticmethod
    def put(source, target):
        target.parent.mkdir(parents=True, exist_ok=True)
        part = target.with_name(target.name + ".part")
        shutil.copyfile(source, part)
        os.replace(part, target)


# --- playing ---
class Play:
    def __init__(self, settings, form, session, say, hero=None):
        self.settings, self.form, self.session, self.say, self.hero = settings, form, session, say, hero
        self.stopping = threading.Event()       # Town Portal asked to stop
        self.bridge = self.server = self.game = None
        self.bridge_ready, self.server_ready = threading.Event(), threading.Event()
        self.joined, self.saved, self.began = False, 0, time.time()
        self.left = None                # when the player left the game, unless they joined again
        self.over = None                # when the server said that the game is over
        self.finished = False           # that was the end of the campaign
        self.game_over = False          # the server ended the game by itself, with all saved

    def prepare(self, source, mark):
        session = self.session
        copy_save(source, session.before)
        if self.hero:                   # another hero than last time: from here on it is the last one played
            save = heroes.select(Save.read(self.form, session.before), self.hero)
            shutil.rmtree(session.before)
            save.write(session.before)
        play.start(Save.read(self.form, session.before), session.server)
        # The bridge writes the hero next to its tables, so it gets a copy of them.
        tables = session.folder / "tables"
        tables.mkdir()
        self.tables = tables / "tables.pkl"
        self.copy_tables()
        hero = hero_of(self.form, session.before)
        (tables / "hero.json").write_text(json.dumps(hero), encoding="utf-8")
        session.write(source=str(source), ps3_save=mark)
        self.say(f"   {hero['name']}, level {hero['level']}")

    def copy_tables(self):
        """Tables made for RPCS3 lack what the native bridge needs. Add it to a copy, and keep
        that for the next time, named by what it was made from."""
        source = self.settings["tables"]
        mark = hashlib.sha256(source.read_bytes()).hexdigest()[:16]
        kept = self.settings["sessions"] / f"tables-{mark}.pkl"
        shutil.copyfile(kept if kept.exists() else source, self.tables)
        import pickle
        with open(self.tables, "rb") as file:
            if pickle.load(file).get("packets"):
                return
        self.say("   completing the message tables, only this first time (about half a minute)")
        log = self.session.logs / "tables.txt"
        with open(log, "wb") as file:
            done = subprocess.run([sys.executable, str(RESEARCH / "pc_v1" / "packets.py"), "add", str(self.tables)],
                                  stdin=subprocess.DEVNULL, stdout=file, stderr=subprocess.STDOUT,
                                  env=os.environ | {"D3_WORK": str(self.settings["tables"].parent)}, **APART)
        if done.returncode:
            raise Trouble(f"The message tables could not be completed. See {log}")
        part = kept.with_name(kept.name + ".part")
        shutil.copyfile(self.tables, part)
        os.replace(part, kept)

    def from_bridge(self, text):
        if "waiting for the PC game on" in text:
            self.bridge_ready.set()
        elif "LIVE:" in text:
            self.joined, self.left = True, None
            self.say("Your hero is in the game.")
        elif "the game ended" in text or "the PC game is gone:" in text and "the PS3 server is gone" not in text:
            self.left = self.left or time.time()
        elif "left the PS3 server:" in text:
            self.say("The PC game is no longer connected to the PS3 server.")

    def from_server(self, text):
        if re.search(self.settings["ready"], text):
            self.server_ready.set()
        if GAME_OVER in text or FINISHED in text:
            self.over = time.time()
            self.finished = FINISHED in text

    def wait_ready(self, program, ready):
        began = remind = time.monotonic()
        while not ready.wait(0.2):
            if self.stopping.is_set():
                raise KeyboardInterrupt
            for other in (self.bridge, self.server):
                if other:
                    other.check("while starting")
            if time.monotonic() - remind >= REMIND_SECONDS:
                remind = time.monotonic()
                self.say(f"   {program.what} is still starting ({remind - began:.0f} seconds)")

    def start(self):
        settings, logs = self.settings, self.session.logs
        self.say("3. Starting the bridge and the login server", step="login")
        ports = [str(settings[name]) for name in ("game_port", "server_port", "login_port")]
        self.bridge = Program("The bridge", [sys.executable, str(HERE / "run_bridge.py"), str(self.tables),
                                             str(logs / "recording.bin"), *ports], logs / "bridge.txt", self.from_bridge)
        self.wait_ready(self.bridge, self.bridge_ready)

        self.say("4. Starting the PS3 server", step="game")
        values = {name: str(settings[name]) for name in PATHS} | {"session": str(self.session.server)}
        command = [part.format(**values) for part in settings["server"]
                   if part != "{acts}" or settings["acts"].is_dir()]
        warning = missing_acts(settings["acts"])
        if warning:
            self.say(f"   {warning}\n   docs/capture.md says how to make these files.")
        self.server = Program("The PS3 server", command, logs / "server.txt", self.from_server,
                              {"D3_PARAM_SFO": str(settings["parameters"])} if settings["parameters"] else ())
        self.wait_ready(self.server, self.server_ready)

        self.say("5. Starting the PC game", step="client")
        self.swap_preferences("swap_in")
        self.game = Game([part.format(login_port=settings["login_port"]) for part in settings["game"]])
        self.say("\n==================== YOU CAN PLAY NOW ====================\n"
                 "In the PC game, type a made-up email and password, then start a game.\n"
                 "To stop, close the PC game. This window then saves your hero.\n", event="ready",
                 short="In the game, type any made-up email and password, then start a game.")

    def swap_preferences(self, how):
        """The game's settings are not worth stopping for."""
        if self.settings["preferences"]:
            try:
                getattr(Preferences(self.settings["preferences"]), how)()
            except OSError as error:
                self.say(f"   The settings of the two Diablo III games could not be kept apart: {error}")

    def ended_well(self):
        """Whether the server, which has ended, did so because the game was over. At some quest
        steps a game ends when its player leaves. The server then saves, says so and exits with 0.
        A player who leaves while loading was never in the game for the bridge, so either the
        server's word or what the bridge saw is enough."""
        if self.server.process.returncode or self.session.fault.exists():
            return False
        end = time.monotonic() + NOTICE_SECONDS
        while not (ended := self.over or self.joined and self.left) and time.monotonic() < end:
            time.sleep(0.05)
        records = [path.stat().st_mtime for path in self.session.server.glob("saved-*.bin")]
        return bool(ended and records and max(records) >= ended - LEAVING_SECONDS
                    and not (self.session.server / "saved.tmp").exists())

    def watch(self):
        """Until the PC game closes or the server ends the game."""
        playing = True
        while playing:
            if self.stopping.is_set():
                raise KeyboardInterrupt
            playing = self.game.is_open()
            if self.server.ended() and self.ended_well():
                self.game_over = True
                if self.finished:
                    self.say("You have finished the campaign, and the server has saved your hero.\n"
                             "Close the PC game when you have seen the ending.")
                    while self.game.is_open():
                        time.sleep(0.5)
                return
            for program in (self.server, self.bridge):
                program.check("during play")
            if self.session.saves() > self.saved:
                self.saved = self.session.saves()
                self.say(f"The server has saved your hero ({self.saved}).")
                self.update_menu()
            time.sleep(0.5)

    def update_menu(self):
        """Tell the login server what the hero wears and does now, for the PC game's menu."""
        try:
            newest = max(self.session.server.glob("saved-*.bin"))
            hero = shown(self.form.parse(HERO, play.read_record(newest.read_bytes())[0])["digest"])
            part = self.tables.with_name("hero.json.part")
            part.write_text(json.dumps(hero), encoding="utf-8")
            os.replace(part, self.tables.with_name("hero.json"))
        except (OSError, ValueError) as error:      # only the menu is out of date
            self.say(f"   The PC game's menu keeps the hero as before: {error}")

    def stop(self):
        """Stop everything in an order that lets the server save. Returns what went wrong."""
        problems = []
        if self.game and self.game.is_open():
            self.say("Closing the PC game")
            if not self.game.close():
                problems.append("The PC game did not close. Please close it yourself.")
        if self.game and not self.game.is_open():       # else the next start does it
            self.swap_preferences("swap_back")
        if self.server and self.server.ended():
            if self.joined and not self.game_over:
                problems.append("What you did after the server's last save is lost.")
        elif self.server:
            self.say("The PS3 server saves and stops. Please wait.")
            self.server.tell_to_stop(self.settings["quit"].encode() + b"\n")   # the bridge still runs, so the last messages arrive
            if not self.server.wait(SAVE_SECONDS):
                self.server.kill()
                problems.append(f"The PS3 server did not stop within {SAVE_SECONDS} seconds and was ended. "
                                "What you did last may be missing from the save.")
            elif self.server.process.returncode:
                problems.append("The PS3 server ended with an error. What you did last may be missing from "
                                f"the save.{self.server.words()}")
        if self.session.fault.exists():
            problems.append(f"The PS3 server met a fault. Its report is {self.session.fault}")
        if self.session.stall.exists():
            if self.server.process.returncode:
                problems.append(f"The game had frozen. The PS3 server's report is {self.session.stall}")
            else:                       # the report stays when the game goes on
                self.say(f"The game froze for a while, but went on. The PS3 server's report is {self.session.stall}")
        if self.bridge:
            self.bridge.tell_to_stop()
            if not self.bridge.wait(BRIDGE_SECONDS):
                self.bridge.kill()
        if self.game:
            log = Path(self.settings["game"][0]).with_name("D3Debug.txt")
            if log.exists() and log.stat().st_mtime >= self.began:
                shutil.copyfile(log, self.session.logs / log.name)
        return problems


class Say:
    """Text for the window, kept in a file too once there is one."""
    file = None

    def show(self, text, more):
        print(text, flush=True)

    def __call__(self, text, **more):
        self.show(text, more)
        if self.file:
            with open(self.file, "a", encoding="utf-8") as file:
                file.write(f"{time.strftime('%H:%M:%S')} {text}\n")


class Lines(Say):
    """The same for Town Portal, one JSON object a line, like d3sanctuary play."""
    last_problem = None

    def show(self, text, more):
        if text.startswith("PROBLEM: "):
            text = self.last_problem = text.removeprefix("PROBLEM: ")
        step = more.get("step")
        self.line(event=more.get("event") or ("step" if step else "progress"), id=step or "",
                  text=re.sub(r"^\d\. ", "", more.get("short") or text).strip())

    @staticmethod
    def line(**values):
        print(json.dumps({"schema": 1, "command": "play"} | values), flush=True)

    def end(self, code):
        self.line(ok=not code, code="play_failed" if code else "stopped", text=self.last_problem or "")


def go_on(question, answers):
    """Nobody can answer in Town Portal. Going on loses nothing: every file stays in its folder."""
    return answers[0]


def run(settings, from_ps3, say, hero=None, by_line=False):
    answer = go_on if by_line else ask
    kept = " Your PS3 save was not changed." if settings["save"] else ""
    say("1. Checking")
    check(settings)
    try:
        form = Format.from_elf(settings["elf"].read_bytes())
    except ValueError as error:
        raise Trouble(f"{settings['elf']} is not the PS3 game's program this was made for: {error}") from error
    settings["sessions"].mkdir(parents=True, exist_ok=True)
    recover(settings, form, say, answer)
    source, mark = choose(settings, form, from_ps3, say, answer)

    session = new_session(settings)
    say.file = session.logs / "play.txt"
    say(f"2. Copying the save and preparing the hero, in {session.folder}")
    now, problems = Play(settings, form, session, say, hero), []
    if by_line:
        def listen():
            for line in sys.stdin:
                if line.strip() == "stop":
                    break
            now.stopping.set()          # also when Town Portal is gone
        threading.Thread(target=listen, daemon=True).start()
    try:
        now.prepare(source, mark)
        now.start()
        now.watch()
        say("The game has ended." if now.game_over else "The PC game has closed.", event="client_exited")
    except KeyboardInterrupt:
        say("Stopping.")
    except (Trouble, OSError, ValueError) as error:
        say(f"PROBLEM: {error}")
        problems.append(str(error))

    # From here on Ctrl+C must not get in the way of saving.
    before = signal.signal(signal.SIGINT, lambda *_: print("Still saving. Please wait.", flush=True))
    try:
        for problem in now.stop():
            say(f"PROBLEM: {problem}")
            problems.append(problem)
        try:
            count = session.finish(form)
            if count:
                hero = hero_of(form, session.after)
                say(f"Saved: {hero['name']}, level {hero['level']}. The new save is {session.after}\n"
                    f"The next time you go on from there.{kept}")
                if now.finished and now.game_over:
                    say("The server ends the game after the campaign. That is normal, and nothing is lost.\n"
                        "To play on, close this window and start it again.")
                elif now.game_over:
                    say("At this point of the quest, the game ends when you leave it. That is normal, and "
                        "nothing is lost.\nTo play on, close this window and start it again.")
            elif now.joined:
                problems.append("saved nothing")
                say(f"PROBLEM: The server saved nothing, so this time's progress is lost.{kept}")
            else:
                say(f"Nobody played, so there is no new save.{kept}")
        except (OSError, ValueError) as error:
            problems.append(str(error))
            say(f"PROBLEM: The new save could not be written: {error}\n"
                f"What the server saved is still in {session.server}. The next start tries again.")
        if problems:
            say(f"\nThe logs are in {session.logs}")
    finally:
        signal.signal(signal.SIGINT, before)
    return 1 if problems else 0


def main_heroes(options):
    """List, make or delete heroes. Prints one JSON object."""
    try:
        settings = read_settings(options.settings)
        form = Format.from_elf(settings["elf"].read_bytes())
        if options.command == "heroes":
            options.command = None
        else:
            recover(settings, form, lambda *_, **__: None, go_on)
        found = list_heroes(*change_heroes(settings, form, options))
        print(json.dumps({"schema": 1, "command": "heroes", "ok": True, "heroes": found}))
        return 0
    except (Trouble, OSError, ValueError) as error:
        print(json.dumps({"schema": 1, "command": "heroes", "ok": False, "text": str(error)}))
        return 1


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--from-ps3", action="store_true", help="start again from the PS3 save")
    parser.add_argument("--settings", default=HERE / "settings.json")
    parser.add_argument("--hero", metavar="NUMBER", help="the hero to play, as listed by heroes. Else the last one")
    parser.add_argument("--json", action="store_true", help="talk to Town Portal")
    commands = parser.add_subparsers(dest="command")
    commands.add_parser("heroes", help="list the heroes")
    make = commands.add_parser("new", help="make a hero")
    make.add_argument("name")
    make.add_argument("kind", metavar="CLASS", choices=KINDS, help=", ".join(KINDS))
    make.add_argument("--female", action="store_true")
    make.add_argument("--hardcore", action="store_true")
    commands.add_parser("delete", help="delete a hero").add_argument("number")
    options = parser.parse_args(arguments)
    if options.command:
        return main_heroes(options)
    say = Lines() if options.json else Say()
    if options.json:
        code = 1
        try:
            code = run(read_settings(options.settings), options.from_ps3, say, options.hero, True)
        except (Trouble, OSError, ValueError) as error:
            say(f"PROBLEM: {error}")
        say.end(code)
        return code
    try:
        return run(read_settings(options.settings), options.from_ps3, say, options.hero)
    except KeyboardInterrupt:
        say("Stopped before anything was started.")
    except (Trouble, OSError, ValueError) as error:
        say(f"PROBLEM: {error}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
