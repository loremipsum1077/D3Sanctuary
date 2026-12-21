# More than one player

## Works

- Accounts with passwords. The web login page picks the account, and each connection plays as it
  (`d3sanctuary account`, `--require-accounts`).
- Up to four heroes in one game: the game server seats each client's hero in a party slot, saves every
  hero to its own row and ends the game when the last player leaves. The synthetic run checks two
  guests in one game, seeing each other (the test PC, Switch 2.7.7 data).
- The gateway gives each hero its owner's account number from the saves.

## Partly working

- The login server opens a party with the player as leader, and every player's Start Game goes to the
  one game of the game server.
- Not yet tried with two PC clients at once.

## Not working yet

- Another computer joining: every server listens on 127.0.0.1 only, and the client guard allows
  loopback only.
- More than one game at a time: the Switch code allows one game per process (`SGameManager::MAX_SGAMES`
  is 1), so separate games need one game server process each.
