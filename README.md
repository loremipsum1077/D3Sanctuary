# D3Sanctuary

A planned standalone Diablo III game server for a PC client. The first playable milestone is one player entering a private world, moving, and leaving cleanly on loopback.

**Status**  [Phase 1](docs/PC-COMPATIBILITY.md) is underway. No PC build has been verified to connect. The first decision is whether the selected retail PC build supports a custom endpoint and an authorized session handoff. A synthetic client can test the server independently.

Read the [implementation plan](docs/PLAN.md) and [privacy rules](AGENTS.md). Keep NSDiablo3Decomp and NSD3Recomp in sibling checkouts. This repository contains no game files.

## Local setup

Run these commands in each fresh clone before committing.

```sh
git config --local user.name "Lorem Ipsum"
git config --local user.email "lorem.ipsum1077x@gmail.com"
git config --local commit.gpgsign false
git config --local core.hooksPath .githooks
```

The commit hook checks identities, messages, paths and staged text. Review the staged diff manually too. Automated checks cannot recognize every personal detail.
