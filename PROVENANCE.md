# Provenance — what was taken from other projects

Everything under `upstream/` is unmodified source of other open projects, copied for study and as the starting point of our implementation.  Each folder keeps the licence files it came with.  Our own changes are made outside `upstream/` (or marked in the file).  Sources only: binary files and files over 1 MB were left out.

| folder | origin | commit | licence | files |
|---|---|---|---|---|
| `upstream/PureDarwin-XPC` | PureDarwin/XPC (archived) | `ad1163a` | derived from Apple launchd 842.91.1: APSL 2.0 per file headers; untested, incomplete by its own README | 2806 (23264 KB) |

Our own work (`src/`, `tools/`, `test/`, `docs/`) uses nothing of `upstream/`: PureDarwin-XPC serialises with libnv, so it cannot speak Apple's wire protocol.  The protocol was observed from Apple's library on macOS (`test/probe`, `docs/WIRE.md`); no Apple binary or text is in this repository (the export list `tools/libxpc.exports` is names only).
