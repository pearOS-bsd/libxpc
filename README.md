# libxpc

`/usr/lib/system/libxpc.dylib` of pearOS, written from the public headers and from the behaviour of Apple's library (no code of
Apple's, which is closed).  It speaks Apple's wire protocol (`docs/WIRE.md`): Apple's clients talk to our servers and ours to Apple's.

## Status (2026-12-23, round 4: real programs run on it)
**Real: 455 of the 800 names** that Apple's library exports (366 after round 3; 82 of them are string constants, about 30 are class and type symbols); the 345 stubs are
listed in `stubs.txt` of the build.  Of the 14,293 (image, imported name) pairs of macOS 26.7.2's cache that name an export of Apple's libxpc, the ones on a stub went from
1073 (212 names) to 407 (137 names).  Finder, Dock, cfprefsd, SystemUIServer, TextEdit, Calculator, System Settings and Quick Look thumbnails run on it per process on the
Mac VM, and a chain of d's daemons plus a client runs on it under darwinator (`test/darwinator-chain.sh`); `docs/development/LIBXPC.md` (pearOS-bsd/docs) has the evidence and
what is not verified.

Put in place of Apple's: `DYLD_LIBRARY_PATH=dir` (dir holds our `libxpc.dylib`).  On pearOS dyld 1387 only accepts it when AMFI allows 0x200: darwinator
`kern.darwinator.amfi_dyld_extra=0x200` (branch `feat/xpc-replace`, not merged).

Implemented: values; wire format; connections (named, anonymous, endpoint, listener, replies, cancel, errors, peer identity, instance, bs types, seal, kill); sessions and
listeners (`xpc_session_*`, `xpc_listener_*`), rich errors, peer requirements; `xpc_pipe_*` (a pipe made by name greets the service with `w00t` as Apple's); `bootstrap_*`
(check_in2 and 3 included); `vproc_*`; activities (`xpc_activity_*`, the scheduler is outside the process: UserEventAgent and dasd); `xpc_track_activity`; bundles;
property lists; entitlements and their data; transactions; event streams; `launch_data_*`; the string constants.

Not implemented: `xpc_main` and XPC services, `xpc_event_publisher_*`, `xpc_add_bundle`, `xpc_activity_run/list/debug`, the `XPC_ACTIVITY_INTERVAL_*` values, `launch_msg`,
`xpc_copy_bootstrap`; `xpc_dictionary_handoff_reply` dispatches the handler only (no priority hand-off).

## Build
    sh tools/build.sh OUT                # macOS, public SDK
    sh tools/build.sh OUT HDRS           # FreeBSD: HDRS from pearOS-bsd/dyld tools/sdk/build-dyld.sh (no Apple file)

## Test
    sh test/run-mac.sh OUT/libxpc.dylib  # on macOS

The same programs run with Apple's library and with ours in its place (`DYLD_LIBRARY_PATH`; nothing on the system changes) and must print
the same: values, pipes, bootstrap errors, connections, `test/names_test.c` (replies, transactions in forked children, `xpc_strerror`, invalidation reasons, `launch_data`), `bs_test.c`, `desc_test.c`, `data_test.c` (82 constants), `events.sh` (a `LaunchEvents` job), `lookup-flags.sh` (the look-up request seen with a spy on `mach_msg`, `test/probe/spy.c`); the four pairs of client and server over a launchd job; Foundation
(`NSUserDefaults`, `CFPreferences`, `NSXPCConnection`) and Apple's `defaults`, `plutil`, `curl`, `sips`.

Source: our own (BSD-2-Clause).  Candidates looked at and not used: `upstream/PureDarwin-XPC` serialises with libnv, so it cannot talk to
Apple's; `pearOS-bsd/SDK` `src/XPC.m` is an `NSXPCConnection` over unix sockets.

## Upstream sources
`upstream/` holds unmodified source of other open projects (see [PROVENANCE.md](PROVENANCE.md)).
