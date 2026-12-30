# PS5 PC Game Launcher

[Polska wersja](README.pl.md)

Homebrew for a jailbroken PlayStation 5 that runs **Windows PC games you own** natively on the console. Log in with
**Steam**, **Epic Games Store** or **GOG** by scanning a QR code with your phone, browse your private library, download
and install games to the console or to a USB drive, and launch them through a Wine-based runtime. Everything is
controlled with the DualSense controller.

> Not affiliated with or endorsed by Sony Interactive Entertainment, Valve, Epic Games or GOG. No game files
> are distributed: every game comes from your own account or your own copy.

⭐ **If you like this project, please give it a star at the top of this page.**

## Features

- **Accounts:** Steam (Steam Guard QR), Epic Games Store (device code QR), GOG and local games (USB or `/data`).
  The app works with any single account, or with no account at all for local games.
- **Library:** private library with covers, details, playtime, search and sorting. Steam, Epic, GOG and local
  games are combined in one view.
- **Downloads:** install, verify, move and uninstall games on internal storage or on a USB exFAT drive.
- **Launching:** Windows games run through the fork of [prospero-win](https://github.com/mpereiraesaa/prospero-win)
  (Wine, DXVK, VKD3D-Proton, Mesa RADV), with per-game profiles for graphics, arguments, controls and DualSense
  features.
- **Home tiles:** add installed games to the PS5 Home screen and launch them directly.
- [**Steam Online (experimental)**](docs/en/STEAM_ONLINE.md) adds per-game online play, friends, invitations and Workshop sync. Offline remains the default.
- **Cloud saves:** Steam Cloud, Epic and GOG.
- **Interface:** Polish and English, ready for community translations ([docs/en/I18N.md](docs/en/I18N.md)).

## Owned games only

The launcher shows and starts only games your account owns. SteamStub DRM is removed only from a local copy of a
game after the app has confirmed the license on your account. By default, Steamworks calls are answered offline by
[gbe_fork](https://github.com/Detanup01/gbe_fork) for games you own. The launcher does not unlock games you have not
bought and contains no tools for that.

## Requirements

- A PS5 with a homebrew-enabled jailbreak and a homebrew tile mounter that registers folders from `/data/homebrew/`
  (e.g. ShadowMount+). Tested on firmware 13.60 with Relapse. From 1.5.0 the helpers also know 14.00, 14.10, 14.20,
  14.22, 14.23, 14.40 and 14.42. We have no console with 14.x and have not tested them. If every drive appears inaccessible,
  check the firmware, Lapy stage and errno shown under **Settings → Runtime** before changing anything on the drives.
- An internet connection for the first runtime download, store features, and updates.
- Free space for games (internal storage or a USB exFAT drive) and for the runtime on internal storage. The runtime
  download is about 525 MB including the Wine template and takes about 1.5 GB unpacked. Leave additional space for the download during installation.

## Installation

1. Download `PPSA99587-<version>.zip` from [Releases](../../releases).
2. Unpack it and copy the `PPSA99587/` folder to `/data/homebrew/` on the console (FTP or a file manager).
3. Start **PS5 PC Game Launcher** from the Home screen and sign in to a store or choose a local game.
4. Download the runtime (about 540 MB including the Wine template) from **Settings → Runtime → Download runtime**, or confirm the prompt the first time
   you press **Play**. After the download the app asks you to restart it once.

The app ZIP includes the Wine host (`pw.bin`). The app downloads the remaining files from the
runtime release that matches the app version (1.6.0: [runtime-0.2.0-ps5pcgl.47](../../releases/tag/runtime-0.2.0-ps5pcgl.47); 1.5.1: [runtime-0.2.0-ps5pcgl.46](../../releases/tag/runtime-0.2.0-ps5pcgl.46); 1.5.0: [runtime-0.2.0-ps5pcgl.45](../../releases/tag/runtime-0.2.0-ps5pcgl.45); 1.4.9: [runtime-0.2.0-ps5pcgl.44](../../releases/tag/runtime-0.2.0-ps5pcgl.44); 1.4.8: [runtime-0.2.0-ps5pcgl.43](../../releases/tag/runtime-0.2.0-ps5pcgl.43); 1.4.7: [runtime-0.2.0-ps5pcgl.41](../../releases/tag/runtime-0.2.0-ps5pcgl.41); 1.4.6: [runtime-0.2.0-ps5pcgl.40](../../releases/tag/runtime-0.2.0-ps5pcgl.40); 1.4.5: [runtime-0.2.0-ps5pcgl.39](../../releases/tag/runtime-0.2.0-ps5pcgl.39); 1.4.4: [runtime-0.2.0-ps5pcgl.38](../../releases/tag/runtime-0.2.0-ps5pcgl.38); 1.4.3: [runtime-0.2.0-ps5pcgl.37](../../releases/tag/runtime-0.2.0-ps5pcgl.37); 1.4.2: [runtime-0.2.0-ps5steam.36](../../releases/tag/runtime-0.2.0-ps5steam.36)) and checks the download against the SHA-256 pinned
in the app build. The runtime belongs to the launcher title and uses the launcher's Home tile.

## App updates

The app checks GitHub Releases at startup and from **Settings → Application**. Use that group to install an available
update or roll back to the previous app version after an update. Every release is a regular one;
there is no separate test channel from 1.4.8 on.

## Game compatibility

Tested games, known problems and workarounds: [docs/en/GAME_COMPATIBILITY.md](docs/en/GAME_COMPATIBILITY.md).
The first start of a Direct3D 12 game can stutter while shaders are compiled; later starts use the cache.

## Building from source

Building the app requires macOS with Homebrew, Python 3 and `make` (Docker for the runtime). The scripts install
LLVM 18.1.8 and the open [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) v0.44 locally, pinned in
[toolchain.lock.json](toolchain.lock.json).

```sh
make setup                                     # LLVM 18.1.8 + ps5-payload-sdk v0.44 into .toolchain/
python3 scripts/service.py setup --host 127.0.0.1 --ps5 127.0.0.1   # optional for the app, required for local HTTPS tests
make doctor
python3 scripts/native_app.py build            # the app folder in dist/PPSA99587/
make test                                      # host tests (no console needed)
```

Console and computer addresses for the deployment scripts go in `.local/console.env` (`PS5_HOST=…`, `LOG_HOST=…`),
which is never committed. Module map: [docs/en/MODULES.md](docs/en/MODULES.md); runtime build:
[docs/en/RUNTIME_BUILD.md](docs/en/RUNTIME_BUILD.md); packaging: [docs/en/PACKAGING.md](docs/en/PACKAGING.md).

## Contributing

### Reporting problems

In the game details, select **Report a problem** or **Works**. To report a launcher bug, select **Help → Report a problem**.
The QR code opens a prefilled GitHub form on your phone. The launcher sends no telemetry.
You can also open the [GitHub issue forms](../../issues/new/choose) directly. Before submitting, remove private
details from your description and attachments. [Reporting guide](docs/en/ISSUE_REPORTING.md)

- Contributing guide ([English](CONTRIBUTING.md), [Polski](CONTRIBUTING.pl.md))
- Changelog ([English](CHANGELOG.md), [Polski](CHANGELOG.pl.md))

## License

GPL-3.0-or-later ([LICENSE](LICENSE)). Third-party components and their licenses: [THIRD_PARTY.en.md](THIRD_PARTY.en.md).
See the runtime releases ([0.2.0-ps5pcgl.37](../../releases/tag/runtime-0.2.0-ps5pcgl.37), [0.2.0-ps5steam.36](../../releases/tag/runtime-0.2.0-ps5steam.36)) for corresponding sources, patches, and build
instructions. Epic and GOG sign-in uses public launcher identifiers, as in other community launchers. Store providers can
change or block access.
