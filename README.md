# libxpc

`/usr/lib/system/libxpc.dylib` of pearOS, written from the public headers and from the behaviour of Apple's library (no code of
Apple's, which is closed).  It speaks Apple's wire protocol (`docs/WIRE.md`): Apple's clients talk to our servers and ours to Apple's.

## Status (2026-12-20)
**Real: 249 of the 800 names** that Apple's library exports (about 30 of them are class and type symbols; 197 on 2026-12-15); **87 of the 87** that our
own programs import; of the 464 names of the xpc, launch, vproc, bootstrap and os_transaction families that the images of the macOS 26.7.2 cache
import, 262 are real (211 before), and the import references that still hit a stub went from 1410 to 1138.  The other names exist, so that every
program binds, and answer 0 (`stubs.txt` of the build lists them; `PEAR_XPC_TRACE=1` names the ones a program calls).

Implemented: values (null, bool, int64, uint64, double, date, data, string, uuid, fd, shmem, mach send, array, dictionary), copy,
equality, hash, description; wire format; connections (named, anonymous, endpoint, listener, replies, barrier, cancel, errors, peer
identity); `xpc_pipe_*`; `bootstrap_look_up` / `check_in`, `vproc_swap_string` / `integer`; property lists (XML, binary); entitlements;
main bundle; `_availability_version_check`; transactions (`xpc_transaction_*`, `os_transaction_*`: as Apple's, with the exit-when-clean rule; the XPC-service routine 0x2cb is not sent);
`xpc_strerror`; `xpc_dictionary_send_reply` and `_expects_reply`; `xpc_connection_copy_invalidation_reason` (cancel and failed lookup); the `launch_data_*` API
(over XPC objects, as Apple's); `xpc_date_get_value_absolute`, `xpc_string_create_no_copy`, `xpc_endpoint_compare`, `_xpc_runtime_is_app_sandboxed`.

Not implemented: `xpc_activity_*`, event streams (`xpc_set_event_stream_handler`, `xpc_set_event`: Apple's listener for the stream is a channel connection whose
check-in with launchd is not known), XPC services (`xpc_main`), sessions, listeners (`xpc_listener_*`), rich errors, `launch_data_pack/unpack`, `launch_msg` and the
rest of `vproc`, serializer and file transfer SPI, peer code-signing requirements, `xpc_connection_copy_invalidation_reason`.

Known difference: libinfo's requests to Apple's opendirectoryd get no answer with our library (`id` shows no names, `dscacheutil` finds no
user), and `launchctl list` needs `_xpc_pipe_interface_routine`; see `docs/LIBXPC.md` in pearOS-bsd/docs.  A dozen other Apple tools print the same.

## Build
    sh tools/build.sh OUT                # macOS, public SDK
    sh tools/build.sh OUT HDRS           # FreeBSD: HDRS from pearOS-bsd/dyld tools/sdk/build-dyld.sh (no Apple file)

## Test
    sh test/run-mac.sh OUT/libxpc.dylib  # on macOS

The same programs run with Apple's library and with ours in its place (`DYLD_LIBRARY_PATH`; nothing on the system changes) and must print
the same: values, pipes, bootstrap errors, connections, the names of `test/names_test.c` (replies, transactions in forked children, `xpc_strerror`, invalidation reasons, `launch_data`); the four pairs of client and server over a launchd job; Foundation
(`NSUserDefaults`, `CFPreferences`, `NSXPCConnection`) and Apple's `defaults`, `plutil`, `curl`, `sips`.

Source: our own (BSD-2-Clause).  Candidates looked at and not used: `upstream/PureDarwin-XPC` serialises with libnv, so it cannot talk to
Apple's; `pearOS-bsd/SDK` `src/XPC.m` is an `NSXPCConnection` over unix sockets.

## Upstream sources
`upstream/` holds unmodified source of other open projects (see [PROVENANCE.md](PROVENANCE.md)).
