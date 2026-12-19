# d3-local-launch

Starts a locally owned Diablo III client against our own offline test server.

The retail client pins the Battle.net server certificate against its own signed
trust list, so it drops the connection immediately after the TLS handshake when
it reaches a server it does not recognise. For local protocol work we run our
own copy of the client and relax that single trust check **in the memory of the
process we start** — no file on disk is modified, and the client's TLS is
otherwise untouched.

The location to change is found at run time by scanning the loaded code for a
byte pattern, so it is not tied to a fixed address and survives the OS loading
the image at a random base. This program contains no game code, no game bytes
and no certificate.

## Safety

This is **only** for an offline, loopback-only test server. A patched client
pointed at the real service, or signed in with a real account, can get that
account banned.

The launcher refuses to run unless the client's login hostnames
(`*.actual.battle.net`) all resolve to loopback — that is, a hosts-file redirect
to `127.0.0.1` is active. This is a real check, not a comment: if any of those
names resolves to a real address, the launcher aborts without starting the game.

## Build

From a Visual Studio Developer prompt:

    cl /EHsc /O2 d3-local-launch.cpp

or with clang:

    clang++ -O2 d3-local-launch.cpp -o d3-local-launch.exe

## Use

1. Redirect the login hostnames to your own machine (e.g. a temporary hosts-file
   entry mapping `us.actual.battle.net` to `127.0.0.1`) and start your test
   server listening on the Battle.net port.
2. Run:

       d3-local-launch.exe --server 127.0.0.1

   Add `--exe "<path>"` if the client is not at the default install location.
   Append `-- <flags>` to pass extra flags through to the client.

The launcher starts the client paused, applies the in-memory change, then lets
it run. You still enter a login at the client's own screen; use a throwaway, not
a real account.
