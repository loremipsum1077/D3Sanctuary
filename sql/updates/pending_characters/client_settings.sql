-- What the PC client asks the login server to keep for an account, as the client
-- sent it: options and key bindings, menu state and the tutorials already shown.
CREATE TABLE client_settings (
    account_id INTEGER NOT NULL,
    kind TEXT NOT NULL,
    data BLOB NOT NULL,
    saved INTEGER NOT NULL,
    PRIMARY KEY (account_id, kind)
);
