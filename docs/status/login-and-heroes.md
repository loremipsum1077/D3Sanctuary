# Login, accounts and heroes

## Works

- Local login of the PC client through the login server and the local web challenge ([bgs](../../bgs/README.md)).
- Logging in again after a logout or a wrong password. The login server closes the old connection when the client asks.
- Hero creation, the hero list with saved level and equipment, and hero selection.
- Up to 15 heroes for an account.
- Achievements: the screen shows points and progress, which count while playing. The definitions come from the player's own Switch data. The message when one is earned has not been seen yet. Normal, Hardcore and seasonal heroes each keep their own progress.
- The Season Journey of a seasonal hero, with its goals and rewards. No chapter has been completed yet.
- Wings, pets, pennants and portrait frames that can no longer be earned (other games, Collector's Editions, BlizzCon, one-time events, Seasons 3 and 4) are in every hero's Collection. All others stay to be earned.
- Start Game opens a local match and hands the client to the game server.

## Partly working

- Accounts are stored in `auth.db`, but the login screen cannot choose one: every login uses the first account.
- Any e-mail and password are accepted and discarded.

## Not working yet

- Choosing, creating or protecting local accounts.
- Deleting or renaming heroes.
