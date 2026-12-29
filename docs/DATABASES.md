# Databases

The servers keep accounts and heroes in SQLite files, built from SQL kept in git, like
[LocalExile](https://github.com/LocalExile/LocalExile/blob/main/Agents/docs/dev/databases.md) and the
TrinityCore family. The files are created and brought up to date by the servers that open them.

## The files

Every database is a file in the server's data folder: the `--data-dir` of the management CLI, which is
`D3_DATA_DIR` for the login server and the game server. That folder is private local storage. Never
commit it or point it at a game installation.

| File | Holds | Opened by |
|---|---|---|
| `auth.db` | local accounts, friends and friend requests | login server, game server, CLI backups |
| `characters.db` | heroes, each hero's saved progress, each account's shared progress, leaderboard scores | login server, game server, CLI backups |

There is no database of game data. Our rules forbid committing anything from the game, so the server
reads the player's own copy instead.

### Tables

- `accounts`: one row per local account. `password` is empty or a salted PBKDF2-SHA256 hash
  (`pbkdf2-sha256$<iterations>$<salt>$<hash>`). The web login page picks the account by name. With an
  empty name, or a name that has no account yet, it uses the first account, created as `Local`, unless
  the login server runs with `--require-accounts`; then only a known account with the right password
  gets in. Create and change accounts with `d3sanctuary account` ([management](MANAGEMENT.md)).
- `heroes`: one row per hero. `progress` is the saved hero definition that the game server writes, kept
  as written. The other columns (name, class, flags, level, times) are copies for hero lists and tools.
  `level` is read from the digest inside `progress` on every save.
- `account_saves`: the saved account definition for an account, separately for normal (`hardcore = 0`)
  and hardcore heroes, and for seasonal (`seasonal = 1`) and non-seasonal ones. The game server writes it in the same transaction as the hero, so a crash can
  never keep one without the other.
- `client_settings`: what the PC client asks the login server to keep for an account, as the client sent it:
  menu state (`account`), options and key bindings (`preferences`) and tutorials already shown (`tutorials`).
- `updates`: which SQL files have run, below.

Several processes share the files. They open them in WAL mode with a busy timeout, and every write is
one `BEGIN IMMEDIATE` transaction.

## SQL in git

```
sql/
  base/<db>/<table>.sql                       schema only: CREATE TABLE and CREATE INDEX, never rows
  updates/<db>/YYYY_MM_DD_HHMMSS_<name>.sql   merged changes, data and schema, applied in name order
  updates/pending_<db>/<any name>.sql         a pull request's changes, before the merge renames them
```

A change to a database is a new file in `sql/updates/pending_<db>/`. Pending files run in name order,
so a leading number (`1_x.sql`, `2_y.sql`) orders several. When a pull request is merged, run
`python tools/check_sql.py sql --promote`, which renames each pending file to a dated update after
every merged one and drops the leading number. A merged file never changes and nothing is squashed into
`base/`: a fix is another update. `base/` changes only when a table is added.

The build writes every SQL file into the generated header `sql_files.hpp` (`cmake/EmbedSql.cmake`), so
no server needs a `sql` folder at run time.

`tools/check_sql.py`, run by `ctest`, refuses:

- names other than letters, digits, `_`, `.` and `-`, and text that is not ASCII,
- anything but `CREATE TABLE` and `CREATE INDEX` in `base/`,
- merged updates without the date in their name,
- `ATTACH`, `DETACH`, `VACUUM`, `PRAGMA` and `load_extension` anywhere,
- in `auth` and `characters`, a `DROP`, or a `DELETE` or `UPDATE` without `WHERE`, unless the file holds
  the line `-- check-sql: destructive`.

## The updater

`sanctuary::storage::update` (`src/storage/storage.hpp`) runs in each process when it opens a
database: the files of `base/<db>/`, then `updates/<db>/`, then `updates/pending_<db>/`. Each file runs
once, in its own transaction under the write lock, and is recorded in the database's `updates` table
(name, SHA-1 of the text with LF line ends, state `BASE`, `UPDATE` or `PENDING`, time, milliseconds).
A file is checked again under the lock, so when two servers start together it still runs once.

- A file that fails is rolled back and the server does not start.
- A recorded file whose text changed stops the server: put it back and add a new update. While a file
  is still pending, delete its row from `updates`, or the database, to run it again.
- A file with a recorded file's text under a new name, whose old file is gone, is the merge's rename:
  only its record is renamed.

## Backups

`d3sanctuary backup --data-dir DIR` copies both databases into `DIR/backups/<UTC time>/` with SQLite's
online backup, which gives a consistent copy even while the servers run.
`d3sanctuary restore --data-dir DIR --backup NAME` checks the backup, keeps the current saves as
`<time>-before-restore`, then replaces them. It refuses while a server has the saves open: each server
holds a lock in `DIR/in-use/` for as long as it runs. See the [launcher contract](MANAGEMENT.md#launcher-contract).

## SQLite itself

The build downloads the SQLite amalgamation (version in `cmake/FetchSqlite.cmake`) from sqlite.org,
checks its SHA3-256 and keeps it in the build folder. It is never committed. Without internet access,
set `SANCTUARY_SQLITE_DIR` to a folder holding `sqlite3.c` and `sqlite3.h` of the same release. SQLite is
in the public domain. The full-link game server builds the same pieces in
`game/link_full.py`.
