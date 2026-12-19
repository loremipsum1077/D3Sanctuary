# Phase 1 — Retail PC compatibility

**Decision**  Target Windows retail **2.8.0.99920** for the first local adapter. Use a personal installation and separate scratch data. Track actual connectivity separately. The reviewed material establishes a Blizzard-hosted play path. It leaves two independent requirements unresolved. Can the client select a local game endpoint? Can it establish an authorized session for that endpoint? A region selector alone cannot answer either question.

## Live desktop targets

Track the latest production releases of Windows and macOS separately. Exclude PTR and console releases. On 2026-12-18 the [Blizzard d3 manifest](https://us.version.battle.net/v2/products/d3/versions) at sequence 2938946 listed **2.8.0.99920** for US, EU, KR and TW. [BlizzTrack](https://www.blizztrack.com/view/d3) corroborated the product build. The feed distinguishes regions but has no OS column. Treat this as a shared target pending independent launcher checks on each platform.

| Platform | Product target | Installed version | Local join |
|---|---|---|---|
| Windows | 2.8.0.99920 | 2.8.0.99920 (manifest and executable, launcher pending) | Untested |
| macOS | 2.8.0.99920 | Unverified | Untested |

Refresh before testing. Compare the intended region with the local report and launcher. If a rollout splits regions or platforms, keep separate results for each version. Check message layouts and world data independently for each desktop release. The Decomp baseline is console 2.7.7.

```sh
curl -fsS https://us.version.battle.net/v2/products/d3/versions | python3 tools/retail_version.py
```

## Evidence

| Step | Published evidence | What remains unknown |
|---|---|---|
| Startup | [Battle.net product requirements](https://kr.shop.battle.net/en-us/product/diablo-iii-eternal-collection) list internet access, a Battle.net account and the desktop app. | Whether an authorized local development mode exists for the target build. |
| Endpoint | [Global Play in patch 1.0.4](https://news.blizzard.com/en-us/article/7029347/patch-1-0-4-now-live) describes regional login and patch parity. | Whether a player can specify a local host and port. |
| Discovery | [Patch 1.0.8](https://news.blizzard.com/en-gb/article/10039209/patch-1-0-8-now-live) describes public game search and matchmaking tags. | Whether a private server can participate in a supported discovery or direct join flow. |
| Handoff | [Blizzard developer overview](https://news.blizzard.com/en-us/article/15318054/attention-web-developers) describes website sign-in and game data APIs. | No game-session creation or server handoff interface was identified in that overview. |

The patch notes are historical evidence. They do not establish the current retail protocol.

## Local Windows check and comparison

On 2026-12-18 the active installation manifest and the 64-bit executable's file version both indicated 2.8.0.99920. The launcher display remains unchecked. No client was launched, no connection was attempted and no settings were changed.

[Blizzless](https://github.com/blizzless/blizzless-diiis) documents **2.7.4.84161** and uses the [AGPL-3.0 license](https://github.com/blizzless/blizzless-diiis/blob/master/LICENSE). Use it for architectural reference only. Keep its implementation and artifacts out of D3Sanctuary. Verify all protocol assumptions separately for 2.8.0.99920. Keep local certificates and client patches outside the repository.

## Reproduce the build check

From the repository root, point the checker at a single game installation directory. Keep its path out of tracked files.

```sh
python3 tools/client_build.py "$D3_INSTALL"
python3 -m unittest discover -s tools
```

The checker looks for a Windows game executable or macOS game bundle marker, then reads the local .build.info manifest. It returns a candidate only when the active rows agree on a four-part version. It never runs the game or contacts a service. Missing markers, unsupported metadata and ambiguous versions return exit code 1. Confirm the candidate against the launcher before recording it. A stale manifest can describe a different build.

## Offline adapter work

| Area | First check | Evidence still needed |
|---|---|---|
| Installation | Identify a single active build with the local checker. | Confirm the launcher version and read one versioned scene from accessible CASC data. |
| Session and lobby | Exercise guest creation, world readiness, join and disconnect with synthetic identities on loopback. | Establish which component can authorize and hand off a local session for the target client. |
| Game messages | Keep a platform and build identifier with each message definition. Test world entry, movement and correction with synthetic fixtures. | Verify desktop message identifiers and layouts independently. Neither parity nor a numbering difference follows from the console version alone. |

Report installation detection, data loading, offline adapter tests and retail joins as separate results. Keep the CLI retail capability disabled until a real join has been verified.

## Conditions for a retail test

1. Record the platform and complete version confirmed in the launcher.
2. Document an authorized way to select the local endpoint and establish a session for that build. Identify who selects the game server and which component admits the guest.
3. Only with both prerequisites, use an isolated loopback server. Record the last successful step from endpoint selection, session accepted, world loaded and movement acknowledged. Keep logs, identifiers and payloads private.

Until then, use the synthetic peer to test server admission and replication independently. Keep its results in a separate row of the [plan](PLAN.md).
