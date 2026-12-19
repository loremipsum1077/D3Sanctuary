# Phase 1 — Retail PC compatibility

**Decision**  Keep the retail adapter on hold. The reviewed material establishes a Blizzard-hosted play path. It leaves two independent requirements unresolved. Can the client select a local game endpoint? Can it establish an authorized session for that endpoint? A region selector alone cannot answer either question.

## Evidence

| Step | Published evidence | What remains unknown |
|---|---|---|
| Startup | [Battle.net product requirements](https://kr.shop.battle.net/en-us/product/diablo-iii-eternal-collection) list internet access, a Battle.net account and the desktop app. | Whether an authorized local development mode exists for the target build. |
| Endpoint | [Global Play in patch 1.0.4](https://news.blizzard.com/en-us/article/7029347/patch-1-0-4-now-live) describes regional login and patch parity. | Whether a player can specify a local host and port. |
| Discovery | [Patch 1.0.8](https://news.blizzard.com/en-gb/article/10039209/patch-1-0-8-now-live) describes public game search and matchmaking tags. | Whether a private worker can participate in a supported discovery or direct join flow. |
| Handoff | [Blizzard developer overview](https://news.blizzard.com/en-us/article/15318054/attention-web-developers) describes website sign-in and game data APIs. | No game-session creation or worker handoff interface was identified in that overview. |

The patch notes are historical evidence. They do not establish the current retail protocol. No client was launched or connected. The local application folder contained only the browser helper and no recognized game installation. The console build number cannot fill this gap.

## Reproduce the build check

From the repository root, point the checker at a single game installation directory. Keep its path out of tracked files.

```sh
python3 tools/client_build.py "$D3_INSTALL"
python3 -m unittest discover -s tools
```

The checker looks for a Windows game executable or macOS game bundle marker, then reads the local .build.info manifest. It returns a candidate only when the active rows agree on a four-part version. It never runs the game or contacts a service. Missing markers, unsupported metadata and ambiguous versions return exit code 1. Confirm the candidate against the launcher before recording it. A stale manifest can describe a different build.

## Conditions for a retail test

1. Record the platform and complete version confirmed in the launcher.
2. Cite a supported local endpoint setting and a permitted development session mechanism for that build. Identify who selects the game worker and which component admits the guest.
3. Only with both prerequisites, use an isolated loopback worker. Record the last successful step from endpoint selection, session accepted, world loaded and movement acknowledged. Keep logs, identifiers and payloads private.

Until then, use the synthetic peer to test worker admission and replication independently. Keep its results in a separate row of the [plan](PLAN.md).
