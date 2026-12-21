-- Seasonal heroes share their own account progress (paragon, stash, crafters),
-- apart from non-seasonal heroes, as the game keeps one partition per mode.
-- check-sql: destructive (the old table is copied in full before it is dropped)
CREATE TABLE account_saves_new (
    account_id INTEGER NOT NULL,
    hardcore INTEGER NOT NULL,
    seasonal INTEGER NOT NULL DEFAULT 0,
    data BLOB NOT NULL,
    saved INTEGER NOT NULL,
    PRIMARY KEY (account_id, hardcore, seasonal)
);
INSERT INTO account_saves_new (account_id, hardcore, seasonal, data, saved)
    SELECT account_id, hardcore, 0, data, saved FROM account_saves;
DROP TABLE account_saves;
ALTER TABLE account_saves_new RENAME TO account_saves;
