# libxpc

`/usr/lib/system/libxpc.dylib` of pearOS, written from the public headers and from the behaviour of Apple's library (no code of
Apple's, which is closed).  It speaks Apple's wire protocol (`docs/WIRE.md`): Apple's clients talk to our servers and ours to Apple's.

## Status (2026-12-15)
**Real: 197 of the 800 names** that Apple's library exports (about 30 of them are class and type symbols); **87 of the 87** that our own
programs import, 129 of the 146 that the cache's libSystem, CoreFoundation and Foundation import.  The other names exist, so that every
program binds, and answer 0 (`stubs.txt` of the build lists them; `PEAR_XPC_TRACE=1` names the ones a program calls).

Implemented: values (null, bool, int64, uint64, double, date, data, string, uuid, fd, shmem, mach send, array, dictionary), copy,
equality, hash, description; wire format; connections (named, anonymous, endpoint, listener, replies, barrier, cancel, errors, peer
identity); `xpc_pipe_*`; `bootstrap_look_up` / `check_in`, `vproc_swap_string` / `integer`; property lists (XML, binary); entitlements;
main bundle; `_availability_version_check`; `os_transaction_create` (count only: launchd is not told).

Not implemented: `xpc_activity_*`, XPC services (`xpc_main`), sessions, listeners (`xpc_listener_*`), rich errors, `launch_data_*` and the
rest of `vproc`, serializer and file transfer SPI, peer code-signing requirements, `xpc_connection_copy_invalidation_reason`.

Known difference: libinfo's requests to Apple's opendirectoryd get no answer with our library (`id` shows no names, `dscacheutil` finds no
user), and `launchctl list` needs `_xpc_pipe_interface_routine`; see `docs/LIBXPC.md` in pearOS-bsd/docs.  A dozen other Apple tools print the same.

## Build
    sh tools/build.sh OUT                # macOS, public SDK
    sh tools/build.sh OUT HDRS           # FreeBSD: HDRS from pearOS-bsd/dyld tools/sdk/build-dyld.sh (no Apple file)

## Test
    sh test/run-mac.sh OUT/libxpc.dylib  # on macOS

The same programs run with Apple's library and with ours in its place (`DYLD_LIBRARY_PATH`; nothing on the system changes) and must print
the same: values, pipes, bootstrap errors, connections; the four pairs of client and server over a launchd job; Foundation
(`NSUserDefaults`, `CFPreferences`, `NSXPCConnection`) and Apple's `defaults`, `plutil`, `curl`, `sips`.

Source: our own (BSD-2-Clause).  Candidates looked at and not used: `upstream/PureDarwin-XPC` serialises with libnv, so it cannot talk to
Apple's; `pearOS-bsd/SDK` `src/XPC.m` is an `NSXPCConnection` over unix sockets.

## Upstream sources
`upstream/` holds unmodified source of other open projects (see [PROVENANCE.md](PROVENANCE.md)).
