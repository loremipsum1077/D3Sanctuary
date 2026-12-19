"""Black-box checks for the launcher contract, using only scratch state."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

EXE = sys.argv.pop(1)


class Management(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name) / "Portal \u2603"

    def check(self, line, command, code, rc):
        self.assertNotIn("Portal", line)
        event = json.loads(line)
        self.assertEqual(event["schema"], 1)
        self.assertEqual(event["command"], command)
        self.assertEqual(event["code"], code)
        self.assertIs(event["ok"], rc == 0)
        self.assertIs(event["playable"], False)
        if command == "doctor":
            self.assertEqual(event["capabilities"], {
                "synthetic": True, "retail": False, "nsd3recomp": False, "saves": False})
        return event["state"]

    def call(self, command, code, rc=0, *args):
        result = subprocess.run(
            [EXE, command, "--json", "--data-dir", self.root, *args],
            capture_output=True, text=True, timeout=6)
        self.assertEqual(result.returncode, rc, result.stdout)
        self.assertEqual(result.stderr, "")
        return self.check(result.stdout, command, code, rc)

    def start(self):
        process = subprocess.Popen(
            [EXE, "start", "--synthetic", "--json", "--data-dir", self.root],
            stdout=subprocess.PIPE, text=True)

        def cleanup():
            if process.poll() is None:
                process.kill()
            process.wait(timeout=5)
            process.stdout.close()

        self.addCleanup(cleanup)
        self.assertEqual(self.check(process.stdout.readline(), "start", "started", 0),
                         "synthetic")
        return process

    def test_simulate(self):
        outputs = []
        for _ in range(2):
            run = subprocess.run([EXE, "simulate", "--json"], check=True,
                                 capture_output=True, text=True, timeout=5)
            outputs.append(run.stdout)
            state = self.check(run.stdout, "simulate", "simulation_complete", 0)
            self.assertEqual(state, "stopped")
            result = json.loads(run.stdout)
            self.assertEqual((result["ticks"], result["players"], result["moves"],
                              result["finalCell"]), (120, 0, 4, [5, 1]))
        self.assertEqual(*outputs)
        self.call("simulate", "invalid_arguments", 2)
        self.assertFalse(self.root.exists())

    def test_walk(self):
        run = subprocess.run([EXE, "simulate", "--walk", "--json"], check=True,
                             capture_output=True, text=True, timeout=5)
        self.assertEqual(self.check(run.stdout, "simulate", "simulation_complete", 0),
                         "stopped")
        result = json.loads(run.stdout)
        self.assertEqual((result["ticks"], result["players"], result["moves"],
                          result["rejected"], result["finalCell"]), (120, 1, 7, 5, [3, 0]))
        self.call("setup", "invalid_arguments", 2, "--walk")

    def test_setup(self):
        self.call("doctor", "setup_required", 3)
        self.assertFalse(self.root.exists())
        self.call("setup", "configured")
        self.call("setup", "configured")
        self.assertEqual(self.call("doctor", "stopped"), "stopped")
        self.call("start", "runtime_unavailable", 3)
        for command in ("backup", "restore"):
            self.call(command, "saves_unavailable", 3)
        self.call("status", "invalid_arguments", 2, "--synthetic")
        self.root = self.root / "management-v1"
        self.call("setup", "storage_error", 5)

    def test_lifecycle(self):
        self.call("setup", "configured")
        process = self.start()
        self.assertEqual(self.call("status", "running"), "synthetic")
        self.call("start", "already_running", 4, "--synthetic")
        first = self.root
        self.root = first.parent / "second"
        self.call("setup", "configured")
        self.call("stop", "stopped")
        self.root = first
        self.call("doctor", "running")
        self.call("stop", "stopped")
        self.assertEqual(process.wait(timeout=5), 0)
        self.check(process.stdout.read(), "start", "stopped", 0)
        self.call("stop", "stopped")

    def test_crash(self):
        self.call("setup", "configured")
        process = self.start()
        process.kill()
        process.wait(timeout=5)
        self.call("status", "stopped")
        (self.root / "stop.request").touch()
        self.start()
        self.call("status", "running")
        self.call("stop", "stopped")


if __name__ == "__main__":
    unittest.main()
