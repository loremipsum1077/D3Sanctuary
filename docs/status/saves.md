# Saves and databases

## Works

- Accounts in `auth.db` and heroes in `characters.db`, created and updated from `sql/` by every server ([DATABASES](../DATABASES.md)).
- A hero's progress and its account's shared progress are saved together in one transaction, once a minute and when the client leaves.
- Consistent backups while the servers run, and restore once they have stopped.
- Checked in game on the test PC: a new hero reached level 2, and came back with its level, quest step, skills and weapon after the client and all servers restarted.

## Partly working

- Restore, hardcore heroes and several heroes have only synthetic tests so far.
- The saved hero and account definitions are stored as the game server writes them. Their fields have not been compared with what the PC client expects.

## Not working yet

- The saves as tables (inventory, stash, skills), which tools could read and edit.
