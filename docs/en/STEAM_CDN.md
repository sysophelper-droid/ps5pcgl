# Steam CDN client and chunk processing — task 42 (WP-C)

[Polska wersja](../STEAM_CDN.md)

Status 2026-10-25: **implemented and checked on the host** (ASan/UBSan tests, a trial against the
real Steam CDN from the Mac). Not yet run on the PS5 — trial list in
STEAM_CDN_VERIFICATION.md. Protocol basis:
STEAM_DEPOT_PROTOCOL.md §3, §5, §7, §8, §10.

## Scope

| File | Role |
| --- | --- |
| `src/steam_cdn.c` | HTTP/1.1 keep-alive client over `steam_transport` (TLS 1.2, public CA bundle), CDN paths, `steam_chunk_process` |
| `src/steam_cdn.h` | shared contract + backward-compatible WP-C extensions (“API” section) |
| `src/steam_lzma.{c,h}` | the only compilation unit of LZMA SDK 25.01 (`LzmaDec`), raw LZMA1 decoder for “VZa” |
| `src/steam_zstd.{c,h}` | the only compilation unit of the zstd v1.5.7 decompressor for “VSZa” |
| `third_party/lzma/`, `third_party/zstd/` | exact upstream files + `UPSTREAM.json` (SHA-256 of every file) |
| `scripts/network_deps.py` | `verify_vendor()` — hash check of miniz, LZMA and zstd on every TLS/native build |

The module sends nothing over the network except `GET` requests to the CDN host, writes nothing to disk
and emits no diagnostics (the caller does — the WP-D download manager, table below).
All files have the `steam_` prefix, so the non-interactive payload skips them; the
interactive and native variants compile them automatically. No `sce*` calls.

## API

```c
SteamCdn *steam_cdn_create(const SteamCdnServer *server,atomic_int *cancelled); /* bez łączenia */
void steam_cdn_destroy(SteamCdn *cdn);
int steam_cdn_get(SteamCdn *cdn,const char *path,size_t limit,unsigned char **body,size_t *size,int *status);
int steam_cdn_get_into(SteamCdn *cdn,const char *path,unsigned char *buffer,size_t capacity,size_t *size,int *status); /* rozszerzenie */
unsigned steam_cdn_retry_after(const SteamCdn *cdn);                              /* rozszerzenie */
void steam_cdn_stats(const SteamCdn *cdn,SteamCdnStats *out);                     /* rozszerzenie */
int steam_cdn_manifest_path(uint32_t depot,uint64_t gid,uint64_t code,char *out,size_t capacity);
int steam_cdn_chunk_path(uint32_t depot,const unsigned char sha[20],char *out,size_t capacity);
int steam_chunk_process(const unsigned char *data,size_t size,const unsigned char key[32],
                        const SteamChunkRef *ref,unsigned char *scratch,unsigned char *out);
int steam_chunk_process_inplace(unsigned char *data,size_t size,const unsigned char key[32],
                                const SteamChunkRef *ref,unsigned char *out);          /* rozszerzenie 2026-10-25 */
#define STEAM_CHUNK_MAX_SIZE (16u*1024u*1024u)                                     /* rozszerzenie */
```

One `SteamCdn` = one persistent connection; one object per download thread (the object is not
shared between threads). `cancelled` is checked in every IO loop.

### Behaviour of `steam_cdn_get` / `steam_cdn_get_into`

- The path must start with `/depot/` and have 8–2048 ASCII characters `0x21..0x7e` (no spaces,
  CR/LF). A CDN token (`?token`) can be appended to the path. Bad arguments: `STEAM_IO_PROTOCOL`
  without connecting; `limit`/`capacity` 0 too.
- The connection is created lazily on the first request. Before reuse it is checked whether
  the server has closed it or sent unsolicited bytes (`steam_tls_pending`); if
  so — a new connection (not counted as a retry).
- **One retry:** when a reused connection is closed before the first byte of the response
  arrives (a race with closing an idle connection), the request is sent
  once more on a new connection (`stats.reconnects`). A fresh connection, an interruption during
  headers or body, a timeout and cancellation are not retried — WP-D decides
  (server rotation, research §7).
- Request (minimal headers): `GET <path> HTTP/1.1`, `Host: <vhost>`,
  `User-Agent: PS5Steam/1`, `Accept: */*`, `Accept-Encoding: identity`, `Connection: keep-alive`.
- DNS/SNI/`Host:` host = `vhost` (when empty — `host`), lower-cased, only
  `[a-z0-9.-]`, < 128 characters. **Always HTTPS:443**, also for `https_support` “optional”
  (the `https` field is ignored). Wave 4 review: `steam_native_cdn_servers` rejects “unavailable”
  servers, servers without the field go to the end of the list (`https` 0), and the download manager
  uses them only when no HTTPS server is available.
- Timeouts: connection+TLS 10 s, headers 10 s from sending, body 60 s from headers (SteamKit).
- Response: status `HTTP/1.0|1.1 NNN`, headers ≤ 8 KiB and ≤ 64 lines, no NUL/control
  characters, no line folding. Rejected (`STEAM_IO_PROTOCOL`): `Content-Length` together with
  `Transfer-Encoding`, conflicting repeated `Content-Length`, a transfer encoding other than
  `chunked`, `Content-Encoding` ≠ `identity` for 2xx, 1xx statuses, a 2xx body without
  `Content-Length` and without `chunked` (**we never read “until close”**). Headers exceeding the limit:
  `STEAM_IO_LIMIT`.
- **2xx:** `Content-Length` > `limit` → `STEAM_IO_LIMIT` before reading the body (connection
  closed). `steam_cdn_get` allocates exactly as many bytes as the server stated (managed
  memory; for an empty body 1 byte, `*size=0`); `limit` is additionally capped at
  64 MiB. `chunked` is accepted (with extensions and ≤ 32 trailers), with the same limit.
  Decision: the design document requires `Content-Length`; we also accept `chunked`, because it gives
  an equally unambiguous message boundary (the ban concerns bodies read until close). The real
  Steam CDN in the host trial sent `Content-Length`.
- **Other statuses** (3xx/4xx/5xx): result 0, `*status` set, `*body=NULL`, `*size=0`.
  A body up to 64 KiB is read and discarded so that the connection can be reused;
  larger or unframed — the connection is closed. `Retry-After` (seconds, max. 3600)
  available through `steam_cdn_retry_after()` (HTTP date → 0).
- `Connection: close` or HTTP/1.0 without `keep-alive` → close after the response.
- Codes: 0, `STEAM_IO_CANCELLED` (-2), `STEAM_IO_CERTIFICATE` (-3), `STEAM_IO_DNS` (-4),
  `STEAM_IO_TIMEOUT` (-5), `STEAM_IO_PROTOCOL` (-6), `STEAM_IO_LIMIT` (-7, also out of memory),
  `STEAM_IO_ERROR` (-1, dropped connection). After every error the connection is closed and
  `*status` = 0.

### Paths

- `steam_cdn_manifest_path`: `/depot/<depot>/manifest/<gid>/5/<code>`; for `code==0`
  `/depot/<depot>/manifest/<gid>/5` (SteamKit behaviour; DepotDownloader treats code 0 as
  an error — the caller decides). `depot==0` or `gid==0` → -1/`EINVAL`; buffer too small →
  -1/`ENAMETOOLONG` and an empty result. Unsigned decimal numbers.
- `steam_cdn_chunk_path`: `/depot/<depot>/chunk/<40 hex characters, lower case>`.

### `steam_chunk_process`

Order: size checks → AES-256 (IV encrypted with ECB in the first 16 bytes, the rest
CBC + PKCS#7, `steam_symm_decrypt`) → format detection → decompression to exactly
`size_original` → Adler-32 with seed 0 == `ref->checksum` → SHA-1 == `ref->sha`.

| Condition | Result |
| --- | --- |
| `size_original` 0 or > `STEAM_CHUNK_MAX_SIZE` | `STEAM_IO_PROTOCOL`, `out` untouched (buffer size unknown) |
| `size` ≠ `size_compressed`, `size` < 32, not a multiple of 16, > 16 MiB | `STEAM_IO_PROTOCOL` |
| wrong key / PKCS#7 / plaintext < 16 B / unknown magic | `STEAM_IO_PROTOCOL` |
| “VSZa” | `VSZa` + CRC-32 + zstd frame(s) + CRC-32 + u32 size (== `size_original`) + u32 unknown (ignored) + `zsv`; a sum of content sizes declared in all frames (`ZSTD_findDecompressedSize`, skippable frames = 0) different from `size_original` → rejected before decoding; the whole input must be a sequence of complete frames (skippable frames allowed at the start and end, and several data frames) |
| “VZa” | `VZa` + 4 B (CRC/timestamp, ignored) + 5 B LZMA properties + raw stream + CRC-32 + i32 size (== `size_original`) + `zv`; `lc+lp ≤ 8`; the dictionary size from the properties is not allocated (output buffer = dictionary); a match crossing the end of the output is truncated as in SteamKit; excess input after the output is filled is tolerated (integrity is ensured by Adler+SHA-1) |
| “PK\3\4” | ZIP with exactly one entry (EOCD, central directory, local header), method 0 or 8, no encryption and no ZIP64, size = `size_original`, deflate must consume exactly `comp_size` (miniz `tinfl` from `steam_inflate.c`) |
| no budget memory for the decoder context | `STEAM_IO_LIMIT` |
| any other error | `STEAM_IO_PROTOCOL`, `out` zeroed (`size_original` bytes) |

The copy of the HTTP request (the path may contain the manifest request code or the CDN token `?token`) is
wiped (`mbedtls_platform_zeroize`) right after sending; the module logs nothing.

The CRC-32 of the VZa/VSZa containers is not computed (as in SteamKit, `verifyChecksum:false`);
Adler-32 and SHA-1 from the manifest are a stronger check. Buffers: `data` = `size_compressed`,
`scratch` = `size_compressed` (decrypted container), `out` = `size_original`; they must not
overlap. Game content is not a secret, so `scratch` is not wiped; the key is not
copied (copies of the IV/AES context are wiped by `steam_crypto.c`).

## Memory and performance

- `SteamCdn` ≈ 8.6 KiB of managed memory (8 KiB header buffer). The TLS context and parsing
  145 CA certificates on every new connection are outside the budget (mbedTLS, libc) — keep-alive
  limits that to once per connection.
- LZMA decoder: probability table ≈ 28 KiB (lc+lp=4), max. ≈ 400 KiB (lc+lp=8).
  zstd: a context of ≈ 95–160 KiB created and freed for every chunk (the contract has no thread
  context; the cost is small compared with decompressing ~1 MiB). PK: `tinfl_decompressor` ≈ 11 KiB from the budget.
  Everything is freed before returning — the `memory_budget` counter returns to 0 (tests).
- Per download thread: `SteamCdn` + 2 × `size_compressed` + `size_original` (typically ~3 MiB for
  1 MiB chunks) + the decoder context temporarily. 4–8 threads fit in the headroom from
  CODEBASE_MAP §5 only after shrinking the cover cache (WP-D).
- `steam_chunk_process_inplace` (download manager pipeline): the same, but decrypts in place
  (`steam_symm_decrypt_inplace`: IV from ECB, then CBC with input = output, which Mbed TLS allows;
  plaintext from byte 16) — no `scratch` buffer, the content of `data` is destroyed. The
  `test_steam_chunk` test compares both variants on every case (identical result and output).
- Host throughput (M series, `-O2`, 1 MiB, one thread): VZa ≈ 43 MiB/s, VSZa (raw blocks,
  i.e. mainly AES+SHA-1+Adler) ≈ 255 MiB/s (previously 133 MiB/s with software AES).
  Hardware AES (2026-10-25, `tls_config.h`): on PS5 `MBEDTLS_AESNI_C` + `MBEDTLS_AES_USE_HARDWARE_ONLY`
  (the `x86_64-sie-ps5` target = Zen 2 predefines `__AES__`/`__PCLMUL__`; no CPUID and no software AES;
  GCM through PCLMUL), on the Apple arm64 host `MBEDTLS_AESCE_C`, other hosts unchanged. The AES-NI path
  is checked by a host test: the same configuration built for x86-64 (`-maes -mpclmul`)
  run under Rosetta 2 (SteamKit vectors). The TLS libraries are in `.toolchain/tls/<target>` keyed by
  the hash of `tls_config.h`: `python3 scripts/network_deps.py build host ps5` rebuilds both.

## Diagnostics (for the caller, WP-D)

The module emits no events. Proposed codes for the existing events `depot.failed` and
`download.state` (no paths, hosts, SHA, keys):

| Event | `result` (stage) | `error` |
| --- | --- | --- |
| `depot.failed` | 4201 connection to the CDN | `STEAM_IO_*` (-1…-8) |
| `depot.failed` | 4202 HTTP response (framing, limits, time) | `STEAM_IO_*` |
| `depot.failed` | 4203 HTTP status ≠ 2xx | status (100…599) |
| `depot.failed` | 4204 chunk processing | `STEAM_IO_PROTOCOL` / `STEAM_IO_LIMIT` |
| `depot.failed` | 4205 manifest download | `STEAM_IO_*` or status |
| `download.state` | 4210 keep-alive retry | `stats.reconnects` |

## External libraries

| Library | Version | Licence | Files | Archive (SHA-256) |
| --- | --- | --- | --- | --- |
| LZMA SDK (7-Zip) | 25.01, commit `5e96a8279489832924056b1fa82f29d5837c9469` | public domain (file headers) | `LzmaDec.c/.h`, `7zTypes.h`, `Precomp.h`, `Compiler.h`, `License.txt` | `723adfb79067f4f6611a12228017f8528a617b23ec5e1b55273732f534015069` (GitHub commit archive) |
| zstd | v1.5.7, commit `f8745da6ff1ad1e7bab384bd1f9d742439278e99` | BSD-3-Clause (chosen from BSD/GPL-2.0) | `lib/zstd.h`, `lib/zstd_errors.h`, 21 files of `lib/common`, 7 files of `lib/decompress`, `LICENSE` | `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3` (`zstd-1.5.7.tar.gz`, matching the official `.sha256`) |

Hashes of every file: `third_party/{lzma,zstd}/UPSTREAM.json`; `scripts/network_deps.py`
rejects a changed file (`Changed pinned <lib> source`). zstd is compiled with
`ZSTD_DISABLE_ASM` (without `huf_decompress_amd64.S`), `ZSTD_LEGACY_SUPPORT=0`, `ZSTD_TRACE=0`
(no weak symbols), `ZSTD_STRIP_ERROR_STRINGS`, `DEBUGLEVEL=0` (assertions off, so no
`__assert` import in the native variant; `lib/common/debug.c` is vendored but not
compiled — it would only export the global `g_debuglevel`). `ZSTD_malloc/calloc/free` (the
`zstd_deps.h` hook) lead to `memory_alloc/memory_calloc/memory_free`, and `XXH_NO_STDLIB` disables
`malloc` in the unused `XXH*_createState` — the unit imports no `malloc`/`calloc`/`free`
from libc, and all its global symbols have the prefix `ZSTD_`/`HUF_`/`FSE_`/`ERR_` (test). Upstream warnings are silenced only in
the units `steam_lzma.c`/`steam_zstd.c` (`#pragma clang diagnostic`). No upstream
build scripts were run. Rejected: xz/liblzma, `ZstdDec.c` from 7-Zip (research §8).

## Known limitations

- No handling of 3xx redirects and `GetCDNAuthToken` — the status goes to the caller (WP-D:
  403 → CM token → path with `?token`, research §2.3).
- No HTTP/2, pipelining or transfer compression (not needed for the Steam CDN).
- No TLS session reuse between connections (every new connection = a full handshake).
- Steam binary patches (VZip “d”, `ContentDeltaChunks`) — out of scope (research §6.3).
