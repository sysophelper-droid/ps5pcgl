# Offline installers

[Polska wersja](../OFFLINE_INSTALLERS.md)

## USB preparation

Create a `gameinstall/` folder at the root of an exFAT drive. Copy the `setup_*.exe` and all matching `setup_*-N.bin` parts there.
Each set can also go in its own `gameinstall/<game>/` subfolder. Keep the parts alongside the EXE. The list shows the product
name and version from the Inno Setup header when available. The destination picker shows the size of the `{app}` files from
the installer's file table, or "Size unknown" when the table could not be read.

## Install and launch

Open **Offline installers** from the library options menu or Settings. Select an installer and choose a destination drive.
The app checks the declared data size against the space available on that drive. **Downloads** shows progress and offers
pause and cancel. Resuming a paused job starts extraction again from the beginning.

After verification, the game appears in the **Local** library. Its files go under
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

## Compatibility and limits

| Area | Support |
| --- | --- |
| Format | Inno Setup 5.2–5.6 and 6.0–6.7 layouts, including Unicode. Individual GOG releases still need console validation. |
| Compression | Stored data, zlib, LZMA1 and LZMA2, including split installers and solid chunks. Encryption and bzip2 have distinct errors. |
| Integrity | CRC-32 on the offset table, header blocks and frames, Adler-32 on zlib data, and MD5, SHA-1 or SHA-256 on files according to version. |
| Contents | Files under `{app}`. Paths of skipped files, including detected redistributables and `external` files (copied from the installation media, with no data in the installer), are available in the report and in `.ps5pcgl-offline-skipped` (up to 64 entries). A destination listed by several entries (language variants, 32/64-bit pairs) is written once, as Inno does: the entry for English or the installer's first language and 64-bit mode wins, and on a tie the later entry. |
| Limits | 32 listed installers, 256 slices, 100,000 entries per table, two headers of at most 24 MiB each, and a dictionary up to 64 MiB. Expanded data is capped at 512 GiB. Decompression of each chunk stops at its declared size, and the written files must fit in the free space. There is no compression ratio limit, because zero-filled data reaches about 7000:1 with LZMA. |

The app reads installer data without running installer code, registration, scripts, or redistributable installers.
Packages with RAR parts or GOG Galaxy files that must be reassembled outside `{app}` require installation on a PC.
Some modified GOG headers may need additional format work. See the [verification plan](OFFLINE_INSTALLERS_VERIFICATION.md)
and [Inno Setup source](https://github.com/jrsoftware/issrc).
