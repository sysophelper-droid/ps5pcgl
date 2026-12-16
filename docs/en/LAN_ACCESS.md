# Network access (web page for importing games)

[Polska wersja](../LAN_ACCESS.md)

Status: 1.4.5 (test), implemented on the host 2026-12-15; console trials: [LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md)
(working document, not in the public repository). Module: `src/lan_web.c` (`lan_web.h`), wired in `src/ui_bridge_net.c`.

A browser on a computer or phone in the same home network sends games to the console into a **new import folder** and adds
them as local games ([LOCAL_GAMES.md](LOCAL_GAMES.md)). It works **only** while the player has switched it on and the app is
open. FTP: not in this version (to be done separately).

## 1. On the console

Settings > Library and downloads > **Network access** (Off / On).

| Behaviour | Details |
| --- | --- |
| Default | Off at every app start; the choice is not saved |
| Switching on | The server starts at once; the description panel shows the address `http://<console IP>:<port>/`, a QR code of that address and a **6-digit pairing code** |
| Pairing code | Random, new at every switch-on; never reaches logs or diagnostics |
| Game start | Switching on is blocked during launch. Before runtime handoff the UI requests shutdown and waits for the worker to finish its writes. The launch fails as busy if the acknowledgement takes 10 seconds. Turning the server back on after a launch requires a new pairing code. |
| Switching off / leaving the app | Switching off closes the listening socket immediately. The settings row shows “Stopping…” while the background worker cancels the request and finishes any filesystem operation already underway. The address and code clear immediately. Browser sessions expire at shutdown. |
| Start failure | The row stays "Off", description: no local network or ports busy; choosing it again retries |
| Port | First free of 9040–9049 (9030–9039: GOG sign-in page, 9022: diagnostics) |

While running the description also shows "Receiving a file from the browser" and the lock after wrong codes.

## 2. The page in the browser

The page is built into the app (HTML + the `/app.js` script, no external resources), in Polish or English following the
`Accept-Language` header (otherwise the app language). Texts come from the built-in catalogue (`lan.web.*`, protected like
`lan.page.*` — a community language file cannot change them).

1. **Pairing code** — a right code gives a session cookie (`pcgl`, 128 random bits, `HttpOnly`, `SameSite=Strict`, no expiry
   date) and a separate CSRF token. The page keeps the token in tab storage scoped to the address and port, so reloading
   that tab preserves pairing. **5 wrong codes → 60 s lock** for everyone. Up to 4 pairings remain active (oldest evicted).
2. **Drives** — internal storage, USB 1–8, extended storage, M.2 SSD: free space and space "for games" = free − the app's
   reserve (`APP_PATHS_CONSOLE_RESERVE` 60 GiB on `/data`, `STORAGE_EXT_RESERVE` 16 GiB on `/mnt/ext*`) − 64 MiB. Internal
   storage only when the private folder lies in `/data` (like `APP_PATH_LOCAL`).
3. **New game into the import folder** — choose the drive, a new folder name, and the game folder or individual files. The
   browser declares the number of files when it creates the import. Each file streams to an exclusive temporary file
   `.pcgl-upload-<32 hex digits>.pcgl-part` directly in the drive's `ps5pcgl-import` directory. Internal storage uses the same
   directory under the private app folder. Once synced, each file is published inside the named import and recorded in its
   in-memory manifest.
4. **Import folders** — the browser offers **“Add as a local game”** after all declared files are stored and the tree for its
   paired import is validated in this server run. Add rechecks the full tree against the manifest and returns 409 if any file
   is missing, changed, unexpected or unreadable, or if the walk fails. The folder moves within the same drive to `APP_PATH_LOCAL/<name>` or
   `<drive>/Games/<name>`. The scan picks the byte-order first case variant of `Games`, which must be a real directory.
   Add creates `Games` only when no variant exists. Add refuses an existing folded `data/<name>` or `usb/<name>` key,
   including across USB and extended-storage roots and in the local ID registry. After publication the app syncs both
   parent directories where supported and requests a library rescan. Startup cleans recognized regular upload temporaries
   with one link, only at the top level of the import directory on each available drive.
5. **Local games** — list of local game names (text only).

## 3. Security

| Threat | Protection |
| --- | --- |
| Access from outside the home | Socket only on the console's private IPv4 (never `0.0.0.0`), connections only from the same /24 network (others closed without an answer), the server runs only with the switch on |
| Guessing the code | 6 digits, 5 tries, then a 60 s lock; constant-time comparison |
| CSRF / other sites | The `SameSite=Strict` cookie and `X-PCGL-Token` are both required on every authenticated API request, including `/api/state` and `/api/session`. If supplied, `Origin` must match the LAN server. |
| DNS rebinding | The `Host` header must be exactly `<IP>:<port>` (else 421) |
| Paths | Names only from a safe ASCII set `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`, 1–120 bytes, no dot/space at the start or end, no reserved Windows names and no `.pcgl-part`; file path: ≤ 16 levels, < 512 bytes, no `..`, no absolute paths or empty components |
| Links | Each path component is opened from a verified directory descriptor with `O_DIRECTORY\|O_NOFOLLOW` and checked with `fstat`. The app creates random temporary names with `O_EXCL` and rejects an existing publication target. |
| Writing outside the import | Upload and validation use the directory descriptors of the selected mount and the import created by this pairing. Cleanup uses directory descriptors and never follows links. |
| Full drive | A fresh space probe on the destination descriptor must succeed and show usable space before creating any file or directory. `Content-Length`, the storage reserve and metadata count against that space. The worker rechecks space during long writes. |
| Resources | One connection at a time (backlog 8). First byte within 2 s and complete headers within 10 s of accept. Uploads get a 30 s grace period and must sustain 64 KiB/s per 30 s window. They also have a total deadline of 30 s plus declared size divided by 64 KiB/s. Limits include 8 KiB of headers, a 2 KiB request line, 48 headers, a 256 B login body, 32 active imports, 8,192 planned files and 16,384 file and directory creations per server run. The upload buffer uses 256 KiB from `memory_budget`. |
| Content injection | Fixed pages, HTML-escaped texts, data in JSON with `<>&'"` escaped, the script inserts names only as `textContent`; CSP `default-src 'none'; script-src 'self'; …`, `X-Frame-Options: DENY`, `nosniff`, `no-referrer`, `no-store` |
| Eavesdropping | **Plain HTTP without encryption** — trusted home network only (said on the page and in the console's description) |
| Privacy | No telemetry; the module logs nothing — the code, tokens, file names and addresses never leave it |

## 4. Diagnostics

Event `local.scan` ([LOCAL_GAMES.md](LOCAL_GAMES.md) §6), codes and numbers only:

| `result` | Meaning | `error_number` |
| --- | --- | --- |
| 40 | server start failed | errno (`EADDRNOTAVAIL` no local network, `EADDRINUSE` ports busy) |
| 41 | server started | 0 |
| 42 | socket error while running (server stopped) | errno |
| 43 | server stopped | number of stored files |
| 44 | stop requested for game launch | 0 |

## 5. Limitations

- The page refuses an upload selection with names outside the allowed ASCII set. Copy a game with such names over USB.
- No resuming of a broken file and no parallel uploads (one connection at a time).
- A subnet other than the console's /24 (e.g. a phone on a guest network) is refused.
- The manifest expires when the server stops. Incomplete folders stay in staging and can be removed manually.
- On FreeBSD volumes that require a checked rename, an independent filesystem writer can race the last destination check.
  A target whose kernel rejects descriptor-relative operations is unavailable for web import.
- FTP: outside the scope of this version.

## 6. Tests

`tests/test_lan_web.py` (ASan/UBSan, real sockets on loopback, temporary folders as drives), `tests/test_qr.py` (QR code of
the address), `tests/test_ui_bridge.py` (stop acknowledgement, switch and launch interleaving),
`tests/test_app_shell.py` and `tests/test_ui_screens.py` (Settings row). The verification notes cover results and console trials. [LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md)
