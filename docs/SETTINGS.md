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
| event | `darkening` (Darkening of Tristram: -1 by the calendar, 0 announced, 1 running; its portal is in the centre of the Old Ruins in Adventure Mode), `anniversaryBuff` (the anniversary experience and magic find buff), `communityEvent` (turns the buffs below on), `communityEventSeasonOnly` |
| buff | `bonusExperience`, `bonusGold`, `bonusLegendary` (whole percents), `doubleGoblins`, `doubleBountyBags`, `doubleBloodShards`, `doubleRiftKeystones`, `royalGrandeur`, `legacyOfNightmares` |
| theme | Season themes: `triunesWill`, `pandemonium`, `kanaiPowers`, `trialsOfTempests`, `shadowClones`, `fourthCubeSlot`, `etherealItems`, `soulShards`, `swarmRifts`, `sanctifiedItems`, `darkAlchemy`, `paragonCap`, `nestedRifts` |

```sh
d3sanctuary settings --data-dir DIR --set communityEvent=1 --set doubleGoblins=1 --set bonusExperience=100
d3sanctuary settings --data-dir DIR --reset all
```

The buffs reach each player as the game's own community buff, on the server, so the unmodified PC client shows what
the server sends. Which of them work end to end with the PC client is still being checked; see
[status](status/README.md).

## Seasonal heroes

The login server sends the season settings to the client at login (`synced_vars`). With `seasonState=1` it also
marks the running season (`season`) on the account, so hero creation can
offer a seasonal hero. A seasonal hero's game is created as a seasonal game, and seasonal heroes share their own
account progress (paragon, stash, crafters), apart from non-seasonal heroes, as on Blizzard's servers. Seasonal and
non-seasonal heroes cannot play in the same game, like hardcore and normal heroes. `D3_SYNTHETIC_SEASONAL=1` makes the
game server's synthetic check heroes seasonal, to check a seasonal game without a client.
