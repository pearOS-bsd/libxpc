# libxpc

`/usr/lib/system/libxpc.dylib` of pearOS, written from the public headers and from the behaviour of Apple's library (no code of
Apple's, which is closed).  It speaks Apple's wire protocol (`docs/WIRE.md`): Apple's clients talk to our servers and ours to Apple's.

## Status (2026-12-20, round 2)
**Real: 366 of the 800 names** that Apple's library exports (197 on 2026-12-15, 249 after round 1; 82 of them are string constants, about 30 are class and
type symbols); **87 of the 87** that our own programs import; of the 464 names of the xpc, launch, vproc, bootstrap and os_transaction families that the images
of the macOS 26.7.2 cache import, 300 are real (211 before the two rounds), and the import references that still hit a stub went from 1410 to 836.

Implemented: values (null, bool, int64, uint64, double, date, data, string, uuid, fd, shmem, mach send, array, dictionary), copy, equality, hash, descriptions (full,
short, clean, debug); wire format; connections (named, anonymous, endpoint, listener, replies, barrier, cancel, errors, peer identity, notifications, instance,
one-shot instance, non-launching, privileged, invalidation reason); `xpc_pipe_*`; `bootstrap_*` (look_up, check_in, check_in2, register, register2, look_up_per_user,
get_root, create_service, create_server, the ones launchd refuses); `vproc_*` (swap, transaction, standby); property lists (XML, binary); entitlements; main bundle;
`_availability_version_check`; transactions and `os_transaction`; event streams (`xpc_set_event_stream_handler`, `xpc_set_event`, `xpc_copy_event`); `xpc_strerror`;
`launch_data_*`; the string constants (`XPC_ACTIVITY_*`, coalition and event keys).  Reply ports are made with reply-port semantics (launchd kills a sender without them).

Not implemented: `xpc_activity_*` (the scheduler is `dasd`; see docs), `xpc_main` and XPC services (`_xpc_service_routine` 0x2c7/0x2cb/0x2ce, not captured),
sessions, listeners (`xpc_listener_*`), rich errors, `launch_msg`, `xpc_connection_kill`, `xpc_copy_bootstrap`, `xpc_dictionary_handoff_reply`, event publishers,
peer code-signing requirements; the rest of the stubs are listed in `stubs.txt` of the build.

Known difference: libinfo's requests to Apple's opendirectoryd get no answer with our library (`id` shows no names, `dscacheutil` finds no
user), and `launchctl list` needs `_xpc_pipe_interface_routine`; see `docs/LIBXPC.md` in pearOS-bsd/docs.  A dozen other Apple tools print the same.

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
