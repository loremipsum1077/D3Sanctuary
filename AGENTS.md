# Repository rules

- Use your own privacy-safe Git identity. Respect any identity pinned in the local Git configuration. Keep real names, usernames, machine names, home paths, personal contact details, signatures and identifying trailers out of files, history, branches, issues and logs. Never add a real name to a denylist.
- Keep existing privacy hooks enabled. Review staged changes and metadata before every commit. Use relative paths, environment variables and fictional test identities.
- Keep private inputs outside the repository. Never track game code copied from sibling projects, binaries, assets, dumps, SDKs, keys, certificates, patched client executables, credentials, tokens, saves, traces, packet captures, generated tables or bindings. Reviewed source-only, in-memory changes for a locally owned loopback client may be tracked. Use synthetic fixtures. Do not copy code from NSD3Recomp: it is GPL-3.0-or-later, which cannot be combined with this repository's GPL-2.0.
- Use separate scratch saves. Keep network experiments on loopback and isolated from live services.
- Do not publish or push without explicit approval.
