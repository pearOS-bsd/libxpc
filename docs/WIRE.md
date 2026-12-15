# XPC on the wire (macOS 26.7)

Observed with `test/probe/wiredump.c` on macOS CI (26.7.3), and from the disassembly of libxpc 3102.160.5 where noted.
`src/serial.c`, `src/connection.c` and `src/bootstrap.c` implement it.

## Message
Mach message.  Body: `u32 0x40585043` ("CPX@"), `u32 5`, one value.  Port rights are port descriptors, in the order of the values.
When header + descriptors + body reach `0x3fbd` bytes, the whole body moves to an out-of-line descriptor that comes before the port
descriptors (deallocate, virtual copy, size rounded to pages); the message then has no inline body.  (`__xpc_serializer_pack`.)

| id | meaning |
|---|---|
| `0x10000000` | message of a connection, `xpc_pipe_simpleroutine` |
| `0x20000000` | answer, sent to the send-once right |
| `0x40000000 \| routine` | `xpc_pipe_routine` |
| `0x77303074` ('w00t') | handshake: no body, two port descriptors |

## Values (each starts with a u32 type; everything is padded to 4 bytes)
| type | value |
|---|---|
| `0x1000` null | |
| `0x2000` bool | u32 |
| `0x3000` int64, `0x4000` uint64, `0x5000` double, `0x7000` date (ns) | 8 bytes |
| `0x8000` data | u32 length, bytes; above `0x4000`: no bytes, a port descriptor of a memory entry (`MAP_MEM_VM_COPY`, mapped with copy) |
| `0x9000` string | u32 length with the NUL, bytes |
| `0xa000` uuid | 16 bytes |
| `0xb000` fd | a fileport descriptor |
| `0xc000` shmem | u64 size, a memory entry descriptor |
| `0xd000` mach send, `0x15000` mach receive | a port descriptor |
| `0xe000` array, `0xf000` dictionary | u32 bytes that follow, u32 count, elements; a dictionary's element is key (NUL ended), value |
| `0x12000` endpoint | a send right of the listener (`xpc_dictionary_set_connection` stores one) |

A type's number is `index << 12` of its class (`__xpc_type_from_id`).

## Connections
The client sends `w00t` to the service port with the receive right of a new port A (the server reads the client's messages there) and a
send right of a port B (the client reads there).  A message that wants an answer has a send-once right of a one-use port.  If the
right is destroyed without an answer, the caller gets `XPC_ERROR_CONNECTION_INTERRUPTED`.  The end of the other side is a dead name of
the send right; a client hears "interrupted" (also one made from an endpoint; its next message makes it invalid).

## launchd (the bootstrap port), routines
Every request is a dictionary with `handle` (uint64 0) and `type` (uint64 7), answered with id `0x20000000`.

| routine | call | keys | answer |
|---|---|---|---|
| `0x0cf` | `bootstrap_look_up` | `name`, `flags`, `instance` (uuid 0), `targetpid` (int64), `domain-port` | `port` (send) or `error` |
| `0x0ce` | `bootstrap_check_in` | `name`, `flags`, `domain-port` | `port` (receive) or `error` |
| `0x324` | a connection looks its service up | `name`, `flags`, `lookup-handle` | `port` or `error` (3 = no such service), `req_pid`, `rec_execcnt` |
| `0x325` | a listener checks in | `name`, `flags` | `port` (receive) |
| `0x12d` | `vproc_swap_string` | `outgsk` (6 = manager name), `self`, `get`, `domain-port` | `out` |
