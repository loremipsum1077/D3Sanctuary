# Login, accounts and heroes

## Works

- Local login of the PC client through the login server and the local web challenge ([bgs](../../bgs/README.md)).
- Logging in again after a logout or a wrong password. The login server closes the old connection when the client asks.
- Hero creation, the hero list with saved level and equipment, and hero selection.
- Start Game opens a local match and hands the client to the game server.

## Partly working

- Accounts are stored in `auth.db`, but the login screen cannot choose one: every login uses the first account.
- Any e-mail and password are accepted and discarded.

## Not working yet

- Choosing, creating or protecting local accounts.
- Deleting or renaming heroes.
