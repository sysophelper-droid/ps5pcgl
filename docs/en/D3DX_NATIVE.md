# Native D3DX

[Polska wersja](../D3DX_NATIVE.md)

Since app 1.2.9. Module `src/d3dx_native.c`, step `d3dx_native_step` in `build_spec` (`src/game_launch.c`).

## Why

Wine's built-in D3DX (`d3dx9_NN` and the vkd3d-shader HLSL compiler) does not compile some shaders of old games:

| Game | Symptom with the built-in D3DX |
| --- | --- |
| Call of Juarez (GOG, `d3dx9_29`) | a black world in gameplay; only the HUD (crosshair, compass, objectives) shows |
| Call of Juarez: Bound in Blood (GOG/Steam, `d3dx9_39`) | after the D3D9 device is created a crash in `engine_x86.dll+0x154c0` (a garbage `ps_`/`vs_` shader profile object) |

Microsoft's native D3DX (like `winetricks d3dx9` on a PC) fixes such games.

## Where the libraries come from

Nothing of Microsoft's is shipped or downloaded. The libraries come out of the DirectX redistributable cabinets that owned
games carry (`Feb2006_d3dx9_29_x86.cab`, `Aug2008_d3dx9_39_x86.cab` …: Bound in Blood's `DirectX\`, Gunslinger's
`Support\DirectX\Jun2010\`, Steam games' `_CommonRedist\DirectX\…`):

1. the cache `<prospero>/redist/d3dx/{syswow64,system32}/<name>.dll` (shared by all games);
2. otherwise a cabinet `*_<name>_x86.cab` (`_x64` for 64-bit games) in the game's folder, then in the game folders beside it
   (the same games folder); searched up to 4 levels deep, only through folders named like redistributables (`DirectX`,
   `Redist`, `Support`, `_CommonRedist`, `Jun2010` …), at most 512 game folders and 4096 folders;
3. the file taken out of the cabinet must be a PE DLL of the right architecture; it goes to the cache, then to
   `<prefix>/drive_c/windows/syswow64` (32-bit games) or `system32` (64-bit), and the profile gets `<name>=n`.

Names: `d3dx9_24`–`d3dx9_43`, `d3dx10` and `d3dx10_33`–`_43`, `d3dx11_42`/`_43`, `d3dcompiler_33`–`_43`; `d3dx9/10/11_NN` from 40
brings `d3dcompiler_NN` along. The names placed are recorded in `<prefix>/.ps5steam-d3dx`; a later start removes those the game
no longer wants (a native DLL in the system folder would win even without an override). Files the app did not place are left alone.

## When

| “Native D3DX” (Runtime options, profile record v15) | What the game gets |
| --- | --- |
| Automatic (default) | the libraries of the fixes table's native-only rows (`assets/game_fixes.tsv`: Call of Juarez GOG `1909524379` → `d3dx9_29`, Bound in Blood GOG `1770556474` and Steam `21980` → `d3dx9_39`) |
| On | the same plus the D3DX imports of the `.exe`/`.dll` files in the start file's folder (at most 64 files, the game's architecture) |
| Off | nothing (also against the table); libraries placed earlier are removed |

Games that work today do not change unless the player turns the option on or the game joins the table. When no owned game has
a cabinet with the version needed, the start goes on with the built-in D3DX.

## Diagnostics

`runtime.stage 871` = libraries in the prefix + 10 × missing (no cabinet) + 100 × taken out of cabinets now + 1000 × removed
(each part < 10); `runtime.failed 871` = errno. No game names or paths.

## Host tests

- `tests/test_d3dx_native.py`: names and `d3dcompiler` for 40+, imports by architecture (also delay-load, no links), taken out
  of a cabinet of this game and of a game beside it (stored and MSZIP), a wrong architecture, folders that are not
  redistributables, the cache, 64-bit, the marker and removal, foreign files untouched.
- `tests/test_game_launch.py` `test_native_d3dx_from_a_sibling_games_cabinet`: Automatic without a row → nothing; On → the DLL in
  `syswow64` and `d3dx9_29=n` in the profile; Off → removed.
- `tests/test_game_profile.py` `test_version_15_record_carries_the_d3dx_choice`, `tests/test_app_shell.py` (the row at the end of
  Runtime options).

## PS5 trials

| Trial | Criterion |
| --- | --- |
| **D1** Call of Juarez (GOG) | `d3dx9_29` from Bound in Blood's or Gunslinger's cabinet (folders beside it); the world visible in gameplay |
| **D2** Bound in Blood (GOG) | the game gets past device creation without the crash in `engine_x86.dll` |
| **D3** Off | the libraries leave the prefix, the game goes back to the built-in D3DX |
