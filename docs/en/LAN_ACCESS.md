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
| Game start | The server is stopped as when switching off (resources for the game, no writes to the drives while it runs); after the game the row shows Off — the player switches it on again (new code) |
| Switching off / leaving the app | The server stops, the port is free, an upload in progress is dropped (its `.pcgl-part` file removed), browser sessions expire |
| Start failure | The row stays "Off", description: no local network or ports busy; choosing it again retries |
| Port | First free of 9040–9049 (9030–9039: GOG sign-in page, 9022: diagnostics) |

While running the description also shows "Receiving a file from the browser" and the lock after wrong codes.

## 2. The page in the browser

The page is built into the app (HTML + the `/app.js` script, no external resources), in Polish or English following the
`Accept-Language` header (otherwise the app language). Texts come from the built-in catalogue (`lan.web.*`, protected like
`lan.page.*` — a community language file cannot change them).

1. **Pairing code** — a right code gives a session cookie (`pcgl`, 128 random bits, `HttpOnly`, `SameSite=Strict`, no expiry
   date: it dies with the server) and a CSRF token for the script. **5 wrong codes → 60 s lock** (for everyone). At most 4
   paired browsers at once (the oldest goes).
2. **Drives** — internal storage, USB 1–8, extended storage, M.2 SSD: free space and space "for games" = free − the app's
   reserve (`APP_PATHS_CONSOLE_RESERVE` 60 GiB on `/data`, `STORAGE_EXT_RESERVE` 16 GiB on `/mnt/ext*`) − 64 MiB. Internal
   storage only when the private folder lies in `/data` (like `APP_PATH_LOCAL`).
3. **New game into the import folder** — drive, name of the new folder, choice of the game folder (or single files), "Send to
   the console". Files go to `<drive>/ps5pcgl-import/<name>/` (internal storage: `<private folder>/ps5pcgl-import/`), one at
   a time, streamed straight to disk into `<file>.pcgl-part`, then `fsync` and a rename. Resuming broken files: none (the
   folder can be removed and sent again under another name).
4. **Import folders** — the folders in `ps5pcgl-import` of each drive with an **"Add as a local game"** button: the folder is
   moved (a rename on the same drive) into the local games root — `<USB>/Games/<name>` (the same folder the local games scan
   uses: of the entries matching `Games` case-insensitively the smallest by bytes, it must be a real folder; created only when
   nothing matches) or `APP_PATH_LOCAL/<name>` — and the "Local" library rescans (`LOCAL_CMD_RESCAN`). A game with the same
   name in the root → refused; a folder with an unfinished `.pcgl-part` file → refused with 409. After a rename (of a file and
   of the game folder) the parent folder is `fsync`ed. Leftover `.pcgl-part` files (e.g. a power loss during an upload) are
   removed below the import roots when the server starts (links are not entered).
5. **Local games** — list of local game names (text only).

## 3. Security

| Threat | Protection |
| --- | --- |
| Access from outside the home | Socket only on the console's private IPv4 (never `0.0.0.0`), connections only from the same /24 network (others closed without an answer), the server runs only with the switch on |
| Guessing the code | 6 digits, 5 tries, then a 60 s lock; constant-time comparison |
| CSRF / other sites | `SameSite=Strict` cookie + `X-PCGL-Token` header on every change; the `Origin` header (when present) must be the console's address |
| DNS rebinding | The `Host` header must be exactly `<IP>:<port>` (else 421) |
| Paths | Names only from a safe ASCII set `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`, 1–120 bytes, no dot/space at the start or end, no reserved Windows names and no `.pcgl-part`; file path: ≤ 16 levels, < 512 bytes, no `..`, no absolute paths or empty components |
| Links | Every folder checked with `lstat` (a link = refusal), the file opened with `O_NOFOLLOW`, existing files never overwritten |
| Writing outside the import | Uploads only into folders created in this server run; listing only of the direct subfolders of `ps5pcgl-import` |
| Full drive | `Content-Length` required and checked against free space minus the reserve before the first byte; `ENOSPC` while writing → the file goes |
| Resources | One connection at a time (backlog 8), so one upload at a time; headers ≤ 8 KiB, request line ≤ 2 KiB, ≤ 48 headers, login body ≤ 256 B, the first byte of a request within 2 s (an idle connection frees the slot fast), the whole head within 10 s, uploads dropped after 30 s without data; no `Transfer-Encoding` (501) or `Expect` (417); 256 KiB buffer through `memory_budget` |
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
| 44 | server stopped by a game start | 0 |

## 5. Limitations

- File names outside the ASCII set (e.g. Polish letters, Japanese characters) are skipped by the page ("Files skipped"
  counter); a game with such files needs copying over USB.
- No resuming of a broken file and no parallel uploads (one connection at a time).
- A subnet other than the console's /24 (e.g. a phone on a guest network) is refused.
- A game start stops the server (an upload in progress is dropped too); after the game it has to be switched on again.
- FTP: outside the scope of this version.

## 6. Tests

`tests/test_lan_web.py` (ASan/UBSan, real sockets on loopback, temporary folders as drives), `tests/test_qr.py` (QR code of
the address), `tests/test_ui_bridge.py` (`lan_web`), `tests/test_app_shell.py` (Settings row). Results:
[LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md).
