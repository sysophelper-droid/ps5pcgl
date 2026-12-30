# Offline installers

[Polska wersja](../OFFLINE_INSTALLERS.md)

## USB preparation

Create a `gameinstall/` folder at the root of an exFAT drive. Copy the `setup_*.exe` and all matching `setup_*-N.bin` parts there.
Each set can also go in its own `gameinstall/<game>/` subfolder. Keep the parts alongside the EXE. The list shows the product
name and version from the Inno Setup header when available. The destination picker shows the size of the unpacked game files from
the installer's file table, or "Size unknown" when the table could not be read.

## A game in one ZIP file

Copy `My Game.zip` to an exFAT USB drive or to `/data`. **Offline installers** checks the root, `Games/` on external
drives, `/data/ps5pcgamelauncher/local/` and `gameinstall/` including one level of subfolders. Choose **Scan drives again**
after changing drives. The list holds 32 items. The scan checks up to 64 archives per drive and up to 1,024 entries
per search root including subfolders.

The scan reads the file listing. It looks for a Windows EXE using the local game rules (up to six levels deep) or
a single BAT or CMD script. It skips common installer tools, mod and save folders, and launcher releases. The program
name is a hint. The library inspects the actual EXE after installation.

Select the **ZIP** entry. The picker shows the archive size, unpacked size and space available after the reserve
(60 GiB on `/data`, 16 GiB on extended storage). The space check also allows for directories and block rounding.
If all entries share one outer folder, its contents go directly into `<drive>/ps5pcgamelauncher/games/My Game/`.
The `__MACOSX` folder and `.DS_Store` files the Finder on a Mac adds are left out.
An existing folder stays untouched. **Delete game** removes the installed folder. The source archive stays in place
even after a failure or cancellation.

Single, unencrypted ZIP and ZIP64 archives can contain stored and Deflate files, including files over 4 GiB.
Limits are 1 TiB per archive, 512 GiB unpacked, a 500:1 ratio for the whole archive, 100,000 entries and a 16 MiB directory.
UTF-8 paths can use up to 512 bytes and 16 components after removing the shared outer folder. Windows and exFAT
naming rules apply. The app rejects links, absolute paths, `..`, duplicates and names that differ only in case.
It streams into a hidden folder and checks each file's size and CRC-32 before making the game available.
After a restart, reconnect the drive and select the archive again. The scan recovers space from marked
`.offline-XXXXXXXX` staging folders left by interrupted ZIP jobs.

## Install and launch

Open **Offline installers** from the library options menu or Settings. Select an installer and choose a destination drive.
The app checks the declared data size against the space available on that drive. **Downloads** shows progress and offers
pause and cancel. Resuming a paused job starts extraction again from the beginning.

After verification, the game appears in the **Local** library. Files from an Inno Setup installer go under
`<drive>/ps5pcgamelauncher/games/<installer name without .exe>`. Installation reports a conflict when the destination already
exists. A failed or cancelled installation removes the staging directory while the destination is available. Staging directories `.offline-XXXXXXXX` left
behind by an unplugged drive or a power cut are removed at the start of the next offline installation onto that drive. Offline
jobs live in memory for the duration of the app session.

A game installed from an installer has the library key `offline-data/<folder>` on internal storage or `offline-usb/<folder>`
on an external drive. The USB slot number is not part of the key, so the game keeps its ID when the drive is plugged into another port.

When the game includes `goggame-<id>.info`, the launcher uses its play task, including its working directory and arguments.
With several `.info` files (a game with DLC), it picks the base game (`gameId` equal to `rootGameId`), then a file with a play
task, then the smallest number.
Otherwise it chooses the launch file using the [local games rules](LOCAL_GAMES.md#12-offline-installers-and-launch-scripts).

## Inno Setup compatibility and limits

| Area | Support |
| --- | --- |
| Format | Inno Setup 5.2–5.6 and 6.0–6.7 layouts, including Unicode. Individual GOG releases still need console validation. |
| Compression | Stored data, zlib, LZMA1 and LZMA2, including split installers and solid chunks. Encryption and bzip2 have distinct errors. |
| Integrity | CRC-32 on the offset table, header blocks and frames, Adler-32 on zlib data, and MD5, SHA-1 or SHA-256 on files according to version. |
| Contents | Files under `{app}` and supported GOG Galaxy files. Paths of skipped files, including detected redistributables and `external` files (copied from the installation media, with no data in the installer), are available in the report and in `.ps5pcgl-offline-skipped` (up to 64 entries). A destination listed by several entries (language variants, 32/64-bit pairs) is written once, as Inno does: the entry for English or the installer's first language and 64-bit mode wins, and on a tie the later entry. |
| Limits | 32 listed installers, 256 slices, 100,000 entries per table, two headers of at most 24 MiB each, and a dictionary up to 64 MiB. Expanded data is capped at 512 GiB. Decompression of each chunk stops at its declared size, and the written files must fit in the free space. There is no compression ratio limit, because zero-filled data reaches about 7000:1 with LZMA. |

The app reads installer data without running installer code, registration, scripts, or redistributable installers.
Starting with 1.4.6, the launcher can also assemble game files from GOG Galaxy parts under `{tmp}`. It supports separate
zlib streams in stored Inno blocks with SHA-1. It reads paths, part order and sizes from the arguments to
`before_install` and `after_install` and checks the MD5 of each part and complete file. It skips dependencies marked
with `before_install_dependency`. RAR slices and other layouts may require installation on a PC.

For Galaxy offline packages the contents of `__support/app/` go into the game directory. The 16-component path limit
counts the filename and folders below the game directory. The `__support/app/` prefix does not count towards the
limit. A regular game file takes precedence over a fallback with the same destination.

For Icewind Dale II (GOG 1207658891), the installer writes absolute Wine paths in the `[Alias]` section of
`icewind2.ini`. After a move or copy, the launcher updates `HD0:`, `CD1:` and `CD2:` together in the destination
folder only. The update requires a valid `.ps5pcgl-offline` marker and an INI file of at most 64 KiB.
Each value must appear once and exactly match the source location. Before writing, the launcher removes
a leftover `.ps5pcgl-offline-ini` from an interrupted update only if it is a regular file.
If the update cannot proceed, the INI file stays unchanged and diagnostics record `download.state` 4282
with code 1. Moving the folder manually or switching USB ports leaves the paths unchanged.

Some modified GOG headers may need additional format work. See the [verification plan](OFFLINE_INSTALLERS_VERIFICATION.md)
and [Inno Setup source](https://github.com/jrsoftware/issrc).
