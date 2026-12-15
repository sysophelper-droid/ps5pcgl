# Runtime `0.2.0-ps5pcgl.38` — Polish letters on the on-screen keyboard, a QR code fix, a Death Stranding candidate

[Polska wersja](../RUNTIME_38.md)

Date: 2026-12-15 (the night of 2026-12-14/15, tasks N3 and N4). Previous release: [RUNTIME_37.md](RUNTIME_37.md). The title
(`eboot.bin`, the in-title host `pw.bin`), `ntdll.prx` / `ntdll.prx.elf` (a new input type in the sink, Wine patch **1266**) and
`win32u.prx` (Wine patch **1261**) change; `pw_child.elf`, RADV (`libvulkan.prx`), DXVK, VKD3D-Proton and the prefix content are
unchanged (`.37`'s template under the new version). No new capability (bit): the keyboard and the QR code live in the title, and
the new Death Stranding variable is ignored by older runtimes. App 1.4.4 pins `.38`.

| Patch | What |
| --- | --- |
| fork **0111** | a web address closed before its QR code reached the cursor no longer leaves the previous address's code on the screen (§2) |
| fork **0112** | the on-screen keyboard's Polish layer: ą ć ę ł ń ó ś ź ż (and capitals) reach the game as characters — a new input type `PW_WINE_INPUT_CHAR`, Wine patch **1261** (`KEYEVENTF_UNICODE`), the cursor font's glyphs; the keyboard page on VideoOut's cursor for every renderer (§1) |
| fork **0114** | fixes after the cross-review: the pad stays with the menu while the keyboard page moves between DXVK's HUD and the cursor, an image installed although its position was refused is hidden, an older full-frame QR code goes, a held trigger does not reach the game on closing, a character is one sink record (Wine patch **1262**) (§6) |
| fork **0113** | Wine patch **1266** (task N4): on request (`PW_PS5_HIGH_RESERVE_SHIFT=1`) fixed reservations beyond the title's address space moved by one offset — a candidate for Death Stranding (§3) |

Numbers: fork 0111–0112 are task N3's, 0113 is task N4's patch (the night reserved 0115–0117 — `fork.py export` numbers patches
consecutively, so it took the next free number; Wine patch number 1266 unchanged).

## 0. App ↔ runtime contract

No new profile keys and no new capability bit. The on-screen keyboard belongs to the in-game menu (`[overlay] menu = on`) and
works with every app that turns it on. `ntdll.prx`'s sink takes a new input type 6 (`PW_WINE_INPUT_CHAR`; from fork 0114 one
record a character — a Unicode scalar value, §6); a `.38` title with a `.37` `ntdll.prx` would be refused (a count, the line `overlay char refused`) — both are in the same
release. Death Stranding: app 1.4.4's recipe (task N4, `src/game_launch.c`) adds the env line `PW_PS5_HIGH_RESERVE_SHIFT=1`
beside `PW_PS5_VIRTUAL_LIMIT=1`; runtime `.37` and older ignore it.

**Rollback** to `.37`: app 1.4.3 with `.37`'s host (§5). App 1.4.4 pins `.38` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`,
`src/runtime_pin_data.h`) and runs its `pw.bin`.

## 1. On-screen keyboard: the Polish layer and Unicode characters (fork 0112, Wine 1261)

The user's decisions: a toggle key labelled "ĄĘ" (an AltGr-like layer) on the keyboard page; the letters A C E L N O S X Z give
ą ć ę ł ń ó ś ź ż (Shift: capitals), the other keys unchanged; the characters reach the game as Unicode.

- **Keyboard state** (`native/pw_overlay.c`): a new row under Shift/Space/Backspace/Enter with one key "ĄĘ" (Cross toggles it;
  shortcut L2). The layer stays on until pressed again; Shift as before applies to the next letter. The layout follows the Polish
  programmer's: X → ź, Z → ż. The layer's letters give a new action `PW_OVERLAY_ACTION_CHAR` with a code point; ordinary keys stay
  `PW_OVERLAY_ACTION_KEY` (a virtual key, Shift around a capital). The layer is part of the selection a press acts on (the `.37`
  review's rule): Cross after a toggle acts only once the picture shows the new layer.
- **To the game:** the title sends the character through `ntdll.prx`'s sink as one `PW_WINE_INPUT_CHAR` (6) record with the scalar
  value (fork 0114, §6; in 0112 each UTF-16 unit separately, down and up), and the driver splits it into UTF-16 units (a
  surrogate pair as two). Wine patch **1261** (`dlls/win32u/ps5drv.c`,
  `ps5_ProcessEvents`) sends them as `SendInput` with `KEYEVENTF_UNICODE` does (`wVk` 0, `wScan` the unit): the server makes
  `VK_PACKET` of it and `TranslateMessage` a `WM_CHAR` of the unit. Any character the keyboard produces works; the ASCII path is
  unchanged. The sink refuses 0, surrogates and values above U+10FFFF.
- **Picture:** the cursor's 5×7 font (`native/pw_perf_hud.c`) has the glyphs Ą Ć Ę Ł Ń Ó Ś Ź Ż (small letters drawn as capitals,
  as for ASCII); in the typed text and the cursor's lines a Polish letter is one byte `0x80 + i` (`PW_OVERLAY_PL_BYTE`; small 0–8,
  capitals 9–17). With the layer on, the rows show the Polish letters in place of their keys, and the toggle's row "ĄĘ *".
- **DXVK's HUD (Direct3D 8–11):** its font is ASCII only. The simpler, robust option was chosen instead of a DXVK patch 0008 (new
  glyphs in the SDF atlas and a components rebuild): **the keyboard page goes on VideoOut's cursor for every renderer** where the
  cursor is there (`libvulkan.prx`'s `pw_videoout_overlay`, the title's output for a GDI game) — DXVK's HUD meanwhile gets a
  closed menu (`pw_overlay_snapshot` is empty while the menu is on the cursor), so nothing shows twice; the other menu pages stay
  on DXVK's HUD. Entering the keyboard page moves the picture at once, in the same pad read (no window in which the pad would
  reach the game). Without a cursor DXVK's HUD keeps drawing the keyboard (Polish letters as plain ones).
- **Logs** (numbers only): `PW_WINE64 overlay summary` gains `chars=` (characters from the layer) and `layers=` (toggles); a
  sink refusal: `PW_WINE64 overlay char refused` (at most as many as the menu's other lines). Nothing typed is logged.
- **Host tests** (ASan/UBSan): `test_pw_overlay` (`test_polish`: each of the 18 letters, Shift, other keys as keys, the rows on the
  cursor, DXVK's snapshot closed on the cursor, the layer in the selection, UTF-16 with a surrogate pair and refusals, the text's
  end), `test_pw_perf_hud` (`test_polish_glyphs`: every glyph drawn, unlike the others and the plain letter, small = capital, bytes
  as in `pw_overlay.h`), `test_pw_wine_sink` (type 6: units taken, 0, > 0xFFFF and `down` > 1 refused).

## 2. A web address's QR code: the case from the `.37` verification (fork 0111)

The `.37` round-two verification: when a second address came, its cursor picture was refused (`-3`, the old picture stays) and the
address was closed before the retry, the **first** address's QR code stayed on the cursor — the new address cleared the flag
that asked for the hide. `native/pw_url_overlay.[ch]` now keeps the cursor's state apart (`pw_url_cursor_new/_step/_result/_lost`):
`up` — a picture of ours (whichever address's) is on the cursor and must be hidden; `done` — this address's picture is handled. A
new address clears `done` only, so once it closes the old picture is hidden (a refused hide retried every 250 ms), also when the
new QR code is too large for the cursor (the old one would show over the full-frame picture). The HUD's or the menu's picture
taking the cursor, or the output closing, end it as before. Log: `PW_WINE64 url cursor hide rc= for=closed|large`. Host test
`test_pw_url` (`test_cursor_state`: exactly this case, retries of a refused show and hide, a code too large, the cursor lost).

## 3. Wine 1266 on request: fixed reservations beyond the title's address space moved by one offset (Death Stranding, fork 0113)

Fork **0113** brings Wine patch **1266** (`dlls/ntdll/unix/virtual.c`, all under `__PROSPERO__`) and the helpers
`pw_wine_vm_shift_from/_place/_wanted/_say` in `wine/ps5/memory/pw_wine_vm.h` with the host test `high_shift()`. Only the
Unix side changes (`ntdll.prx`, `ntdll.prx.elf`). Analysis: task N4 (the night's notes, unpublished).

- **Why.** The 1.4.3 / `.37` trial with the `PW_PS5_VIRTUAL_LIMIT=1` rule: the game still dies after 0.4 s. Decima asks for
  four fixed `MEM_RESERVE` reservations side by side (256 MiB, 4 MiB, 256 MiB, 4 MiB) at about 5.6–7 TiB, a different address
  in every run and independent of the reported address space (1260 did not move it). The console maps only below about
  1 TiB, so `map_view` refuses (`STATUS_CONFLICTING_ADDRESSES`), 1093 in its default mode moves only reservations with
  `MEM_COMMIT`, and after the refusal the game calls a method of a NULL object (`DeathStranding.exe+0x1862ef5`).
- **Off by default.** `PW_PS5_HIGH_RESERVE_SHIFT=1` (exactly "1", version v4 after two reviews): a fixed reservation whose
  rounded start lies beyond the host limit and that was refused there — no address limits of its own, no placeholder, no
  `MEM_WRITE_WATCH` — is moved by one offset. The first one sets a 64 GiB window of addresses (its 4 GiB block less 8 GiB,
  never below the limit) and a free 64 GiB span aligned to 4 GiB, searched once, top-down, in Wine's reserved areas
  **without mapping anything** (a span touching the GPU region is rejected); every later one in the window goes to the same
  offset (`map_view` at a fixed address), so neighbouring reservations stay neighbours and alignment up to 4 GiB is kept.
  The moved address is returned. A place taken meanwhile or another `map_view` failure — the reservation is **refused** with
  the real status, never placed elsewhere (1093 skipped); a failed span search — that and every later reservation it takes
  over is refused. A reservation outside the window or too big for it stays as without 1266 (1093 decides). Without the
  variable: byte for byte as in `.37`.
- **Logs** (addresses, sizes, status, counts; no names): the startup line `fixed reservations beyond … are moved by one
  offset`, the first move with the window and the span, a count at 2, 4 … 1024, and once each: a place taken or impossible
  (`the moved place … is taken|could not be placed: refused, status …` with the window and the span), no span
  (`no free span …`), an unmapped commit inside the moved window at the asked address. `docker/runtime/build-wine-ps5.sh` checks that `ntdll.prx` has the string `PW_PS5_HIGH_RESERVE_SHIFT`.
- **App (1.4.4, task N4):** the `DeathStranding.exe` recipe adds a second env line `PW_PS5_HIGH_RESERVE_SHIFT=1` (beside
  `PW_PS5_VIRTUAL_LIMIT=1`; bit `RECIPE_ENV` 512); each line on its own yields to the profile's line (e.g. `=0` turns off only
  that one). An older runtime ignores the variable. [GAME_PROFILES.md](GAME_PROFILES.md) 2f.
- **Risk:** if the game keeps computing addresses from its own base instead of `VirtualAlloc`'s result, the move does not
  help — the log then shows the line about a commit at the asked address, or a page fault at a 5–7 TiB address. The span is
  only free when found: another mapping (a DLL, a top-down allocation) may take a moved place between the reservations —
  that reservation then fails loudly (the "is taken: refused" line), never silently placed elsewhere (accepted risk).

## 4. Builds

A single run (no reproducibility comparison), each step once, after all code changes:

| Step | Command | Result |
| --- | --- | --- |
| bump | `python3 scripts/runtime_build.py bump` | `0.2.0-ps5pcgl.37` → `0.2.0-ps5pcgl.38`, fork patches 0111–0113 (112 patches); 0112's origin written decoded (the subject with Polish letters came as `=?UTF-8?q?…`) |
| cross-review (2026-12-15) | by hand in the lock: 0113's digest (Wine patch 1266 in task N4's v4), the new 0114; `python3 scripts/runtime_build.py unpin` | 113 patches; the rows below are the only valid run after all changes (the first run before the review replaced) |
| Wine modules | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` (series of 281 patches `401d003b9f38d498385f5253b294de108837205aae3967d4dffa308bd59c999e`) | three modules change: `ntdll.prx` `17c0ba00f85d82b18dbbd4f741effcbdd4265c7228ca1f358366984d491423b6` (883 346 B), `ntdll.prx.elf` `678f45eabe65eae4229e1f89ee0b5b83687cd51b4b62c991dbb9bd0f5478a929` (1 003 292 B), `win32u.prx` `4033ea1dfbdf581c5096806cfeb78c457034077e9662eaf24db870a1c503969d` (2 460 146 B); the old ones in the lock under `previous_modules_sha256["0.2.0-ps5pcgl.37"]`, `.37`'s series (278, `cf39b5a3…`) under `wine_series.previous`; the other 155 modules (`libvulkan.prx` too) as in `.37`; Wine host tests OK, the string `PW_PS5_HIGH_RESERVE_SHIFT` in `ntdll.prx` |
| in-title host | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `b45e44b99854b8ae5d83b3f5734f6b3ebd74e4d140b67c2264ae6f3e7e5abe79` |
| title | `python3 scripts/runtime_build.py title` | `eboot.bin` `a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec`, build id `fcc041be66f707cba6abbbc4875e1eceb068789e` (113 patches); `pw_child.elf` unchanged (`d9f18517…`); the title's host tests (`test_pw_overlay`, `test_pw_url`, `test_pw_perf_hud` and the rest) OK |
| template | `python3 scripts/runtime_build.py template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.38.zip` `00d148e19228797b4bc39efb6eb0bc9bf4b174d6879673ddb01a2a9711cfb28a` (1932 files, the same as in `.37`; only `version` in `template.json` changes) |
| pin | `python3 scripts/runtime_build.py pin --derivation … --changed …` (before and after the package) | `eboot.bin`, build id, `pw_child.elf`, template, `checks.runtime_0.2.0-ps5pcgl.38`; the lock copy `.toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json` (by hand, as for `.37`) |
| in-title package | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.38.zip` `9bd5bdda616f4222be5766bcb05c5a4344051924489117d844ad1c0487ddd04e` (2484 files) |
| release (local) | `python3 scripts/runtime_build.py publish` | `dist/release/runtime-0.2.0-ps5pcgl.38/` (not uploaded), table below; `src/runtime_pin_data.h` regenerated |
| check | `python3 scripts/runtime_build.py verify --locks-only` | OK |

| File | Size | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.38.zip` (no `pw.bin`; 2495 zip members: 2483 files listed in the runtime manifest + the manifest itself + 11 `runtime/gbe/` files) | 374 110 593 B | `786761af7006461e3b4ca444a2e2c39e4dd429db2b38d5d97d2526cbbe0c6194` |
| `ps5pcgl-template-0.2.0-ps5pcgl.38.zip` (1933 entries, 1932 files + `template.json`) | 136 932 446 B | `4271552a2157cf071f3bd05b5bd0a9405040c2cf8fd398b4b894d105952b39eb` |
| `ps5pcgl-runtime.json` (manifest) | 497 669 B | `d4456f3ef39e8740b76b95bf9a0ef00f2626f09456ae23eb9c518627a36f878a` |
| the template's `template.json` | — | `53c48a3266f9e092ad56e96c7a05108617384dcd08d4f11becd330ad962e4bbc` |
| `pw.bin` (for the app zip) | 346 703 B | `b45e44b99854b8ae5d83b3f5734f6b3ebd74e4d140b67c2264ae6f3e7e5abe79` |
| `SOURCES.txt` | — | `a2c0625b6fa90db2e51ab513bc5e7d238b86ed1c35c9e9f22603537092132a32` |
| `release.json` | — | `26d6584763766a999d518d1a2af03602deccbdc9addd5621aeb844106e4c7d16` |

**Before app 1.4.4 is released, the GitHub release `runtime-0.2.0-ps5pcgl.38` must be published with its 6 assets** (the folder
above without `pw.bin`, which goes into the app zip: both zips, `ps5pcgl-runtime.json`, `release.json`, `SHA256SUMS`, `SOURCES.txt`;
the app pins and downloads two of them — the runtime zip and the template zip; `native_app.py release` refuses without `scripts/release_check_runtime_assets.py`). Patches: 0111
`fe7470517c0617af59e40145f18ec2486acef0e73d02e43935872e462c451edb`, 0112 `2ee662cbbe31dca9198ee77469ab2a676066006dbb2a6e7cbcdc8306a41e53ba`, 0113 `94045dc26941d03edc558c9fc64bd4086939a31205d6190c2c9c866c9f1c5a48`; 0114 `8df0aa618953afc452de0b17706a961cfc6a80c64bebea85499cab0df83aff89`; Wine 1262 `3100cf1fb86d04a8a1137200de4bf83b508ac82b8919c10e62fb21231e619928`, 1261 `333126f0b0db57e254b7da593bfe54bc458789929f42b8ea3f38da2063ec88eb`, 1266
`476a3b51351dd1f386e620cff5d72c426776185b57b885ede95b12c6a7c17546`.

`.37`'s pins for the rollback (in the lock under `previous`): `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`,
build id `218102cfc339afbc62f5dfb80031c619e660f3f7`, template `c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386`,
Wine series of 278 patches `cf39b5a3…`.

## 5. Console trial and rollback

Trials (private verification notes, unpublished, §2): Polish letters in a text field of a Direct3D 11 game (the keyboard on the
cursor over DXVK's HUD) and a Direct3D 12 game (VKD3D-Proton), Death Stranding with the rule (1266's lines in the log), a
regression of the menu and overlay (menu pages on DXVK's HUD, the performance overlay, a web address's QR code: a second address
closed at once does not leave the first).

The rollback to `.37` is app **1.4.3** with its host, not the runtime alone: 1.4.4 pins `.38` and runs `.38`'s `/app0/pw.bin`.

1. Restore 1.4.3 / `235d2eafa1fd` from the **complete** zip `dist/known-good/235d2eafa1fd/PPSA99587-1.4.3-test.zip` (the
   `PPSA99587/` folder with the `.37` host `pw.bin` `2c256dbe…`; `package/` alone does not have it), then `package/` and
   `manifest.json` to `.toolchain/deployed/PPSA99587/` (skill `app-change`, "Rollback").
2. Runtime `.37` stays on the console (`pw-0.2.0-ps5pcgl.37`, `runtime/template/0.2.0-ps5pcgl.37`; downloading `.38` does not
   touch them). Only when its files must be uploaded again — always with `--in-title`:

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json
```

3. Check: Settings show runtime `0.2.0-ps5pcgl.37` as ready; start one game and read `session-N.log`.

App 1.4.3 on `.37` works as before this night (no Polish layer; Death Stranding without 1266).

## 6. Fixes after the cross-review (fork 0114, Wine 1262)

The cross-review of `.38` (verdict "fix first") and the fixes:

| Finding | Fix |
| --- | --- |
| moving the keyboard page from DXVK's HUD to the cursor gave the game the pad until the picture was drawn; Circle showed the main page on DXVK's HUD before the keyboard left the cursor (high) | `pw_overlay_cursor_move(o, on, elsewhere)`: on the way to the cursor (handoff) DXVK's HUD keeps showing the main page (Keyboard selected), the pad stays with the menu, nothing is acted on until the first successful draw; 4 failed draws go back to that page instead of closing the menu; on the way back (handback) DXVK's HUD shows nothing and nothing is acted on until the hide succeeds (`pw_overlay_cursor_hidden`); host test `test_handoff` |
| a show that installed its image but not its position (`libvulkan.prx` `-2`) did not count as a picture to hide — the QR code and the keyboard could stay after closing (medium) | QR: `pw_url_cursor_result` counts `-2` as `up`; menu: `pw_overlay_cursor_installed` (`-2`, and on the title's output an enabled cursor) sets `menu_where` without taking the picture as drawn; the performance overlay the same; tests `test_pw_url`, `test_handoff` |
| the first address's full-frame QR picture stayed when a second address closed before its first picture (medium, pre-existing) | a new address no longer clears `screen_shown` (a separate `screen_counted`), so closing erases the old picture |
| L2 held while the menu closes: the analog trigger reached the game in the closing ticks; DualSense touch and motion went to the game with the menu open (medium) | `PwOverlayView` `zero_l2`/`zero_r2` (the trigger hidden while its button is withheld, also after closing) and `still` (no touchpad fingers, no motion with the menu open); test `test_handoff` |
| a game with raw keyboard input `RIDEV_NOLEGACY` gets no Unicode characters (medium) | **known limitation, not fixed:** Wine's server makes no raw input of `KEYEVENTF_UNICODE` events (as Windows for `VK_PACKET`), and `RIDEV_NOLEGACY` turns `WM_CHAR` off; in such a game Polish letters do not arrive (ASCII works through virtual keys). Ordinary text fields read `WM_CHAR` |
| a character split into units in separate records: with an almost full queue a key-up could be lost, a surrogate pair split, different GUI threads sent the parts (low) | one record a character: `PW_WINE_INPUT_CHAR` carries the scalar value, Wine patch **1262** sends all its UTF-16 units (each down then up) from the thread that took the record (`wine/ps5/input/pw_wine_char.h`, `pw_wine_char_events`, staged into `dlls/win32u`); test `test_pw_wine_sink` |
| verification of the fixes (low): a handback could freeze the menu when DXVK's HUD stopped reading; a web address during a handoff did not close the menu; the return after failed draws acted "blind" | a handback ends when back on the cursor or after a draw; `pw_overlay_cursor_failed(o, 0)` closes the menu during a handoff too (`handoffs_failed` not counted); the return after failed draws is `unseen` until the title moves the menu back to DXVK's HUD; test `test_handoff` |
