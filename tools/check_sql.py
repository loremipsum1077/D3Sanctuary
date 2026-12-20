"""Check the SQL files that every player's server runs at its next start.

    python tools/check_sql.py sql            check every file
    python tools/check_sql.py sql --promote  rename pending files to dated updates

Rules (docs/DATABASES.md):
- Files are ASCII and named with letters, digits, '_', '.' and '-'.
- base/<db>/ holds only CREATE TABLE and CREATE INDEX statements.
- Merged updates in updates/<db>/ are named YYYY_MM_DD_HHMMSS_<name>.sql.
- No file uses ATTACH, DETACH, VACUUM, PRAGMA or load_extension.
- In auth and characters, which hold players' saves, an update may not DROP, or
  DELETE or UPDATE without WHERE, unless it holds the line
  "-- check-sql: destructive".
"""
import argparse
from datetime import datetime, timezone
from pathlib import Path
import re
import sys

PLAYER_DATABASES = {"auth", "characters"}
NAME = re.compile(r"^[A-Za-z0-9_.-]+\.sql$")
DATABASE = re.compile(r"^[a-z_]+$")
MERGED = re.compile(r"^\d{4}_\d{2}_\d{2}_\d{6}_[A-Za-z0-9_.-]+\.sql$")
FORBIDDEN = re.compile(r"\b(ATTACH|DETACH|VACUUM|PRAGMA|load_extension)\b", re.IGNORECASE)
BASE_ONLY = re.compile(r"^CREATE\s+(TABLE|(UNIQUE\s+)?INDEX)\b", re.IGNORECASE)
DESTRUCTIVE_MARK = "-- check-sql: destructive"


def strip(text):
    """The statements without comments or string contents."""
    text = re.sub(r"'(?:[^']|'')*'", "''", text)
    text = re.sub(r"--[^\n]*", "", text)
    return re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)


def statements(text):
    return [part.strip() for part in strip(text).split(";") if part.strip()]


def destructive(statement):
    words = statement.split(None, 1)
    first = words[0].upper() if words else ""
    if first == "DROP":
        return True
    if first in ("DELETE", "UPDATE"):
        return not re.search(r"\bWHERE\b", statement, re.IGNORECASE)
    return False


def check_file(path, kind, database):
    problems = []
    name = path.name
    if not NAME.match(name):
        problems.append("the name may only use letters, digits, '_', '.' and '-'")
    data = path.read_bytes()
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        return problems + ["the file is not ASCII"]
    if not text.strip():
        problems.append("the file is empty")
    if ')sql"' in text:
        problems.append('the file contains the text )sql"')
    if kind == "updates" and not MERGED.match(name):
        problems.append("a merged update is named YYYY_MM_DD_HHMMSS_<name>.sql")
    for statement in statements(text):
        if FORBIDDEN.search(statement):
            problems.append("ATTACH, DETACH, VACUUM, PRAGMA and load_extension are not allowed")
        if kind == "base" and not BASE_ONLY.match(statement):
            problems.append("base files hold only CREATE TABLE and CREATE INDEX")
        if (kind != "base" and database in PLAYER_DATABASES and destructive(statement)
                and DESTRUCTIVE_MARK not in text):
            problems.append(f"a destructive statement in a player database needs the line '{DESTRUCTIVE_MARK}'")
    return sorted(set(problems))


def files(root):
    """Yield (path, kind, database) for every file below the sql folder."""
    base = root / "base"
    databases = sorted(path.name for path in base.iterdir() if path.is_dir()) if base.is_dir() else []
    for path in sorted(root.rglob("*")):
        if path.is_dir():
            continue
        parts = path.relative_to(root).parts
        if parts[0] == "README.md":
            continue
        if len(parts) == 3 and parts[0] == "base":
            yield path, "base", parts[1]
        elif len(parts) == 3 and parts[0] == "updates" and parts[1].startswith("pending_"):
            yield path, "pending", parts[1][len("pending_"):]
        elif len(parts) == 3 and parts[0] == "updates":
            yield path, "updates", parts[1]
        else:
            yield path, "unknown", ""
    for name in databases:
        if not DATABASE.match(name):
            yield base / name, "unknown", ""


def check(root):
    problems = []
    databases = {path.name for path in (root / "base").iterdir() if path.is_dir()} if (root / "base").is_dir() else set()
    if not databases:
        problems.append(f"{root}: no databases below base")
    for path, kind, database in files(root):
        where = path.relative_to(root).as_posix()
        if kind == "unknown":
            problems.append(f"{where}: not in base/<db>, updates/<db> or updates/pending_<db>")
            continue
        if database not in databases:
            problems.append(f"{where}: no base folder for the database '{database}'")
        if path.suffix != ".sql":
            problems.append(f"{where}: only .sql files belong here")
            continue
        problems.extend(f"{where}: {problem}" for problem in check_file(path, kind, database))
    return problems


def promote(root, now=None):
    """Rename pending files to dated updates, in their order. Returns the new paths."""
    stamp = (now or datetime.now(timezone.utc)).strftime("%Y_%m_%d_%H%M%S")
    moved = []
    for folder in sorted((root / "updates").glob("pending_*")):
        target = root / "updates" / folder.name[len("pending_"):]
        target.mkdir(parents=True, exist_ok=True)
        for index, path in enumerate(sorted(folder.glob("*.sql"))):
            name = re.sub(r"^\d+_", "", path.name)  # The leading number only orders pending files.
            destination = target / f"{stamp}_{index:02d}_{name}"
            path.rename(destination)
            moved.append(destination)
    return moved


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sql", type=Path)
    parser.add_argument("--promote", action="store_true", help="rename pending files to dated updates first")
    args = parser.parse_args()
    if args.promote:
        for path in promote(args.sql):
            print(f"promoted {path.relative_to(args.sql).as_posix()}")
    problems = check(args.sql)
    for problem in problems:
        print(problem)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
