# Game installation store — tasks 43, 44 (file part), 45 (file part), 47 (WP-A)

[Polska wersja](../INSTALL_STORE.md)

Status: implemented and tested on the host (APFS + exFAT images).
PS5 trials — with the user (verification).
Module: `src/install_store.{h,c}` (+ name rules and `statfs` from `src/storage_targets.c`).
No network and no mbedTLS (its own streaming SHA-1 for integrity only), so it compiles
in all variants. All buffers go through `memory_budget`; no secrets
(depot keys are never saved — we store the manifest with names already decrypted).

## Layout on the storage device

```
<target>/ps5pcgamelauncher/games/steam-<appid>/     game directory (the only one removed on uninstall)
  …game files…
  .ps5steam/
    install.rec            install record (CRC-32, atomic replacement)
    install.rec.tmp/.bak   transient only
    manifest-<depot>.bin   installed manifest (PS5MANI1 model, no keys)
    journal-<depot>.bin    journal of download/update chunks
    verified-<depot>.bin   bitmap of verified chunks (SHA-1) - next to the journal, since 2026-10-25
    check-<depot>.bin      checkpoint of an interrupted “Verify files” (≤ 24 h)
    commit-<depot>         marker of a commit in progress
    skipped.bin            depots whose key Steam refused (no licence) - for the given build
    staging/<depot>-<i>    working copy of file i from the manifest (until commit)
```

The name `.ps5steam` (case-insensitive) is reserved — a manifest with such a
first path element is rejected (`INSTALL_PLAN_RESERVED`).

## Formats (little-endian, CRC-32 IEEE in the last 4 bytes of the whole file)

**`install.rec`** — 2124 B: `"PS5INST1"`, version 1 @8, size 2124 @12, appid @16, state @20,
storage id @24, flags @28 (`MOVING`=1, `MOVED`=2), `moved_from` @32, build @36,
last error @40, depot count @44, created UTC @48, modified UTC @56,
size on disk @64, 64 × 32 B of depots @72 (`depot`, reserved 0, installed `manifest_gid`,
target `target_gid`, size). Version > 1 → `ENOTSUP` and it is never
overwritten (also with a different size); corruption → `EBADMSG`. Write: `.tmp` +
`fsync` + `rename`; a driver refusing to replace a file → removal of the old `.bak`
(leftover of an interrupted replacement), `rec→.bak`, `tmp→rec`, removal of `.bak` (reading falls back
to `.bak` when `rec` is missing/corrupt). Other files (journal, manifest, working copies)
on refusal: `unlink` of the target + `rename` — an interruption in this window costs at most a new
download (the state is not `INSTALLED` until the record is written).

**`journal-<depot>.bin`** — `"PS5JRNL1"`, version 1, 64 B header, depot, file count,
target gid, chunk count, completed count, bitmap length, **flags @44**
(bit 0 = “the verified bitmap is in `verified-<depot>.bin`”; bytes 44..63 were zeros
in builds up to and including `0e41925d7608`, and those builds do not read them); then the bitmap
of completed chunks (chunk index in the manifest = per file through `chunk_first`).
The file size and layout did not change (64 B + bitmap + CRC), so an older build reads
the new one's journal and vice versa. Atomic write at session close and, when `flush_every` = 0,
after 1024 chunks, 32 MiB of data or 2 s since the previous write (whichever comes first; an explicit
`flush_every` = every that many chunks), **always after `fsync` of the data** — the bit means data durably
written in the working copy. `fsync` is therefore batched (not per chunk).

**`verified-<depot>.bin`** — `"PS5JVER1"`, version 1, 64 B header as in the journal (depot,
file count, gid, chunk count, verified count @36, bitmap length), bitmap
of verified chunks, CRC. Missing file with the flag set = nothing is verified. Written
**always before** the journal (in `session_sync` after `fsync` of the data, at verification checkpoints
and before the commit); removed together with the journal after the commit. Older
builds ignore it (and then verify everything themselves).

**`manifest-<depot>.bin`** — `"PS5MANI1"`, 96 B header (depot, encrypted names, gid,
creation time, sizes, file/chunk counts, string size), file table
(48 B: name offset, link target offset or 0xFFFFFFFF, size, flags, `chunk_first`,
`chunk_count`, SHA-1 of the content), chunk table (40 B: SHA-1, Adler-32, offset,
size, compressed size), NUL-terminated strings. Reading checks the CRC, limits
(`STEAM_MANIFEST_MAX_*`), offsets, name rules and chunk layout.

## States

`NONE → STAGING → DOWNLOADING → VERIFYING → INSTALLED`;
update/repair: `INSTALLED → UPDATING → VERIFYING → INSTALLED`;
`BROKEN` — commit interrupted by an error (a new `finish` completes it) or set by
the caller after “Verify files”; `REMOVING` — removal in progress (completed by `install_recover`).
“Installed” appears only after SHA-1 verification of every written chunk
and after all depots are committed (`install_record_complete`). UI texts:
`install_state_text` (Not installed, Preparing, Downloading, Verifying files,
Installed, Updating, Installation damaged, Removing).

## Flow for the download manager (WP-D)

```c
storage_target_probe(&target);                               // storage still READY
install_begin(target.games, appid, target.id, depots, n, &rec); // gid targets; missing depots → to be removed
for each depot (also rec.depots with target_gid==0 → empty SteamManifest {depot_id})
  install_manifest_load(game, depot, &prev);                  // 0 / 1 missing
  install_plan_build(&manifest, have ? &prev : NULL, NULL, game, target.block_size, &plan[i]);
install_plans_check(plans, n);                               // same path in two depots: the later one wins
                                                             // (the earlier one's entry = SHADOWED); file vs directory = collision
for each plan:
  install_session_open(game, &plan, 0, &s);                   // journal, space, state
  install_session_reuse(s, &cancel);                          // local copies (SHA-1 verified)
  while (install_session_next(s, &cursor, &chunk) == 1) {     // only missing ones
     CDN → steam_chunk_process → install_session_write_chunk(s, chunk, data, size);
  }
  rc = install_session_finish(s, &cancel);  // 1 → next/write again (chunks to retry)
  install_session_close(s);
```

- `write_chunk` accepts only a decompressed chunk of the correct size and
  Adler-32 (`EBADMSG` otherwise). The session is not multithreaded — writes from one
  thread (or under the caller's lock).
- `-1/ENOSPC` from `write_chunk`/`flush`: the chunk and the journal are already written — pause
  the download; reopening the session will refuse before writing anything as long as
  space is lacking. Check at open and at every `flush`: remaining chunk bytes +
  the “surplus” of unfinished `WRITE` files (rounding up to the allocation unit from `statfs`,
  holes of sparse files and files without chunks — exFAT has no sparse files) + link
  copies + 64 MiB of headroom. A file's surplus stops counting once its last
  chunk is written (per-file counter, O(1) per chunk). Plans without writes (removals only) do not
  require headroom.
- Concurrency: `install_recover`, `install_remove` and `install_move` are also “writers” —
  run `install_recover` at startup and after a `generation` change **before**
  sessions/moves are resumed (otherwise it could remove the copy of a move in progress).
- USB disconnect: `flush`/`finish` check that the game directory has the same `st_dev/st_ino`
  as at open (`ENXIO`), a write to a disconnected volume ends with `EIO`. Before
  `install_begin`/`session_open` the caller **must** check the storage (`storage_target_probe`),
  because after a disconnect an empty `/mnt/usbN` would accept writes to the system disk.
- Resume after a restart/network interruption: the same flow; a journal matching the depot
  and gid is loaded, a mismatched/corrupt one → the depot's working copies are cleared.

## Plan (`install_plan_build`)

Checks the target manifest: exFAT/Windows name rules for each element, the length of the
full path (game directory + name < 1024 B), the reserved `.ps5steam`, chunk layout
(sorted by offset, disjoint, within the file, 1 B–16 MiB, ranges in the table,
no chunk belongs to two files), case-insensitive collisions (also a file
used as the parent directory of another entry). Every error = rejection of the whole plan with
`error`/`error_file`/`name_error` (`install_plan_error_text`) — nothing is written.

Across depots (wave 4 review): a path (case-insensitive) written by several depots
comes from the **later** depot (DepotDownloader, STEAM_DEPOT_PROTOCOL.md 1.2 step 7) — the earlier
one's entry gets the action `INSTALL_FILE_SHADOWED` (it is not downloaded, staged or
counted towards the size; `install_plan_shadow` does the same relative to an unchanged depot without a plan),
and `install_verify_layered` checks a depot without the paths written by later depots. A file in
one depot and a directory with that name in another remains a collision (`EEXIST`).

Interrupted commit: from the first change of game files (removals, renames) until the record with the new
manifest is written, the marker `.ps5steam/commit-<depot>` exists (`install_commit_pending`/`_clear`). As long as
it exists, the saved manifests do not describe the folder: the download manager verifies the previous
manifests before the plan (`KEEP` files are not trusted then), and cancelling marks the game as damaged
instead of restoring the old version. The record flag `INSTALL_FLAG_FRESH` marks a first, not yet
completed installation (cancelling removes the folder, even when some depots are already committed).
`install_move` takes `keep_free` (e.g. the console reserve of 6 GB on `/data`).

File actions: `KEEP` (same name, size and SHA-1 of the content or an identical list
of chunks; undamaged according to the verification report), `WRITE`, `DIRECTORY`,
`LINK_COPY`, `LINK_SKIP`. Chunks of `WRITE` files are copied from the previous installation
when the same SHA-1 and size occur **in any file of the depot** (the source is checked
with SHA-1 while copying; bad → download), otherwise downloaded. Files of the previous
manifest without an exact name counterpart are removed. `required_bytes` = sum of full
`WRITE` files/link copies rounded up to the block + metadata (peak usage: working copies
coexist with the old files until the commit).

Link policy (exFAT has no links): a relative target inside the depot pointing at a regular
manifest file → content copy (`LINK_COPY`); an absolute target, with a drive letter, going
outside the depot, to a directory or non-existent → skipped (`LINK_SKIP`, counted). A link
is never created on disk.

Repair (“Verify files”): `install_verify` → report; `install_plan_build(m, m, &report, …)`
— intact `KEEP` files, in damaged ones good chunks copied locally, bad ones
downloaded.

## Verification without re-hashing (2026-10-25, ETS2 trial on the console)

On the console `finish` read and re-hashed the whole depot (34.7 GB of Euro Truck Simulator 2) without
progress in the UI, and an interruption started from zero. Now data checked during the download is not
read a second time.

**Rule.** Chunk `c` is not read before the commit if and only if:

1. it has the completion bit in the journal (data written and `fsync`ed before the journal write),
2. it has the “verified” bit — set only for bytes whose SHA-1 the caller
   compared with the in-memory manifest **just before** the `pwrite` of the same bytes
   (`install_session_write_verified` after `steam_chunk_process`; local copies
   `install_session_reuse` — buffer hashed before the write) or which `finish` read from
   disk and checked; a plain `install_session_write_chunk` clears the bit;
3. its working copy exists and covered the end of the chunk at session open
   (`staged_check`: missing file or too short a file → bits cleared, chunk downloaded
   again) and before the size is extended in `finish`; after an interrupted commit
   (marker `commit-<depot>`) the file already moved into place counts instead of the working copy.

Bytes outside chunks (holes, tail) are always read, the size is always extended. The remaining
chunks are hashed as before (SHA-1, bad → new download).

**Why this is safe on a crash.** The “verified” bit reaches disk only in
`verified-<depot>.bin`, which is written after `fsync` of all working copies and **before**
the journal; on disk it counts only together with the completion bit from the journal (conjunction on
load). A chunk written after the last `fsync` has no completion bit on disk, so a torn
write (power loss during `pwrite`) always ends with a new download — there is no need to
verify “the last N chunks”. The reverse order (journal first) could announce
completion bits without verification bits — this only causes hashing, never trust. A chunk
already verified that is rewritten with unverified data first loses its bit in the file
(`sidecar_save` before `pwrite`). Loss of a file or its length (directory entry/size not
persisted despite `fsync` of the data) shows up at session open (rule 3). Cases outside
the model remain: silent storage corruption after `fsync` and changes to files in `.ps5steam/staging` by someone
else — just like Steam, we do not detect them before the commit; “Verify files” detects them, which
always reads and hashes everything.

**Journals of older builds** (`0e41925d7608` and earlier — a file without the flag @44, without
`verified-*.bin`): in that code the completion bit was set only for data checked with
SHA-1 in memory (`steam_chunk_process` before `install_session_write_chunk` in the download manager,
SHA-1 of the buffer in `install_session_reuse`) and written only after `fsync` — i.e. exactly
the guarantee of the “verified” bit. Such a journal is therefore accepted with verified bits =
completed bits (`install.stage 21`) and rule 3 still applies. On the console a partially downloaded ETS2
(depot 227301, all chunks downloaded, state `VERIFYING`) after the update: at session open
only the presence and lengths of the working copies are checked, `finish` reads only the bytes outside
chunks (usually zero), then commits — seconds instead of re-reading 34.7 GB.
The first journal write by the new build adds the flag and the `verified-*` file; going back to the old build
still loads the journal (it will merely verify everything once more).

**Checkpoints and interruption.** Chunks checked by `finish` get the bit immediately
(also in a partially checked file); `verified-<depot>.bin` is written every 256 MiB
of reading, on interruption (`ECANCELED`, `install.stage 19`) and before the commit. A new `finish`
reads only the rest. Cancellation is checked before every chunk and every ≤ 1 MiB of reading,
in the commit before every file and every 64 KiB of a link copy. An interrupted commit
(the marker stays, the state returns to `DOWNLOADING`/`UPDATING`, not `BROKEN`) is finished by the next `finish`.

**Progress.** `install_session_set_progress` (and `InstallVerifyOptions.progress`,
`install_move_ex`): phase `INSTALL_PROGRESS_REUSE/VERIFY/COMMIT/CHECK/MOVE` and bytes done/total
of this phase, a call for every block ≤ 1 MiB or chunk/file (the caller limits the display
frequency). Verification: total = bytes of chunks without the bit + bytes outside chunks;
commit: sizes of moved files and link copies; game move: game bytes
(half while copying, half during the control read).

**“Verify files”** (`install_verify_ex` with `checkpoint=1`) always reads and hashes every byte, but
it is resumable: `check-<depot>.bin` (`"PS5CHK01"`: depot, gid, file/chunk counts, key of
later layers, next file, counters, damage bitmaps, write time; CRC) every 256 MiB and
on interruption; a matching checkpoint younger than 24 h is continued from the next file
(`install.stage 20`), a completed check removes it, as does cancellation in the download manager
(`install_verify_discard`). Files checked before the interruption are not read a second time.

**Buffers.** Verification and move reads in 1 MiB blocks (64 KiB when memory is short).

## Commit (`install_session_finish`)

1. Journal write (`fsync`, `verified-*`, journal); if chunks are missing → 1.
2. State `VERIFYING`; each working copy (or a file already committed in an earlier
   interrupted `finish`) is extended to its size and checked according to the rule above: SHA-1
   of chunks without the “verified” bit, zeros outside chunks. Errors → bits cleared,
   the state returns to downloading, result 1.
3. Removals (files, then directories from the deepest, then empty parent directories
   of removed files). A file with the old spelling which, on a case-insensitive system,
   is the same i-node as the new file is not removed.
4. `rename` of the working copies into place (creating directories, without following
   links; a directory/link in place of a file is removed), directories from the manifest,
   link copies.
5. Manifest write, removal of the journal, `verified-*` and the working copies, record (installed gid,
   size, `INSTALLED` when all depots are ready).

Each step is idempotent — an interruption at any point (tested with a simulated power
loss at successive `write/fsync/rename/unlink/mkdir`) ends with a correct installation
after restarting. An error in step 4 → `BROKEN` + `last_error`; a new `finish`
completes it.

## Removal, move, scan

- `install_remove(games_root, appid, cancel)`: only `steam-<appid>`; first the record
  `REMOVING` (on a full disk written in place), then the content without `.ps5steam`, finally
  the metadata and the record. Does not follow links (removes the link itself, also when
  the game directory is a link), does not cross into another file system (`EXDEV`), depth
  ≤ 64. Interruption → `install_recover` completes it.
- `install_move(from, to, appid, cancel)`: only an `INSTALLED` game; space = rounded size
  of the tree + 64 MiB; a copy with the record `STAGING|MOVING`; every file (including files written by
  the game in the installation directory and saved manifests) copied with the source SHA-1 and a re-read
  of the copy; everything in `.ps5steam/` moves except the install record and session state
  (journals, staging, `check-`/`commit-`/`epic-direct-`, `*.tmp`) — including `epic-game.bin`,
  `gog-game.bin` and the stored Epic/GOG manifests (since 1.4.2; before, a moved Epic/GOG game
  did not start). A `readdir` error aborts the copy; the copy's inventory (files, bytes) must
  match what was copied; then the private transaction `move-<id>.txn`
  (`install_store_set_private_dir`, download manager: `state_dir` on `/data`), the target record
  `INSTALLED|MOVED`, the source record `REMOVING`, removal of the source, clearing `MOVED`, removal
  of the transaction. A failure before the switch → `install_recover` removes the incomplete copy
  (source untouched); after the switch → completes the removal of the source. The games root and
  the folder above it must be real directories (`root_safe`, `lstat`): a link → `ELOOP` on
  install, move, scan and removal.
- `install_scan(targets, …)`: `steam-<appid>` directories (canonical number notation, no
  links) on `READY`/`READ_ONLY` targets, up to 100,000 entries per directory; missing or
  corrupt record → state `BROKEN` with `record` 1/−1.
- `install_recover(targets, …)`: resumes `REMOVING`, removes incomplete move copies,
  finishes switched moves (duplicate at `moved_from`) — only with a private transaction that
  names the same drives and a matching inventory of the copy; a record on a drive (untrusted:
  it can be prepared on a PC) never removes a game on another drive by itself.

## Diagnostics

`install.stage` (`result` = stage code, `error` = aggregate ≤ 1,000,000) and `install.error`
(`result` = stage code, `error` = `errno`). No appid, names or paths.

| Code | Stage | `error` in `install.stage` |
| --- | --- | --- |
| 1 | `install_begin` | depot count |
| 2 | plan | number of files to write |
| 3 | session open | number of chunks to write |
| 4 | local copies | number of sources switched to download |
| 5 | verification before commit | chunks (or chunks to retry) |
| 6 | depot committed | depot count |
| 7 | game installed | depot count |
| 8 / 9 | removal start / end | 0 |
| 10 / 11 | move start / end | 0 (1 = source to be completed) |
| 12 | scan | entry count |
| 13 | recovery | operation count |
| 14 | “Verify files” | damaged chunks |
| 15 | journal rejected (different manifest/corrupt) | 0 |
| 16 | out of space | free MiB |
| 17 | commit (rename) | file count |
| 18 | verification before commit: chunks to read (without the “verified” bit) | chunks |
| 19 | verification checkpoint written on interruption | verified chunks / “Verify files” files |
| 20 | “Verify files” resumed from a checkpoint | file number |
| 21 | older build's journal accepted (completion bits = verified) | 0 |
| 22 | lost working copies at session open (chunks to download again) | chunks |

An interruption (`ECANCELED`) of verification, local copies and “Verify files” is no longer reported
as `install.error` (it is not an error).

## Unlicensed depots (`skipped.bin`, 2026-10-25, Trine 2 on the console)

`install_skipped_save/_load`: `"PS5SKIP1"`, version 1, count, app build, depot
identifiers (CRC) — depots whose key Steam refused (DLC, language, optional, from another app),
so that update checks and subsequent installations of the same build do not ask for them again
(a new build tries once more). `install.rec` does not change (the depot's `reserved` field must still
be 0 — old builds would reject the record), old builds ignore the file; moving the game copies it.

## Limits and known gaps

- Ranges: files ≤ 200,000, chunks ≤ 2,000,000 (manifest contract), chunk ≤ 16 MiB,
  path < 1024 B, tree depth ≤ 64. Plan memory ≈ 9 B/file + 4 B/chunk,
  session ≈ 4.25 B/chunk + 64 KiB buffers.
- Case compatibility: see [STORAGE_TARGETS.md](STORAGE_TARGETS.md) (simple
  mapping). On case-insensitive systems an existing directory keeps
  its existing spelling (like NTFS/Steam).
- The same chunk occurring multiple times in a new manifest is downloaded separately for
  each occurrence (without copying from an already written working copy).
- `UserConfig`/`VersionedUserConfig` (flags 1/2): treated as regular files (overwritten
  on update) — Steam's behaviour unconfirmed (depot report §4.5).
- Move vs USB port change: the target id derives from the socket, so a move
  completed on a different port than `moved_from` will not be automatically recognized as
  a duplicate (the scan will show two `INSTALLED` copies).
- `install_manifest_release` frees the `files`, `chunks`, `strings` blocks — consistent with
  `steam_manifest_free`, if WP-B allocates exactly these three blocks through `memory_alloc`.

## Night 2026-11-15: L2

[STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md): `.ps5steam/options.bin` (`install_options_*`: DLC turned off, steamapps path; CRC,
atomic replace, copied by moves), `install_manifest_spell` (one folder spelling, `install.stage 23`), `install_plan_keep` (a
leaving depot never deletes another depot's paths).
