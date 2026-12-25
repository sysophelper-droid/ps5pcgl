# Network access (web and FTP imports)

[Polska wersja](../LAN_ACCESS.md)

Build for PS5 testing. This branch restores the Network access switch.
Enable it to browse files, import new games and add files to existing games.
Both services run only while the app is open. [Local games](LOCAL_GAMES.md)

**Only enable access on a trusted network.** Anyone with the code can add files to game folders,
including executables. Turn access off after transferring files. HTTP and FTP are unencrypted.

## 1. On the console

Settings > Library and downloads > **Network access** (Off / On).

| Behaviour | Details |
| --- | --- |
| Default | Off at every app start; the choice is not saved |
| Switching on | The server starts at once; the description panel shows the address `http://<console IP>:<port>/`, a QR code for the web address, the FTP address and a shared **6-digit pairing code** |
| Pairing code | Random, new at every switch-on; never reaches logs or diagnostics |
| Game start | Switching on is blocked during launch. Before runtime handoff the UI requests shutdown and waits for the worker to finish its writes. The launch fails as busy if the acknowledgement takes 10 seconds. Turning the server back on after a launch requires a new pairing code. |
| Switching off / leaving the app | Switching off closes the listening socket immediately. The settings row shows “Stopping…” while the background worker cancels the request and finishes any filesystem operation already underway. The address and code clear immediately. Browser sessions expire at shutdown. |
| Start failure | If web startup fails, the row stays “Off”. If FTP startup alone fails, the panel shows “FTP unavailable” and the web page stays active. |
| Port | First free of 9040–9049 (9030–9039: GOG sign-in page, 9022: diagnostics) |

While running the description also shows "Receiving a file from the browser" and the lock after wrong codes.

## 2. The page in the browser

The console serves the HTML, CSS, script, Barlow fonts and Christmas background. The page uses the Steam, Epic,
GOG and Christmas palettes from `ui_theme.h`. While the tab is visible and idle it checks the console theme
every 5 seconds. Theme changes preserve pairing and transfers. The `Accept-Language` header selects
Polish or English, with the app language as fallback. The page uses the built-in `lan.web.*` catalogue.

1. **Pairing code** — a right code gives a session cookie (`pcgl`, 128 random bits, `HttpOnly`, `SameSite=Strict`, no expiry
   date) and a separate CSRF token. The page keeps the token in tab storage scoped to the address and port, so reloading
   that tab preserves pairing. **5 wrong codes → 60 s lock** for everyone. Up to 4 pairings remain active (oldest evicted).
2. **Drives** — internal storage, USB 1–8, extended storage, M.2 SSD: free space and space "for games" = free − the app's
   reserve (`APP_PATHS_CONSOLE_RESERVE` 60 GiB on `/data`, `STORAGE_EXT_RESERVE` 16 GiB on `/mnt/ext*`) − 64 MiB. Internal
   storage only when the private folder lies in `/data` (like `APP_PATH_LOCAL`).
3. **Import a game** — choose the drive, a new folder name, and the game folder or individual files. The
   browser declares the number of files when it creates the import. Each file streams to an exclusive temporary file
   `.pcgl-upload-v2-<32 hex digits>.pcgl-part` directly in the drive's `ps5pcgl-import` directory. Internal storage uses the same
   directory under the private app folder. Once synced, each file is published inside the named import and recorded in its
   in-memory manifest.
4. **Ready to add** — the browser offers **“Add as a local game”** after all declared files are stored and the tree for its
   paired import is validated in this server run. Add rechecks the full tree against the manifest and returns 409 if any file
   is missing, changed, unexpected or unreadable, or if the walk fails. The folder moves within the same drive to `APP_PATH_LOCAL/<name>` or
   `<drive>/Games/<name>`. The scan picks the byte-order first case variant of `Games`, which must be a real directory.
   Add creates `Games` only when no variant exists. Add refuses an existing folded `data/<name>` or `usb/<name>` key,
   including across USB and extended-storage roots and in the local ID registry. After publication the app syncs both
   parent directories where supported and requests a library rescan. For exFAT volumes identified by `statfs`, completion
   checks compare the file name, size and modification time to the whole second. For FAT metadata, the check allows a
   difference of up to 2 seconds. FAT32 volumes are ineligible as game targets. At startup the server removes recognized
   staging files from the top level of the import directory. It also retries removal of a staging name left by a link
   publication. The file becomes accessible over FTP once the second name is removed.
5. **Browse files** — select a drive and the `Games` or `ps5pcgl-import` tab. Open a directory by clicking its name.
   Use the drive or folder name in the path bar to go back. The list shows up to 256 entries per page and file sizes.
   Choose **Refresh** after changing drives or finishing an FTP transfer. Expand **Local games** to see games
   discovered by the library scan.
6. **Add files** — open an existing game folder in `Games` and optionally a subfolder. Choose files or a folder
   and click **Send to the console**. Adding a folder keeps its name. For a new game import the selected folder name
   becomes the suggested game name. There is no need to add the game to the library again.
   Each completed file stays on disk. A name conflict stops the transfer and preserves the existing file.

## 3. Security

| Threat | Protection |
| --- | --- |
| Access from outside the home | Socket only on the console's private IPv4 (never `0.0.0.0`), connections only from the same /24 network (others closed without an answer), the server runs only with the switch on |
| Guessing the code | 6 digits, 5 tries, then a 60 s lock; constant-time comparison |
| CSRF / other sites | The `SameSite=Strict` cookie and `X-PCGL-Token` are both required on every authenticated API request, including `/api/state` and `/api/session`. If supplied, `Origin` must match the LAN server. |
| DNS rebinding | The `Host` header must be exactly `<IP>:<port>` (else 421) |
| Paths | New names use 1–120 ASCII bytes from `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`. Leading or trailing dots or spaces, Windows reserved names and the `.pcgl-part` suffix are rejected. Existing names under `Games` can contain UTF-8. A path within an import or below `Games` has up to 16 components and fewer than 512 bytes. |
| Links | PS5 checks the directory chain with `lstat`, compares the device and inode with the open descriptor via `fstat` and uses `O_NOFOLLOW`. Temporary files have random names and use `O_EXCL`. The server reopens the destination before publication and rejects occupied names. |
| Write scope | Web and FTP allow imports and creation of new files and subfolders in existing games. Remote deletion, renaming, downloading and overwriting are unavailable under `Games`. Creating a top-level game in `Games` requires a verified import. |
| Full drive | A fresh space probe on the destination descriptor must succeed and show usable space before creating any file or directory. `Content-Length`, the storage reserve and metadata count against that space. The worker rechecks space during long writes. |
| Resources | HTTP serves one connection at a time (backlog 8). First byte within 2 s and complete headers within 10 s of accept. Uploads get a 30 s grace period and must sustain 64 KiB/s per 30 s window. They also have a total deadline of 30 s plus declared size divided by 64 KiB/s. HTTP limits include 8 KiB of headers, a 2 KiB request line, 48 headers and a 256 B login body. Web and FTP share limits of 32 active imports, 8,192 file manifest slots and 16,384 file and directory creations per server run. A single import can create up to 8,192 subdirectories. Each file transfer connection has a 256 KiB buffer from `memory_budget`. |
| Content injection | Fixed pages, HTML-escaped texts, data in JSON with `<>&'"` escaped, the script inserts names only as `textContent`; CSP `default-src 'none'; script-src 'self'; …`, `X-Frame-Options: DENY`, `nosniff`, `no-referrer`, `no-store` |
| Eavesdropping | **Plain HTTP without encryption** — trusted home network only (said on the page and in the console's description) |
| Privacy | No telemetry; diagnostics include only codes and numbers |

## 4. Diagnostics

Event `local.scan` ([LOCAL_GAMES.md](LOCAL_GAMES.md) §6), codes and numbers only:

| `result` | Meaning | `error_number` |
| --- | --- | --- |
| 40 | server start failed | errno (`EADDRNOTAVAIL` no local network, `EADDRINUSE` ports busy) |
| 41 | server started | 0 |
| 42 | socket error while running (server stopped) | errno |
| 43 | server stopped | number of stored files |
| 44 | stop requested for game launch | 0 |
| 45 | FTP startup failed, web stays active | errno |

In builds with a log host, the local library scan runs a read-only probe even with network access off.
`local.scan 46` with value 128 indicates checked paths. The old probe reported libkernel exports.
PS5 logs showed a zero mask, `EINVAL` opening USB (111) and `ENOSYS` reading internal storage metadata (102).
The native app now uses ordinary filesystem operations without `*at` calls.

Codes follow `100 + 10 × index + stage`. Index 0 is internal, 1–8 USB, 9 extended storage and 10 M.2.
Stage 0 gives the ordinary scan status. Stages 1–4 give 0 or errno for opening the mount, reading metadata,
opening the import parent and checking space. Stage 5 opens the mount root and reads up to the first four
entries, skipping `.` and `..`. It reports 0 even for an empty directory, or errno if opening or reading fails.
Compare `110–115` for USB 1 and `200–205` for M.2 with `storage.target`. Read-only checks do not verify writes.

## 5. Limitations

- The page refuses an upload selection with names outside the allowed ASCII set. Copy a game with such names over USB.
- An interrupted file must be sent from the start. The browser accepts one write at a time. During an FTP upload, the web page reports busy if you try to write or add a game.
- A subnet other than the console's /24 (e.g. a phone on a guest network) is refused.
- The manifest expires when the server stops. Incomplete folders stay in staging and can be removed manually.
- The PS5 app lacks an atomic no-replace rename. HTTP and FTP share a writer lock. An independent program
  could change a directory or file between the final check and the operation. Avoid modifying the same folders
  with other tools during a transfer.

## 6. Tests

`tests/test_lan_web.py` and `tests/test_lan_ftp.py` use real loopback sockets and temporary directories.
`tests/test_lan_console.py` repeats both suites using the PS5 path implementation and simulates an unknown
link count (0 in place of 1, as on PFS). Coverage includes both drives,
storage changes, pairing, traversal attempts, name checks, interrupted writes and import integrity.
`tests/test_ui_bridge.py`, `tests/test_app_shell.py` and `tests/test_ui_screens.py` check settings, themes
and server shutdown. M.2, USB exFAT, both protocols and game launch still require separate testing on the console.

## 7. FTP access

Turn on **Network access** and use the FTP address shown in the panel. In FileZilla, select plain FTP.
Keep the default passive mode, **Auto** transfer type and default connection count. In Windows File Explorer, enter the
FTP address in the address bar. In either client, enter user `ps5` and **the same 6-digit code as in the browser**.

| Setting | Value |
| --- | --- |
| Control port | First available TCP port from 9050–9059. The panel shows the selected port. |
| Data port | One TCP port from 9060–9069 for each transfer or listing (`PASV` / `EPSV`). The data socket accepts only the control connection's IPv4 address. |
| Visible storage | `/internal`, `/usb0`–`/usb7`, `/extended` and `/m2`, depending on availability. Each exposes only its import directory and, when present, the local games root under `Games`. |
| Import directory | Under `/<storage>/ps5pcgl-import/`, you can make folders, upload and download files, rename entries, and delete files or empty folders. Under `Games/<existing game>/` you can browse files, upload new files (`STOR`) and create subfolders (`MKD`). |
| Pairing | The console's private IPv4 address and its /24 subnet only. Five failed attempts across HTTP and FTP lock pairing on both protocols for one minute. |
| Limits | Three control sessions and one data connection per session. One writer per file path. Commands are limited to 1024 bytes including CRLF and 131,072 commands per session. Sign-in has 30 s, idle control 120 s, a passive port 15 s and idle data 30 s. A file transfer can run as long as it averages at least 64 KiB/s in each 60 s window. |

FTP applies the web import naming rules. Filesystem operations use directory descriptors and skip links.
`STOR` exclusively creates a temporary file. It checks the space reserve before writing, at most 64 MiB apart, and before
publishing the completed file under an available name. Both `TYPE A` and `TYPE I` preserve the file bytes in either direction.
`ABOR` cancels a transfer and removes the temporary file while the session stays open. Switching Network access off,
exiting the app or starting a game closes both services. FTP runs unencrypted on a trusted home network.

Upload the whole game folder as a new folder under `/<storage>/ps5pcgl-import/`. When the FTP queue finishes, open the web
page, pair with the code on the console and refresh the imports list. Choose **Add as a local game** next to the folder and
enter the total number of files in the original folder, including its subfolders. Add verifies the count and entire tree
against the same manifest of completed files and created subfolders used for web uploads. Empty subfolders created by
this import are preserved. Subfolders outside the manifest block Add. Add the folder before switching off Network access.
Files in an active FTP import can be renamed within that import.

`tests/test_lan_ftp.py` covers passive transfers, transfer cancellation and imports with subfolders. PS5 trials with
FileZilla and Windows File Explorer are pending, including uploading to an exFAT USB drive and adding the game.
