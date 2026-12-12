# Runtime `0.2.0-ps5steam.10` — a map of the title's descriptors and RADV's cache in one part (Batman: Arkham Origins)

[Polska wersja](../RUNTIME_10.md)

Status: 2026-11-01, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.9` (app
`dc37bd4f8ef2`). The app ↔ runtime contract is **unchanged**. Rollback to `.9` in §4. Previous: [RUNTIME_09.md](RUNTIME_09.md).
A diagnostic release with one fix the code points to (§2).

## 1. Diagnosis from `.9`

`logs/origins9/session-6/7.log`: the server's census (0994) at `EMFILE` — `files emfile open=38 pinned=38 live=0 parked=0 …`,
the title at the same moment — `files emfile=1 open=281 dirs=6 fds=765 fifos=51 sockets=419 other=14`. The server holds 38
files (all in the client's cache, so ~76 descriptors together), and ~200 regular files are held by something outside the
wineserver — parking (0993/0994) cannot cover them. `files` in the `alive` lines: 18 → 43 → 75, then **+174 within 3 s**
(t=14007.8 → 14010.8) — right after DXVK created its Vulkan device (`D3D11InternalCreateDevice`, `Driver : radv 26.2.0`,
t=14007.6) — and 249–279 after that. Sockets and pipes grow with the game's threads (no leak over time: 730 → 751 in a
minute, flat while `files` is flat).

## 2. The cause in the code: RADV's built-in shader Mesa database

- RADV keeps its built-in (meta) shaders in a cache of their own
  `disk_cache_create_custom("RADV", …, "radv_builtin_shaders", 32 MiB)` (`src/amd/vulkan/radv_physical_device.c`), and
  `disk_cache_create_custom` always makes a **Mesa database** (`DISK_CACHE_DATABASE`, `src/util/disk_cache.c`).
- The database has parts: `MESA_DISK_CACHE_DATABASE_NUM_PARTS`, **50** by default (`src/util/mesa_cache_db_multipart.c`).
  Parts open on first use, but a read that misses **walks every part** (`mesa_cache_db_multipart_read_entry`) and opens
  each: `mesa_cache.db` and `mesa_cache.idx` (`mesa_db_fopen`) — **2 files a part, 100 files**, open until the device goes.
  A PS5 title may hold about 250 files from `open()`.
- The release's RADV (`libvulkan.prx` of v0.2.0) has these strings: `radv_builtin_shaders`,
  `MESA_DISK_CACHE_DATABASE_NUM_PARTS`, `%s/part%u`, `mesa_cache.db`, `mesa_cache.idx` (checked in `tests.test_runtime10`).
  We moved RADV's cache to `<data>/cache/radv` (`MESA_SHADER_CACHE_DIR`), so it is on. RADV's main cache is Mesa's
  multi-file cache (`MESA_DISK_CACHE_MULTI_FILE`, the default), which holds no file open.
- 174 new files in 3 s: 100 from this database + the rest (game packages, a second Vulkan/DXGI instance?) — **the map of §3
  will tell**.

**Fix (patch 0032):** the title sets `MESA_DISK_CACHE_DATABASE_NUM_PARTS=1` in Wine's environment (beside
`MESA_SHADER_CACHE_DIR`, before the driver starts) → the database has one part, **2 files** instead of 100. A profile's
`[debug] env = MESA_DISK_CACHE_DATABASE_NUM_PARTS=…` line still overrides it. The parts `part1`…`part49` already on disk stay
unused (at most 32 MiB).

The other candidates of the task (checked in the code):
- the client's `uncached` descriptors — Wine (`server_get_unix_fd`) closes them after each call (`needs_close`), and the
  0994 census shows `uncached=0`; descriptors passed with `SCM_RIGHTS` (0110) land in the descriptor table and are closed or
  kept in the cache (38 pinned) — no leak in the code;
- image and section views: 0870 releases image descriptors (the `released image-view fd` lines), the 0994 census —
  `image=0 section=0`;
- DXVK 2.6: no state cache (removed in DXVK 2.0), logs on stderr;
- FAudio/FFmpeg: open files only through Wine (server descriptors);
- `.prx`/`.so` modules: loaded by the system's loader, the descriptor closed once mapped;
- sockets/pipes: per Wine thread (the request channels of the in-process server); per Lobato they do not count against the
  file limit.

## 3. The descriptor map (patch 0031, diagnostics)

The title asks the kernel for its descriptors (`sysctl kern.proc.filedesc`) and logs (numbers only):
```
PW_WINE64 fdmap why=<start|alive|emfile|exit> total=… vreg=… vdir=… vother=… shm=… socket=… pipe=… fifo=… kqueue=… other=…
PW_WINE64 fdmap groups <key>=<n> …   (up to 20 groups, 5 a line, then others=<n>)
```
A file's key: the last two directory names and the extension, digit runs folded to `#` (e.g.
`SinglePlayer/CookedPCConsole/*.upk`, `radv_builtin_shaders/part#/*.db`), directories with `(dir)`, sockets `(socket unix
stream)`, pipes `(pipe)`, shared memory `(shm)` — no full paths. When: at the first `alive` line and every 30 after it
(≤ 20 maps), at the first "Too many open files" and at the game's end; when the kernel does not answer —
`PW_WINE64 fdmap why=… unavailable errno=…`. New title imports: `sysctl`, `strrchr`.

## 4. Artifacts, checksums, deployment, rollback

| Fork patch | SHA-256 |
| --- | --- |
| `0031-ps5steam-a-map-of-the-title-s-descriptors-from-the-k.patch` (sysophelper) | `38f5db39c88810e44577a63cf2bca1da44f21d95279dd7ca1be10f1600b84cf9` |
| `0032-ps5steam-RADV-s-built-in-shader-cache-in-one-part-tw.patch` (sysophelper) | `68f36e0458625a67abdc24d94d861d25dead04ef17edf0995c93e382c926d43f` |

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `91e1eb746ae124853b5536a1d8d9afbf5b9bc8702dcb1a4350f567670cbcc033` | 173 993 B, build id `2e092778ce47f7b2f214d26862193f3775c3efe9` (`.9`: `7c2350ae…e07e`) |
| Wine modules (37) | as in `.9` | byte for byte (Wine series 104 unchanged) |
| package `ps5steam-runtime-0.2.0-ps5steam.10.zip` | `1489293b93fbc3ba758215accf71541ce66993c482703bceead0ccffd7bf6d08` | 243 338 756 B (628 867 833 B unpacked); manifest `9f83e7d133d7f7c1e6aa90201435010c67a9c4219d9852167a374493fa03eb49` |
| template `ps5steam-template-0.2.0-ps5steam.10.zip` | `244ffe30c0956da9c46fd2fe265a8b99a87594037433bd8946d296d0945557da` | 1 918 files (content as `.9`) |
| lock `UPSTREAM-0.2.0-ps5steam.10.json` (in the package folder) | `acc1d72ba518a282ef50b87b6b20a1d08991ccb915bf1d661c2216716d96a8ab` | |

Reproducibility: two title builds, `wine-ps5` with the new series (37 modules matching the pins), two `template-overlay`,
two `package` — identical checksums. The `.9` artifacts (package `a3c7e670…a96b`) and older untouched; the `.9` build
inputs: `.toolchain/runtime/archive/0.2.0-ps5steam.9-build/`.

1. With the user's consent, app closed, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
   `PS5_HOST=$PS5_HOST make deploy-runtime` (from the main tree). Sent: `eboot.bin`, the manifest, patch sources; the `.10`
   template — a new folder.
2. **Rollback to `.9`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.9/UPSTREAM-0.2.0-ps5steam.9.json` (first `--dry-run`). A `PROGRESS.md` entry.
3. To compare without a rollback: `[debug] env = MESA_DISK_CACHE_DATABASE_NUM_PARTS=50` in Arkham's profile restores `.9`'s state.

## 5. Host checks

- On the Mac: `test_pw_file_limits` (group keys: a game path, Mesa database parts `part#`, a directory, no extension/path, a
  long extension; groups and their order, kinds, the 64-group limit), `test_pw_hid_ps5` — OK.
- Title (Docker): the fork's tests OK; new imports `sysctl`, `strrchr`. Wine PS5: series 104, modules as in `.9`.
- Project tests: `tests.test_runtime10` (lock, patches, the `fdmap` lines, the Mesa variable, RADV's strings in the
  release's `libvulkan.prx`, docs, artifacts), `tests.test_runtime09`, `tests.test_runtime_build`, `tests.test_runtime_deploy`,
  `tests.test_runtime_prospero` — results in the report. `runtime_deploy.py --dry-run`: `.10` (2 366 + 1 919) and, with the `.9` lock, `.9`.
- Not possible on the host: `kern.proc.filedesc` on the PS5 (whether the kernel answers a title) — trial F1.

## 6. PS5 trials (one question = one check)

- F1. Does the log have `PW_WINE64 fdmap why=start total=…` (not `unavailable`)?
- F2. Arkham Origins: do a new game and loading a save work without "Fatal error! ?INT?Version.ID…"?
- F3. Is the log free of `Too many open files`, with the highest `files=` in `alive` clearly below 281 (e.g. ~180)?
- F4. Copy the `PW_WINE64 fdmap groups …` lines of `why=alive` after loading (the largest groups) and of `why=exit`.
- F5. If the game still fails: copy `fdmap why=emfile` and its `groups` from that moment.
- R1. A.D. 2044, GRIP — as on `.9` (RADV's built-in shaders from one database part; the first start may compile more).

## 7. Confidence and risks

- **The cause of 100 files (the `radv_builtin_shaders` database): high**, from Mesa's code and the strings in the
  release's RADV; **whether it is enough for Arkham: medium** — about 100 of the 174 new files are this database, I do not
  know the rest (the F4 map will tell).
- `NUM_PARTS=1`: the whole 32 MiB database in one part (`mesa_cache.db`); compaction when full concerns one part; no effect
  on RADV's main shader cache (multi-file).
- The descriptor map: `sysctl` may be unavailable to a title on the PS5 (`unavailable errno=…`) — then the `.8/.9`
  census remains.
