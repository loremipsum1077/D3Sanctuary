# Seasons and events

Blizzard's servers switched seasons and events by changing settings that the game itself reads, such as
`OnlineService.Season.Num` or `Perk.CommunityEventEnabled`. The game server keeps those settings, so we switch them
the same way, with no change to the game code and nothing in the client.

`d3sanctuary settings` keeps the chosen values in `settings.json` in the data folder. `d3sanctuary play` hands them to
the game server in `D3_SETTINGS` as `Name=value` pairs, which the server reads exactly as the original read them from
its command line. The server prints each one as `settings: Name=value` in `game.log` and stops if a name is unknown.

Only the settings in [src/play/settings.hpp](../src/play/settings.hpp) can be changed, each within its range:

| Group | Settings |
|---|---|
| season | `season` (season number), `seasonState` (0 not started, 1 running, 2 ended) |
| event | `darkening` (Darkening of Tristram: -1 by the calendar, 0 announced, 1 running), `communityEvent` (turns the buffs below on), `communityEventSeasonOnly` |
| buff | `bonusExperience`, `bonusGold`, `bonusLegendary` (whole percents), `doubleGoblins`, `doubleBountyBags`, `doubleBloodShards`, `doubleRiftKeystones`, `royalGrandeur`, `legacyOfNightmares` |
| theme | Season themes: `triunesWill`, `pandemonium`, `kanaiPowers`, `trialsOfTempests`, `shadowClones`, `fourthCubeSlot`, `etherealItems`, `soulShards`, `swarmRifts`, `sanctifiedItems`, `darkAlchemy`, `paragonCap`, `nestedRifts` |

```sh
d3sanctuary settings --data-dir DIR --set communityEvent=1 --set doubleGoblins=1 --set bonusExperience=100
d3sanctuary settings --data-dir DIR --reset all
```

The buffs reach each player as the game's own community buff, on the server, so the unmodified PC client shows what
the server sends. Which of them work end to end with the PC client is still being checked; see
[status](status/README.md). Seasonal heroes need more: the login server must offer the seasonal choice when creating
a hero, and a seasonal hero's game must be created as seasonal. That is the next step.
