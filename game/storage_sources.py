"""The storage inputs of the full link, made without CMake.

They match cmake/EmbedSql.cmake and cmake/FetchSqlite.cmake, which the CMake
targets use. The SQLite release and its hash are only written in the latter."""
import hashlib
import re
import shutil
import urllib.request
import zipfile


def embed_sql(root, output):
    """Write every SQL file into one C++ header, in the order the updates need."""
    body = []
    for database in sorted(path.name for path in (root / "base").iterdir() if path.is_dir()):
        if not re.fullmatch("[a-z_]+", database):
            raise ValueError("Invalid database folder name: " + database)
        for folder, state in ((f"base/{database}", "BASE"), (f"updates/{database}", "UPDATE"),
                              (f"updates/pending_{database}", "PENDING")):
            for path in sorted((root / folder).glob("*.sql"), key=lambda path: path.name):
                text = path.read_bytes().replace(b"\r\n", b"\n")
                if not re.fullmatch("[A-Za-z0-9_.-]+", path.name) or not text.strip() or b')sql"' in text:
                    raise ValueError("Review the SQL file " + path.name)
                body.append(f'    {{"{database}", "{folder}/{path.name}", "{state}", "{hashlib.sha1(text).hexdigest()}",\n'.encode())
                # Compilers limit the length of one string literal, so write short pieces.
                body += [b'     R"sql(' + text[i:i + 4000] + b')sql"\n' for i in range(0, len(text), 4000)]
                body.append(b"    },\n")
    if not body:
        raise ValueError("No SQL files")
    header = b"""// Generated from the sql folder by cmake/EmbedSql.cmake. Do not edit.
#pragma once
namespace sanctuary::storage {
struct SqlFile {
    const char* database;
    const char* name;
    const char* state;
    const char* hash;
    const char* text;
};
inline constexpr SqlFile sql_files[] = {
""" + b"".join(body) + b"""};
}  // namespace sanctuary::storage
"""
    if not output.is_file() or output.read_bytes().replace(b"\r\n", b"\n") != header:
        output.write_bytes(header)


def fetch_sqlite(recipe, dest):
    """Get the pinned SQLite once. Return the folder of sqlite3.c."""
    text = recipe.read_text(encoding="utf-8")
    url, digest = (re.search(rf'set\(SANCTUARY_SQLITE_{name} "([^"]+)"\)', text)[1] for name in ("URL", "SHA3_256"))
    name = url.rpartition("/")[2]
    folder, archive = dest / name.removesuffix(".zip"), dest / name
    stamp = folder / ".sha3-256"
    if (folder / "sqlite3.c").is_file() and stamp.is_file() and stamp.read_text() == digest:
        return folder
    dest.mkdir(parents=True, exist_ok=True)
    try:
        with urllib.request.urlopen(url, timeout=60) as answer, archive.open("wb") as file:
            shutil.copyfileobj(answer, file)
        if hashlib.sha3_256(archive.read_bytes()).hexdigest() != digest:
            raise ValueError("The SQLite download does not match its expected hash")
        shutil.rmtree(folder, ignore_errors=True)
        with zipfile.ZipFile(archive) as content:
            content.extractall(dest)
    finally:
        archive.unlink(missing_ok=True)
    stamp.write_text(digest)
    return folder
