-- One row for each hero. progress is the saved hero definition that the game
-- server writes. The other columns are copies for hero lists and tools.
CREATE TABLE heroes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    name TEXT NOT NULL,
    class_gbid INTEGER NOT NULL,
    hardcore INTEGER NOT NULL DEFAULT 0,
    female INTEGER NOT NULL DEFAULT 0,
    seasonal INTEGER NOT NULL DEFAULT 0,
    solo INTEGER NOT NULL DEFAULT 0,
    level INTEGER NOT NULL DEFAULT 1,
    created INTEGER NOT NULL,
    last_played INTEGER,
    progress BLOB,
    UNIQUE (account_id, name)
);
