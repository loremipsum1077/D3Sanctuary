-- Friends between local accounts, and friend requests that wait for an answer.
-- A friendship is kept as two rows, one for each side.
CREATE TABLE friends (
    account_id INTEGER NOT NULL REFERENCES accounts (id) ON DELETE CASCADE,
    friend_id INTEGER NOT NULL REFERENCES accounts (id) ON DELETE CASCADE,
    created INTEGER NOT NULL,
    PRIMARY KEY (account_id, friend_id)
);

CREATE TABLE friend_requests (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    inviter_id INTEGER NOT NULL REFERENCES accounts (id) ON DELETE CASCADE,
    invitee_id INTEGER NOT NULL REFERENCES accounts (id) ON DELETE CASCADE,
    created INTEGER NOT NULL,
    UNIQUE (inviter_id, invitee_id)
);
