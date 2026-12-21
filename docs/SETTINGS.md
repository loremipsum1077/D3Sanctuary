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

## Challenge Rifts

Challenge Rifts need challenge files, which this project does not include. Blizzard's servers handed out one
challenge a week as `challengerift_<n>.dat` (a `WeeklyChallengeData`: the rift, and the hero and account to play
it with). Put your own copies in `rift_data` in the data folder:

```
<data folder>/rift_data/challengerift_00.dat
<data folder>/rift_data/challengerift_01.dat
...
```

- With at least one valid file, the login server unlocks the Challenge Rift tab (`completed_solo_rift` in the
  account digest) and sends `ChallengeRift.ChallengeRiftEnabled=1` and `ChallengeRift.ChallengeNumber` to the client.
  Without files it sends `ChallengeRift.ChallengeRiftEnabled=0`.
- Each week (from Monday 00:00 UTC) plays the next distinct file in number order. Identical copies count once, and
  files that are not challenge data are skipped. The challenge number counts the weeks since 5 January 2026, so every
  week has a new number and a new reward.
- `challengerift_config.dat` is not needed. The server sets the challenge number and its end, a week from Monday.
- The client's hero data request (custom message 32) is answered with the file's hero and the time to beat. When
  the client starts the challenge, the login server names the file in the game request. The game server then plays
  that rift, with the borrowed hero and account, and keeps nothing of the hero afterwards. The score goes to the local
  leaderboards (docs/PLAY.md).
