-- Progress shared by an account's heroes, kept apart for normal and hardcore
-- heroes: the saved account definition that the game server writes.
CREATE TABLE account_saves (
    account_id INTEGER NOT NULL,
    hardcore INTEGER NOT NULL,
    data BLOB NOT NULL,
    saved INTEGER NOT NULL,
    PRIMARY KEY (account_id, hardcore)
);
