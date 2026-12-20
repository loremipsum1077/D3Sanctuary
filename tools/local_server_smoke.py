"""Run the optional full server and report a privacy-safe local smoke result."""

import argparse
import os
import re
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = ROOT / "build/desktop/full/d3_full_server.exe"
PRIVATE_OVERRIDES = (
    "D3_STUB_SKIP", "D3_REPLACE", "D3_EXPORT_LIST", "D3_EXPORT_FOLDER",
    "D3_WRITE_LAYOUTS", "D3_WRITE_MESSAGES", "D3_GUEST_VISITS",
)


def passed(output: str, returncode: int) -> bool:
    """The host's own assertions must finish and both guest departure modes must run."""
    if returncode != 0 or not re.search(r"^full: passed\s*$", output, re.MULTILINE):
        return False
    leaves = re.findall(r"^guest: left asked=([01]) messages=(\d+) kinds=(\d+) saves=(\d+)\s*$",
                        output, re.MULTILINE)
    if len(leaves) != 2 or [row[0] for row in leaves] != ["1", "0"]:
        return False
    return all(int(messages) > 0 and int(kinds) > 0 and int(saves) > 0
               for _, messages, kinds, saves in leaves)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE,
                        help="full server executable from link_server.py --full")
    parser.add_argument("--data", type=Path,
                        help="private console game data directory; defaults to D3_GAME_DATA")
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    data = args.data or (Path(os.environ["D3_GAME_DATA"]) if os.getenv("D3_GAME_DATA") else None)
    if not args.exe.is_file() or data is None or not (data / "CPKs").is_dir() or args.timeout < 1:
        print("server_smoke: prerequisites_missing")
        return 2

    # The full host can export private definitions or skip unfinished code via
    # inherited environment variables. Keep the smoke run on its normal path.
    environment = os.environ.copy()
    for name in PRIVATE_OVERRIDES:
        environment.pop(name, None)
    environment.pop("D3_GAME_DATA", None)
    try:
        result = subprocess.run(
            [str(args.exe.resolve()), str(data.resolve())], cwd=args.exe.resolve().parent,
            env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, errors="replace", timeout=args.timeout, check=False,
        )
    except subprocess.TimeoutExpired:
        print("server_smoke: timeout")
        return 1
    except OSError:
        print("server_smoke: launch_failed")
        return 1
    if not passed(result.stdout, result.returncode):
        print("server_smoke: failed (run the executable directly for diagnostics)")
        return 1
    print("server_smoke: passed (world, movement, logout, reconnect, shutdown)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
