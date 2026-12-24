"""Folders: the two programs and the generated tables live outside the repo."""
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WORK = os.environ.get("D3_WORK", "")
if not WORK:
    raise SystemExit("set D3_WORK to a private folder holding pc.exe and ps3.elf")
WORK = WORK.rstrip("/\\") + "/"
sys.path[:0] = [str(HERE), str(HERE.parent.parent / "tools")]
