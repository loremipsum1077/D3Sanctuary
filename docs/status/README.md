# Status

Where the server stands with the only supported pair: the Windows PC client **2.8.0.99920** with the game
logic and data of the Nintendo Switch **2.7.7** release ([NSDiablo3Decomp](https://github.com/loremipsum1077/NSDiablo3Decomp)).
Other client builds and other data are not supported.
What to build next is in the [plan](../PLAN.md).

The status is split into one file per area, so that pull requests in different areas don't edit the same
lines. Each file has the same three sections: Works (checked with the real PC client), Partly working, and
Not working yet.

| Area | Status |
|---|---|
| Setup, tooling and tests | [setup-and-tooling.md](setup-and-tooling.md) |
| Login, accounts and heroes | [login-and-heroes.md](login-and-heroes.md) |
| Saves and databases | [saves.md](saves.md) |
| World and movement | [world.md](world.md) |
| Skills and combat | [combat.md](combat.md) |
| Items, loot and vendors | [items.md](items.md) |
| Quests and NPCs | [quests-and-npcs.md](quests-and-npcs.md) |
| More than one player | [multiplayer.md](multiplayer.md) |

## Editing the status

Update the area's file in the same pull request as any change that makes something work, or that finds
something broken.

- Put the entry in its area's file, in the section for its state. Never add notes to this index.
- When a feature changes state, move its existing entry instead of adding a dated note about it.
- Keep an entry to one line: what works and where its doc is. Mechanics go in the doc, evidence in the
  pull request.
- Don't add "last updated" dates or totals that every pull request would change.
- A new area gets its own file and a row in the table above.
