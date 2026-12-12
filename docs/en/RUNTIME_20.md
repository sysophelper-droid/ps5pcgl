# Runtime `0.2.0-ps5steam.20` — the "game shows nothing" overlay in the app language (and further items)

[Polish version](../RUNTIME_20.md)

Status: 2026-11-15 (**host only**, package built — §4, not deployed; app 1.1.5). Previous: `0.2.0-ps5steam.19`
([RUNTIME_19.md](RUNTIME_19.md)); console trials: RUNTIME_20_VERIFICATION.md.

| Patch | What |
| --- | --- |
| fork **0058** (R1) | title: the stall overlay of 0033 draws the profile's texts (`[stall] text_<key>`) in the app language; English built in instead of Polish; `{time}` put in without `printf`; the 5×10 font gains the Polish capitals and the marks `" # % & ' * ; < = > [ \ ] _ { \| }`, Latin letters fold to their base letter, lines wrap |
| fork **0059** (R2) | Wine **1084**: the start of `winebrowser.exe` (ShellExecute of an http/https address) hands the address to the title through the sink instead of failing, and the game sees "a browser that started"; the title shows the address as a QR code (VideoOut's second cursor through `libvulkan.prx`'s new export `pw_videoout_overlay`), the words on a DXVK HUD menu page and a full picture while no swapchain presents; Circle / a short Options + Create closes it; Project Nayuki's QR encoder (MIT, the app's revision `3c6d0b3c`) |

New manifest capabilities: **`stall_text`** (R1), **`url_open`** (R2). Wine: a series of 194 patches (R2 adds 1084); modules
changed against `.19`: `ntdll.prx` (the sink, 1084) and `libvulkan.prx` (`pw_videoout_overlay`), the rest byte for byte `.19`'s.

## 0. App ↔ runtime contract

As in `.19`: an older runtime **refuses** an unknown profile section, so the app writes new lines **only with the
manifest's capability**. An app without `stall_text` support ignores the name — runtime `.20` then shows English.

### 0.1 R1 — the stall overlay's texts (capability `stall_text`)

Profile section `[stall]` (optional, once; each key once; **game profile only**, not an input preset):

| Key | Title's English (built in) | When | `{time}` |
| --- | --- | --- | --- |
| `text_first` | `Preparing the game… {time}` | the game has shown nothing yet, 10 s after the start (on the loading spinner) | at most once |
| `text_first_note` | `(the first start can take a few minutes)` | the line under `text_first` | not allowed |
| `text_frozen` | `The game has not responded for {time}` | the swapchain stopped for 10 s (black screen) | at most once |
| `text_close` | `Options + Create (hold 1 s) — quit the game` | the last line when `[overlay] menu` is off | not allowed |
| `text_close_menu` | `Options + Create: hold 1 s — quit the game, short press — game menu (while the game draws)` | the last line with `[overlay] menu = on` | not allowed |

- **Value**: 1–127 B of well-formed UTF-8 (no overlong forms, no surrogates, ≤ U+10FFFF), no control characters (C0, DEL,
  C1 U+0080–U+009F). `{time}` in a key that does not take it, `{time}` twice, a bad value, an unknown key, a repeated key
  or section → **profile refused** (like any typo). The rule lives in the fork's header `src/pw_stall_text.h`
  (`pw_stall_text_valid`); the app has the same one (`runtime_stall_text_ok`).
- **`{time}`** (exactly this, lower case) → `M:SS` (minutes unbounded, e.g. `0:12`, `12:05`, `180:07`): in `text_first` the
  time since the game's start, in `text_frozen` since the last frame. The title **never passes a profile text to `printf`**
  — `pw_stall_format` copies it byte by byte and puts the time in place of the first `{time}`; other braces and `%` stay
  literal. No `{time}` → a line without the time.
- **Key or section missing** → the title's English for that key (each separately). **Behaviour change versus `.19`**: the
  built-in text used to be Polish, it is English now; an app supporting `stall_text` writes the texts in the app language.
- **The close line** matches the `.19` overlay (§0.5 of [RUNTIME_19.md](RUNTIME_19.md)): holding Options + Create for 1 s
  always quits; a short press opens the menu only with `[overlay] menu = on` and only while something draws it (DXVK's
  HUD) — during a stall the game draws no frames, so the menu opens once the game draws again; hence "(while the game
  draws)". Without `menu = on` the title shows `text_close`.
- **Font and characters**: ASCII letters, digits, `! ( ) + , - . / : ?` and (new) `" # % & ' * ; < = > [ \ ] _ { | }`,
  Polish `ąćęłńóśźż` and (new) `ĄĆĘŁŃÓŚŹŻ`, the ellipsis `…`, the em dash `—`. Other Latin letters (U+00C0–U+017F) → their
  base letter (`é` → `e`, `ß` → `s`), typographic quotes → plain, en dash/minus → `-`, no-break space → space; anything else
  → `?` (a 4-byte character is one `?`).
- **Length on screen**: a line wider than the image wraps at spaces (at most 3 rows per text; a word that is too long is
  cut). On the 960×540 spinner image: `text_first`/`text_frozen` ~52 characters a row, the others ~79.
- **Log** (numbers only): `PW_WINE64 stall texts=<keys from the profile> menu=<0|1>` at the game's start, next to
  `PW_WINE64 stall watch …`. The texts never reach the log.
- `[debug] env = PW_STALL_OVERLAY=0` still turns the overlay off.

Example (app in Polish, a DXVK game with the menu overlay):

```ini
[overlay]
menu = on

[stall]
text_first = Przygotowywanie gry… {time}
text_first_note = (pierwsze uruchomienie może potrwać kilka minut)
text_frozen = Gra nie odpowiada od {time}
text_close = Options + Create (przytrzymaj 1 s) — zamknij grę
text_close_menu = Options + Create: przytrzymaj 1 s — zamknij grę, krótko — menu gry (gdy gra rysuje)
```

**App side (done in this item):**

- `src/runtime_prospero.h/.c`: `RUNTIME_CAP_STALL_TEXT` (bit 25, name `stall_text`), `RuntimeLaunchSpec.stall_text[5][128]`,
  `runtime_stall_text_keys`, `runtime_stall_text_ok`; the spec is checked whatever the capabilities (a bad text =
  `RUNTIME_E_ARGUMENT`), `[stall]` is written only with `stall_text` and only with non-empty texts.
- `src/game_launch.c` (`runtime19_spec`): with `stall_text`, five texts from the i18n catalogue (`stall.first`,
  `stall.first_note`, `stall.frozen`, `stall.close`, `stall.close_menu` in `lang/pl.lang` and `lang/en.lang`, `@max = 127`)
  in the app language (`i18n_builtin_language`: Polish or English; a community catalogue → English); a text the title
  would refuse stays empty (the title's English). `{time}` is a catalogue parameter and reaches the profile literally.

### 0.2 R2 — a web address the game opens, as a QR code (capability `url_open`)

A game opens an address with ShellExecute, and Wine then starts `winebrowser.exe` (the template's
`HKCR\http\shell\open\command`). A PS5 title has neither a browser nor a second process, so the start failed; an EOS game
whose sign-in fell back to Epic's device code (`https://www.epicgames.com/activate?userCode=…`) crashed 60 ms later (UE4:
`EXCEPTION_ACCESS_VIOLATION` at 0x10 — log of 2026-11-15, sign-in analysis: [EPIC_LAUNCH.md §7](EPIC_LAUNCH.md#7-eos-sign-in-with-the-exchange-code--r2-analysis-2026-11-15)).

Profile section `[url]` (optional, once; each key once; **game profile only**):

| Key | Value | Title's English (built in) |
| --- | --- | --- |
| `open` | `on`/`off` (also `true`/`false`, `1`/`0`); default `off` | — |
| `text_title` | the heading | `Continue on your phone` |
| `text_scan` | what to do (the line above the short address) | `Scan the QR code with your phone, or open:` |
| `text_code` | the sign-in code, `{code}` at most once | `Code: {code}` |
| `text_close` | how to close it | `Circle — close (the game keeps waiting)` |

- **Text value**: `[stall]`'s rule (`pw_stall_text_valid`: 1–127 B of UTF-8, no control characters, no `{time}`); `{code}`
  (exactly this) at most once in `text_code`, never in the other keys. A bad value, an unknown key or a repeat → **profile
  refused**. The fork's header `src/pw_url_text.h` (`pw_url_text_valid`); the app has the same rule (`runtime_url_text_ok`).
  A missing key → the title's English (each on its own). The code is copied in byte by byte, never through `printf`.
- **Wine 1084** (`dlls/ntdll/unix/process.c`): the start of an image named `winebrowser.exe` (any case) hands the command
  line's last argument (quoted or not) to the sink's `pw_wine_open_url`. **Address rule** (`wine/ps5/url/pw_url.h`, the same
  in the sink and the title): `http://` or `https://` (any case), a host of letters, digits, `.` and `-` (1–127 B, no user
  part, no bracketed IP), an optional `:port` 1–65535, then nothing or a path/query/fragment starting with `/`, `?`, `#`; the
  whole 1–511 B of printable ASCII (0x21–0x7e) without `"`, `\`, `<`, `>`, `^`, the backtick, `{`, `|`, `}`. Result 0 → the
  game gets a "browser process" (its process and thread handles are events already set: a wait ends at once; id 0);
  `-1` (outside the rule) or `-2` (the title takes no address) → refused as before (`STATUS_NOT_SUPPORTED`). Other ways
  of opening (`rundll32 url.dll,FileProtocolHandler`, `explorer.exe <address>`, `mailto:`/`com.epicgames.launcher:`
  protocols) are **not** intercepted.
- **Sink** (`ntdll.prx`): one slot for an address (a newer one replaces one not taken), its own lock; the title calls
  `pw_wine_set_url_open(1)` only with `[url] open = on`. Names in `ntdll.prx`'s descriptor: `pw_wine_set_url_open`,
  `pw_wine_open_url`, `pw_wine_take_url`, `pw_wine_url_stats`.
- **The title** takes the address each tick and shows it while the game keeps running and polling EOS:
  1. **the QR code on VideoOut's second cursor** over the game's frames (`libvulkan.prx`'s new export
     `pw_videoout_overlay`: cursor 1, the cursor memory's free third and fourth images; cursor 0 is the game's mouse) —
     64×64 magnified 2× by the hardware (128×128), top right with a margin of 1/24 of the height; 2 px a module up to version 3
     (≤ 53 B — Epic's `activate?userCode=` address is 52 B), 1 px up to version 10; a longer address → no QR code (words only).
     Works when the game presents with Vulkan (DXVK/VKD3D/Zink) and RADV took the output; a GDI-only game — no cursor (a
     limit);
  2. **the words** (heading, `text_scan`, the short address = host without `www.` + path, the code line, an empty line,
     `text_close`) as a page of DXVK's HUD menu (with `[overlay] menu = on` and the HUD reading the menu; ASCII as in the menu);
  3. **a full picture** 960×540 with a large QR code and the words (the stall overlay's font, Polish letters) while no
     swapchain has presented for 1 s; after closing — a dark picture (not the address) until the game draws again.
- **Pad**: Circle closes; a short Options + Create closes (held 1 s it still closes the game); while it shows the game does not
  see Circle nor Options/Create pressed together; the overlay menu does not open meanwhile. It closes by itself after 10 min
  (an Epic device code's life); a new address replaces the old one.
- **Log** (the host only, never the whole address or the code): `PW_WINE64 url open=on texts=<n> menu=<0|1>`,
  `PW_WINE64 url show host=<host> code=<0|1> qr=<modules> shown=<0|1> at_ms=<ms>`, `PW_WINE64 url cursor rc=<rc> scale=<1|2>`
  (rc 1 = no output yet, retried every 1 s; -3 = no QR code), `PW_WINE64 url closed by=<circle|combo|time> after_ms=<ms>`,
  `PW_WINE64 url summary taken=… refused=… shows=… replaced=… qr_failed=… closed_circle=… closed_combo=… expired=… screens=…`;
  Wine: `wine-ps5: winebrowser: the web address on <host> went to the title, as a browser that started` / `… the title takes
  no web address` / `… not a web address the title shows`. **Note**: `[debug] winedebug` with `+process` prints Wine's own
  trace (`CreateProcessInternalW … cmdline …`) with the whole command line — do not share such logs.

Example (app in Polish):

```ini
[url]
open = on
text_title = Dokończ na telefonie
text_scan = Zeskanuj kod QR telefonem albo otwórz:
text_code = Kod: {code}
text_close = Kółko — zamknij (gra dalej czeka)
```

**App side (R2):**

- `src/runtime_prospero.h/.c`: `RUNTIME_CAP_URL_OPEN` (bit 26, name `url_open`), `RuntimeLaunchSpec.url_open`,
  `url_text[4][128]`, `runtime_url_text_keys`, `runtime_url_text_ok`; the spec is checked regardless of the capability
  (`url_open > 1` or a bad text = `RUNTIME_E_ARGUMENT`); `[url]` is written only with the manifest's `url_open` **and**
  `url_open = 1`.
- `src/game_launch.c` (`runtime19_spec`): with `url_open` every game gets `open = on` and the four texts from the catalogue
  (`url.title`, `url.scan`, `url.code`, `url.close` in `lang/pl.lang` and `lang/en.lang`, `@max = 127`) in the app language; a
  text the title would refuse stays empty (the title's English).
- EOS sign-in (part a): `-epicdeploymentid` from the sidecar as in Legendary, and diagnostics `runtime.stage/failed 887` —
  [EPIC_LAUNCH.md §7](EPIC_LAUNCH.md#7-eos-sign-in-with-the-exchange-code--r2-analysis-2026-11-15).

## 1. Trials and rollback

Trials: RUNTIME_20_VERIFICATION.md. Rollback to `.19`:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.19/UPSTREAM-0.2.0-ps5steam.19.json
```

An app with `stall_text` on runtime `.19` writes no `[stall]` (no capability in the manifest) — the overlay is Polish as before.
The same for `[url]` (no `url_open`): `.19`'s Wine refuses `winebrowser.exe` as before (the EOS game with a device code crashes as
in the log of 2026-11-15). The `.19` lock also restores `.19`'s `ntdll.prx` and `libvulkan.prx`
(`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.19"]`).

## 2. Build (R1)

- `runtime_build.py title` (R1, replaced in R2 — §3): `eboot.bin` `070f4f9ee7618f0567ffc3a412f8bb6cb21a18f5640a7ab8eea5c4c3bbfc3a48` (fork 0042–0058,
  PW_BUILD_ID `b0609fbb190d…`), two identical builds; replaces the `.19` eboot (`31aef331…`, pinned in
  `fork.previous["0.2.0-ps5steam.19"]`). Fork tests in the container: extended `test_pw_stall` (profile texts, `{time}`, the
  value rule, wrapping, glyphs, folding, `?`) and `test_pw_game_profile` (`[stall]`). No new imports.
- `wine-ps5`: unchanged in R1 (0058 does not touch Wine); R2 — §3.
- Host tests: `tests/test_runtime20.py` (lock, patch, `test_pw_stall` from the patch series under ASan/UBSan, glyphs of the
  catalogue texts, `[stall]` rendering and the fork parser 0058 vs `.19`, the game profile with PL and EN texts); pins in
  `tests/test_runtime_build.py`; `fork_parsers` (`tests/test_runtime_prospero.py`) also takes `src/pw_stall_text.h`.
- The `.20` package and template: done by the release agent — §4.

## 3. Build (R2)

- `runtime_build.py title`: `eboot.bin` `b1dfcea0bdebff54a2374117f2812965e234101817c3cce1774d7460631d0fb7` (fork 0042–0059,
  PW_BUILD_ID `b6cab70938e2…`), two identical builds; it replaces R1's eboot (`070f4f9e…`, never deployed). The fork's tests in
  the container (`docker/runtime/build-title.sh`): the new `test_pw_url` (address rule, host, short form, code, the words and
  `{code}`, the QR code and the cursor image, the full picture, the pad), `test_pw_game_profile` (`[url]`), `test_pw_wine_sink`
  (the address slot). No new title imports (the QR encoder built without `assert`, `native/pw_url_qr.c`).
- `runtime_build.py wine-ps5`: 194 patches (series `3b9d4e70ccacbed6fdd5e0a19a8c463b4742e229f90b669d11dc40afe7c5e941`); only
  `ntdll.prx` `81a41bed68474c9f2532dd1f4b55dbaa5e6ec414a040d23c170c6fb23d0cf027` (842 978 B) and `libvulkan.prx`
  `1eca8bf9786edd32fa941058a46d3742fddceb5832c7dad832c1ffbabe0651ee` (24 719 580 B) changed, every other module byte for byte as
  pinned in `.19`. Build checks (`build-wine-ps5.sh`): the sink's names in `ntdll.prx`'s descriptor, 1084's message,
  `pw_videoout_overlay` in `libvulkan.prx`. `.19`'s pins: `wine_series.previous`, `previous_modules_sha256`.
- Host tests: `tests/test_runtime20.py` (classes `Runtime20Url*`, `Runtime20Sidecar`): the lock and patches, 1084 logs only the
  host, `test_pw_url` from the series under ASan/UBSan, **the QR code read back by an independent decoder, macOS Vision**
  (`tests/qr_decode.swift`) — the cursor image and the full picture give exactly the address, the `[url]` render and fork parser
  0059 vs 0058, a game profile with PL/EN texts, `-epicdeploymentid` in an Epic start, the sidecar parse; pins in
  `tests/test_runtime_build.py` and `tests/test_runtime19.py`.
- The `.20` package and template: done by the release agent — §4.

## 4. The `.20` release package (release agent, 2026-11-15)

Order: `title` (again, `b1dfcea0…` = the lock) → `wine-ps5` (again, a series of 194 patches, `ntdll.prx` `81a41bed…` and
`libvulkan.prx` `1eca8bf9…` = the lock, every other module as in `.19`) → `template-overlay` (two runs, the same zip) →
`package` (two runs, the same zip). RADV (`ddb399b`) and the components — unchanged from `.19`. Python:
`.toolchain/contract-python/bin/python` (3.14, `compression.zstd`).

| File | SHA-256 | Notes |
| --- | --- | --- |
| package `ps5steam-runtime-0.2.0-ps5steam.20.zip` | `1830cfe030a94adae65953865c1264970999949b74179784033fe49d71b9b710` | 2409 files in the zip (292 394 218 B); against `.19` only `eboot.bin`, `ps5steam-runtime.json`, `ntdll.prx`, `libvulkan.prx` changed and the sources of patches 0058, 0059 were added; two identical runs |
| manifest `ps5steam-runtime.json` | `e04d4fb9d86d9f3877387b3fdfe9b7326a029c754c75972325827aeb65bef7a2` | 24 capabilities (`.19` + `stall_text`, `url_open`) |
| `package.json` | `e01151ce52f97d4a21415bbf2c2cd246c7f9331133a66bc9e14c846765914623` | |
| `eboot.bin` (release) | `b1dfcea0bdebff54a2374117f2812965e234101817c3cce1774d7460631d0fb7` | fork 0042–0059 (= R2) |
| template `ps5steam-template-0.2.0-ps5steam.20.zip` | `8e6f76dcd2fe4e813ce36a6023c59ea2dc12180fdbb87150d1726188ff1bf6ec` | 1932 files, byte for byte `.19`'s (`c11ebcda…`) except the version in `template.json`; lock: `build.template.zip_sha256`, `.19` in `previous_zip_sha256` |
| lock `UPSTREAM-0.2.0-ps5steam.20.json` | `ed7f2123920934e587ed322bbf5b485921284a8b151758a7231a6c9d9ef93862` | a copy of `third_party/prospero-win/UPSTREAM.json` in `.toolchain/runtime/package/0.2.0-ps5steam.20/` |

`runtime_deploy.sources` (locally, no console) finds the `.20` package and template from the default lock and `.19`'s
(`25138959…`, `c11ebcda…`) from the `.19` lock. Deployment and trials: RUNTIME_20_VERIFICATION.md
("Release 1.1.5 + `.20`").

Rollback to `.19` by the lock:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.19/UPSTREAM-0.2.0-ps5steam.19.json
```
