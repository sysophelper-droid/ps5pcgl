# Changelog

[Wersja polska](CHANGELOG.pl.md)

## 1.4.9 (2026-12-24)

- CONTROL Resonant and Alan Wake 2 draw their whole world and no longer close in large areas. Runtime `0.2.0-ps5pcgl.44` carries a driver and a Direct3D 12 library for them alone, and the app sets both up by itself. Every other game keeps the driver it had.
- Interface themes in **Settings → General → Theme**: Steam-like (the default), Epic-like, GOG-like and Christmas with a winter forest and falling snow.

## 1.4.8 (2026-12-23)

- BeamNG.drive is playable with runtime `0.2.0-ps5pcgl.43`. The app sets it up by itself: 1080p, Low, Vulkan and helper processes.
- Dying Light and Control Ultimate Edition start on their default settings. Fixed the videos in Spyro Reignited Trilogy.
- The app downloads a required runtime after it starts and removes older versions. Memory Guard warns once when a map loads.
- Every version is a regular release. The test channel is gone.

## 1.4.7 (2026-12-19, prerelease)

**Warning.** Avoid launching [BeamNG.drive](https://github.com/sysophelper-droid/ps5pcgl/issues/8). Runtime `0.2.0-ps5pcgl.41` gets it past the crash reporter and starts its D3D12 picture and browser helpers, then the browser renderer stops and the menu stays black; the game now closes cleanly by itself. It is not playable yet.

- Runtime `0.2.0-ps5pcgl.41` limits BeamNG.drive's browser helper processes (memory, open files, process count) and closes the game cleanly when it stops responding. Every other game runs as on `.40`.
- Moving or copying an Icewind Dale II offline install between internal storage and USB keeps the game's data paths working.
- GOG offline installers place `__support/app` files at the same folder depth limit as other game files.

## 1.4.6 (2026-12-18, prerelease)

**Warning.** Avoid launching [BeamNG.drive](https://github.com/sysophelper-droid/ps5pcgl/issues/8). A PS5 shut down or restarted after returning to the launcher during testing. The cause is unknown. This release contains no fix for this game.

- Runtime `0.2.0-ps5pcgl.40` adds an Extra Large FPS readout and a hint in the app’s language when a game stops responding.
- Enable “Switch controller in game (test)” in a game’s profile to choose Xbox, DualSense or DualShock 4 from the Options + Create menu. Holding Create + △ for one second still cycles through controller, mixed, and keyboard and mouse controls.
- The app detects offline GOG installers in `gameinstall/` on USB again. Supported Inno Setup packages may include Galaxy data split into chunks and additional game files in `__support/app`.
- Delete all now removes the game’s profile files. Fixed deleting and moving games installed from offline installers.
- Deus Ex: Mankind Divided gets an automatic virtual memory setting. Invisible War now receives map arguments in the right order. Switching between programs still requires selecting Play again.
- Icewind Dale II starts from a GOG offline installation with corrected paths and defaults to WineD3D on Vulkan. Cursor flicker and input lag can make the game unplayable.
- The loading screen appears earlier. Improved library rendering under memory pressure, DXVK 3 file checks, app update recovery and handling of manual Steam Cloud results.

## 1.4.5 (2026-12-17, prerelease)

- Runtime `0.2.0-ps5pcgl.39`, 120 Hz on compatible HDMI 2.0 displays, cover colours on the controller light bar, and Japanese, Chinese and Korean fonts in games.
- Fixed startup for Detroit: Become Human and QR codes in Unity games. Added a memory fix prompt after a failed reservation and improved Epic catalogue loading times.

## 1.4.4 (2026-12-15, prerelease)

- Runtime `0.2.0-ps5pcgl.38`, QR codes for issue reports, Polish letters on the in-game keyboard and a global 120 Hz setting.
- Fixed startup for Death Stranding from Epic Games and improved library tab switching times.

## 1.4.3 (2026-12-14, prerelease)

- Updates screen: installed Steam, Epic and GOG games with an update, with the download size ("—" when unknown), Update selected / Update all and Check now; checks run at startup (throttled) and on demand.
- Download server per provider on the Accounts screen (a "Download servers" row under each account), with "Automatic (fastest)" measured by short test downloads and a fallback when the chosen server fails.
- M.2 extended storage (`/mnt/ext1`) and USB extended storage (`/mnt/ext0`) as targets for installs, moves, local games and presets. Moving an Epic or GOG game no longer loses its launch records.
- Offline installers: Inno Setup installers from a `gameinstall/` folder on USB install as local games (USB, internal or extended storage); `.bat`/`.cmd` launch targets work for all local games.
- Performance overlay for every renderer (DXVK, VKD3D-Proton, Zink/OpenGL, GDI) on the VideoOut cursor: FPS, frame time, CPU, GPU, memory and temperatures ("—" when a value can't be read); corner and size in Settings → Game defaults. Frame limit Off / 30 / 40 (120 Hz) / 60 per game and as a default.
- The Options + Create in-game menu now also works in Direct3D 12, OpenGL and GDI games (drawn on the cursor).
- Death Stranding: an opt-in fix for its start-up crash (address space reported within what the PS5 can map), turned on by a game rule.
- Games with Denuvo in the unnamed-section form (e.g. Deathloop) are recognised and reported as unsupported.
- Game profile without Steam names for Epic, GOG and local games: "Steam emulation" only for Steam games (and local copies of Steam games), "Cloud sync" not for local games, and the help, the file and folder lists and the keyboard name the game's provider. A "Launch arguments" row for every game; saved arguments work as in 1.4.2.
- The Steam download server test showed 0.00 MB/s for every server: it measured the game's smallest chunk. It now measures the largest one and repeats small responses on the same connection.
- Runtime 0.2.0-ps5pcgl.37, published together with its Windows prefix template.
- Settings in five groups: General, Library and downloads, Game defaults, Runtime, Application (the test channel is in Application; the runtime and update actions are rows of their groups). Accounts are set up only on the Accounts screen; "Storage diagnostics" left Settings.
- Default for cloud saves: Settings → Game defaults → "Cloud saves" (On / Off) for Steam Cloud, Epic saves and GOG Cloud; the game profile's "Cloud sync" now offers Default / On / Off. With sync off, saves are neither downloaded before a game nor uploaded after the session.
- Settings → Game defaults → "Keys after Create + Triangle": the keys after switching from the Xbox pad for games whose profile keeps "From profile".
- Help tile on the Start screen; Help is a list of topics (controls, accounts, installing and updates, local games, offline installers, game profile, overlay and frame limit, runtime, moving games, cloud saves, Reset Windows, troubleshooting).
- The runtime and Windows template download shows in the top bar of every screen (phase, percent, size), next to game downloads, then "Runtime ready" or "restart the app"; a game's failed-launch screen follows it ("Start the game" when done), and exiting during it says the download resumes next time.

## 1.4.2 (2026-12-13)

- Fix (issue #1): games no longer stop at "Checking the game and runtime" with "No Windows environment template for this runtime version" on consoles where the runtime was downloaded by the app. The Wine prefix template is now a separate, SHA-256 pinned asset of the runtime release (`ps5pcgl-template-0.2.0-ps5steam.36.zip`) that "Download runtime" installs; the runtime counts as incomplete without it.
- If the runtime is already downloaded, only the template (about 131 MB) is fetched, without a second runtime download and without an app restart. Settings → Runtime and the prompt on "Play" show the size that actually has to be downloaded.

## 1.4.1 (2026-12-13, prerelease)

- First daily prerelease on the test channel, published as `PPSA99587-1.4.1-test.zip`; same features as 1.4.0.

## 1.4.0 (2026-12-13)

- The repository carries the real `contentVersion` in `packaging/sce_sys/param.json` and the app icon `packaging/sce_sys/icon0.png`: homebrew catalogues (ProsperoStore) read them from the release tag.
- Prereleases ship the asset `PPSA99587-X.Y.Z-test.zip`, so the catalogue bot never proposes a test build; stable releases keep `PPSA99587-X.Y.Z.zip`. The app on the test channel accepts both names, a stable release only the one without `-test`.

## 1.3.1 (2026-12-13, prerelease)

- Test release of the self-update: same features as 1.3.0, offered only with Settings → App update → Test channel.

## 1.3.0 (2026-12-13)

- First public release. The app downloads Wine runtime 0.2.0-ps5steam.36 from GitHub Releases (Settings → Runtime, or when you first press Play), verifies it against the SHA-256 pinned in the app build, and asks for one restart.
- The Wine host (`pw.bin`) ships in the app ZIP. The runtime runs inside the launcher title, with its own data directory and no separate Home tile.
- The app checks GitHub Releases for updates at startup and in Settings. It can restore the previous app version. Enable the test channel in Settings to receive prereleases.
- Create PS5 Home tiles for installed games from any supported store or for local games. Launch games directly from their tiles; when a game closes, it returns to the launcher.

## 1.2.x

- Added per-game DXVK selection and compatibility settings for Wine helper processes and Windows input.
- Added support for GOG installer actions and for extracting native D3DX libraries from DirectX installers bundled with owned games.
- Improved download and library performance and added a release ZIP build.

## 1.1.x

- Introduced lightweight Wine prefixes, an in-game overlay, and last-session status.
- Added 120 Hz and surround-sound options, game launch profiles, and a QR handoff for web sign-in requested by games.
- Improved compatibility with Epic game launchers and older Steam games.

## 1.0.x

- Added interface sounds, Home artwork, and an app version display.
- Added localized game descriptions, improved executable selection, and improved download resumption and free-space checks.
- Added extraction of required Visual C++ and PhysX libraries from installers supplied with owned games.
