-- Leaderboard scores that the client posts after a Greater Rift or Challenge
-- Rift, the best one per account and board. Kept on this computer only.
CREATE TABLE leaderboard_scores (
    account_id INTEGER NOT NULL,
    leaderboard_id INTEGER NOT NULL,
    scope_id INTEGER NOT NULL,
    partition_id INTEGER NOT NULL,
    score INTEGER NOT NULL,
    timestamp INTEGER NOT NULL,
    metadata BLOB,
    PRIMARY KEY (account_id, leaderboard_id, scope_id, partition_id)
);
