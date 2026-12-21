-- Account passwords, for players who join from another PC. Only a salted
-- PBKDF2 hash is kept (src/storage/accounts.hpp). NULL means no password.
ALTER TABLE accounts ADD COLUMN password TEXT;
