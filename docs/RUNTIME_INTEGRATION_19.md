# Integracja runtime `.19` w aplikacji — M1, M2, M3, P2, L1

[English version](en/RUNTIME_INTEGRATION_19.md)

Pozycja „Integracja” nocy 2026-11-15 (NIGHT_PLAN_2026-11-15.md): strona aplikacji kontraktów
z [RUNTIME_19.md](RUNTIME_19.md) §0 (runtime `0.2.0-ps5steam.19`). Weryfikacja i próby na konsoli:
RUNTIME_INTEGRATION_19_VERIFICATION.md. Stan: **tylko host** (nic nie
uruchomiono na konsoli).

## 1. Zasada: tylko to, co runtime deklaruje

Runtime `.18` odrzuca cały profil z nieznaną sekcją lub kluczem, więc każdy nowy wiersz profilu powstaje **tylko przy
możliwości z manifestu** (`ps5steam-runtime.json` → `capabilities`), a wiersze ustawień w UI pokazują się tylko wtedy.
Aplikacja zna siedem nowych nazw (`src/runtime_prospero.h`, bity 18–24, te same w `src/ui_model.h` jako `UI_RUNTIME_CAP_*`):

| Możliwość | Bit | Co pisze generator (`runtime_profile_render`) | Ustawienie w UI |
| --- | --- | --- | --- |
| `memory_guard` | 18 | `[guard]` (zawsze przy tej możliwości): `memory = off`, `no_frame_s`, `state`, `warn_text`/`close_text`/`stall_text` | Opcje runtime: „Ochrona pamięci”, „Zamknij po braku klatek” |
| `audio_surround` | 19 | `[audio] speakers = 5.1` / `7.1` (stereo = brak sekcji) | Opcje runtime: „Wyjście dźwięku” |
| `refresh_120` | 20 | `[display] refresh = 120` (lub `60`) | Opcje runtime: „Wyjście 120 Hz” |
| `players4` | 21 | `[input] players = 2..4` (1 = brak wiersza) | Sterowanie: „Gracze” |
| `pad_playstation` | 22 | `[input] mode = playstation` | Sterowanie: tryb „PlayStation (DualShock 4)” |
| `overlay` | 23 | `[overlay] menu = on` + 26 × `text_<klucz>` | Opcje runtime: „Nakładka w grze (Options + Create)” |
| `base_layers` | 24 | `[prefix] base = <folder>` (1–4) | brak (automatycznie, nowe gry) |

Bez możliwości generator pomija wiersz (gra startuje z domyślnymi runtime’u). Wyjątek: tryb PlayStation na runtime bez
`pad_playstation` — `build_spec` daje pad Xbox i ustawia `input_fallback` (jak DualSense bez `dualsense`), zgodnie z
kontraktem §0.4. Wartości są sprawdzane zawsze (błąd = `RUNTIME_E_*`), niezależnie od możliwości — tymi samymi regułami
co parser tytułu: `runtime_profile_path_ok` (ścieżki `[guard] state` i `[prefix] base`) i `runtime_profile_text_ok`
(teksty UTF-8 bez znaków sterujących, limity 159/95 B).

## 2. Ustawienia gry (rekord profilu w wersji 12)

`GameProfile` (`src/game_profile.h`) dostaje sześć bajtów po wersji 11: `players`, `audio`, `refresh`, `overlay`, `guard`,
`no_frame`, a `input_mode` może przyjąć `GAME_INPUT_PLAYSTATION` (4). Rekord jest zapisywany w wersji 12 tylko, gdy któraś
wartość odbiega od domyślnej — starsze buildy czytają dalej pozostałe profile; profil w wersji 12 starszy build traktuje
jako nowszy (ENOTSUP) i go nie nadpisuje. Wersje 1–11 z trybem 4 są uszkodzone.

| Pole | Wartości | Domyślnie |
| --- | --- | --- |
| `players` | 0/1 = jeden kontroler, 2–4 | 0 |
| `audio` | `GAME_AUDIO_STEREO` / `_51` / `_71` | stereo |
| `refresh` | `GAME_REFRESH_DEFAULT` / `_120` | bez wiersza |
| `overlay` | `GAME_OVERLAY_AUTO` (wł. dla DXVK) / `_ON` / `_OFF` | automatycznie |
| `guard` | `GAME_GUARD_ON` / `_OFF` (wyłącza progi pamięci; czujka klatek zostaje) | wł. |
| `no_frame` | `GAME_NO_FRAME_DEFAULT` (180 s, bez wiersza) / `_60` / `_600` / `_OFF` (0) | 180 s |

Presety (L3, [GAME_PRESETS.md](GAME_PRESETS.md)) niosą wszystkie sześć (`copy_rest`, `game_preset_same`); tryb PlayStation
jest częścią sterowania (`copy_controls`). Plik presetów i plików wymiany koduje profile przez `game_profile_encode`, więc
format nie zmienia się poza wersją rekordu.

UI (`src/app_shell.c`, `src/ui_screens_system.c`, `src/ui_bridge.c`):

- **Sterowanie**: wiersz „Gracze: 1–4” (logiczny `APP_PROFILE_PLAYERS` po wierszach runtime `.5`), tryb sterowania ma
  szóstą pozycję „PlayStation (DualShock 4)” tylko przy `pad_playstation`; tryb PlayStation liczy się jak DualSense dla
  uwag „tylko pad” i wierszy triggerów/light bara.
- **Opcje runtime**: pięć wierszy po „Szybki zegar (TSC)”, każdy tylko przy swojej możliwości (`app_shell_runtime_rows`,
  `app_shell_runtime_logical`; bez możliwości wiersze i ich numeracja są jak dawniej). Przy „Nakładka w grze” dla gry,
  która nie jest DXVK, uwaga „krótkie Options + Create nic nie zrobi, przytrzymanie zamknie grę”.
- **Pomoc → W grze**: „Krótko: menu w grze (gry DXVK, runtime .19). Przytrzymaj ok. 1 s: zamyka grę.”
- Wszystkie teksty z katalogu i18n (`lang/pl.lang`, `lang/en.lang`): `shell.rt.*`, `shell.controls.players`,
  `shell.controls.mode_playstation`, `mod.game.input.playstation`, `sys.runtime.help.*`, `sys.controls.help.*`.

**Zrobione w 1.4.4:** globalne „120 Hz dla wszystkich gier” — Ustawienia → Domyślne ustawienia gier → „Wyjście 120 Hz”, wiersz
gry Domyślne/Włączone/Wyłączone, przy efektywnym Włączone ten sam wiersz `[display] refresh = 120` w profilu (kontrakt §0.3 bez
zmian; [GAME_PROFILES.md](GAME_PROFILES.md) „Wyjście 120 Hz”). **Nie zrobione:** progi ochrony pamięci (MiB) nie mają wierszy w UI: generator umie je zapisać (`guard_marks`), aplikacja
zostawia domyślne tytułu (MihawkOS α5) do czasu prób G1 na konsoli.

## 3. M2 — ochrona pamięci i plik stanu sesji

- Przy `memory_guard` każdy profil dostaje `[guard]` — ochrona działa w każdej grze z progami tytułu. Ustawienie gry
  wyłącza progi pamięci (`memory = off`) albo zmienia czas bez klatki (`no_frame_s = 60/600/0`).
- **Plik stanu**: `/data/prospero-win/state/<stem>.state` (`APP_PATH_PW_STATE`, folder 0777). Propozycja A1 wskazywała
  prywatny korzeń aplikacji (0700), ale plik zapisuje **inny tytuł** (runtime) — ten sam powód, dla którego warstwy M1 są
  w `/data/prospero-win` ([RUNTIME_19.md](RUNTIME_19.md) §0.6). Ścieżka per gra (nie per sesja): stały rozmiar katalogu.
  Przed każdym startem stary plik jest usuwany (`runtime19_spec`), żeby nie mówił za nową sesję. Ścieżka, która nie spełnia
  reguł tytułu (≤ 187 B, dozwolone znaki), jest pomijana (bez pliku stanu — gra startuje).
- **Po sesji** (`session_reason_note` w `src/game_launch.c`, przed zapisem „Ostatnia sesja”): `session_state_read`
  (`src/session_state.c`, czysty parser formatu `ps5pcgl-session-state/1`: stała kolejność 15 kluczy, ≤ 640 B, cały plik
  odrzucany przy uszkodzeniu) → `session_state_guard`: `reason=memory_*` → `SESSION_GUARD_MEMORY` (kod P1 **13**),
  `reason=no_frame` → `SESSION_GUARD_NO_FRAME` (kod **14**, sekundy = `longest_frame_gap_s`); `state=running` po powrocie
  (tytuł skończył bez słowa) nie jest zamknięciem przez ochronę — decyduje log. Zamknięcie przez ochronę wygrywa z logiem.
- Teksty powiadomień: `guard.warn`, `guard.close`, `guard.stall` z katalogu.
- Diagnostyka (tylko kody): `runtime.stage 884` = przyczyna ochrony (0–4) + 10 × ostrzeżenia (maks. 9) + 100, gdy plik
  mówi „running”; `runtime.failed 884` = errno odczytu (brak pliku = brak zdarzenia).

## 4. M3 — nakładka w grze

- `[overlay] menu = on`, gdy ustawienie gry = „Włączona” albo „Automatycznie” i grafika DXVK (Direct3D 8–11 — tylko tam
  rysuje HUD DXVK); `GameLaunchReport.menu = 1`.
- 26 tekstów `text_<klucz>` z katalogu (`overlay.*`, kolejność `runtime_overlay_text_keys` = `pw_overlay_text.h` z łatki
  0056). Wątek roboczy bierze tekst z wbudowanej tabeli aktywnego języka (`i18n_builtin_language`: polski albo angielski;
  katalog społeczności → angielski; [I18N.md](I18N.md)). Tekst, którego tytuł by nie przyjął, zostaje pusty (angielski tytułu).
  Symbole przycisków w podpowiedzi klawiatury — ASCII (`X`, `[]`, `/\`, `O`).
- Rozszerzony licznik („Nakładka wydajności: Rozszerzona”) to wiersz `[debug] env = DXVK_HUD=…` bez `show_fps`: przy menu
  generator dopisuje do niego `,menu` (inaczej tytuł odrzuciłby profil, §0.5). Gdy wartość z `,menu` przekroczyłaby 95 B,
  nakładka jest pomijana (gra startuje, przytrzymanie dalej zamyka grę).

## 5. P2 — dźwięk 5.1/7.1 i 120 Hz

`[audio] speakers = 5.1|7.1` przy `audio_surround`, `[display] refresh = 120` przy `refresh_120` (sekcja `[display]` istniała,
klucz jest w przypiętym parserze). Domyślnie wyłączone; per gra, od 1.4.4 także jako domyślne dla gier (Ustawienia → Domyślne
ustawienia gier → „Wyjście 120 Hz”; gra na Domyślne je stosuje, Włączone/Wyłączone gry ma pierwszeństwo).

## 6. L1 — gracze i pad PlayStation

`[input] players = N` (2–4) przy `players4`; `mode = playstation` przy `pad_playstation` (preset sterowania jest wtedy
pomijany jak w DualSense — `runtime_preset_dropped`; brak przełącznika Create + △). Teksty pomocy mówią o padach innych
zalogowanych użytkowników i gości.

## 7. M1 — warstwa bazowa, cienki prefiks, pula redystrybucji

- **Warstwa runtime’u** (`runtime_base_install`): pliki szablonu z `drive_c/windows/` poza `win.ini`, `system.ini`
  i `.ps5steam-keep` (`runtime_thin_base_file`) kopiowane do `/data/prospero-win/base/<wersja>/windows/` z kontrolą SHA-256
  z `template.json`, pliki 0666, foldery 0777, wznawianie (plik o dobrym rozmiarze i sumie zostaje), kontrola miejsca
  (rezerwa konsoli), znacznik `.ps5pcgl-base` = `ps5pcgl-base/1 <wersja> <pliki> <bajty>` **na końcu**
  (`runtime_base_ready`). Szablon bez `"thin": {"format": "ps5pcgl-thin/1"}` → `ENOTSUP` (wszystko zostaje grube).
- **Cienki prefiks** (`runtime_prefix_prepare_layout`, flagi `RUNTIME_PREFIX_THIN_OK` / `RUNTIME_PREFIX_THIN_NEW`): tylko dla
  **nowego** prefiksu (nowa gra albo „Resetuj Windows”, który przeniósł stary — `prefix_reset_pending`) i tylko gdy warstwa
  tej wersji jest gotowa: wszystkie foldery szablonu (`dirs` + rodzice każdego pliku, także warstwy — Wine 1083 nie podaje
  folderów), pliki własne, stempel `thin/1:<wersja>` na końcu. Istniejący gruby prefiks nigdy nie staje się cienki.
  Cienki prefiks przy nowej wersji runtime’u: najpierw warstwa nowej wersji, potem pliki własne z `drive_c/windows`,
  brakujące foldery/pliki i stempel. Bez warstwy (np. wycofanie do runtime’u bez `base_layers`) cienki prefiks
  **staje się gruby** (dotychczasowe odświeżenie `drive_c/windows/**` i brakujących plików) — gra nadal startuje.
- **Wiersze `[prefix] base`** (`base_lines`, bezstanowo — także przy ponownym renderowaniu profilu Epic przy starcie):
  warstwa wersji ze stempla cienkiego prefiksu, gdy jej znacznik jest gotowy; potem pula, gdy jej folder istnieje (także dla
  grubych prefiksów: MFC/PhysX z puli dla każdej gry).
- **Pula** (`src/redist_pool.c`): `/data/prospero-win/redist/windows/{system32,syswow64}/` (`APP_PATH_PW_REDIST`). Gdy runtime
  ma `base_layers`, `vc_redist_prepare_pool` dodaje do puli każdą DLL znalezioną w instalatorze gry (MFC itd.), a nazwa,
  którą pula już ma, nie jest „brakująca” (inna gra nie potrzebuje instalatora); `physx_redist` po wyciągnięciu dodaje
  `physxcudart_20.dll` i `PhysXDevice.dll`. Reguły: nazwa DLL `[A-Za-z0-9_.-]`, małe litery, folder wg maszyny PE (i386 →
  `syswow64`, x86-64 → `system32`, inne odrzucone), nazwa wbudowana w Wine nie trafia do puli, istniejący plik zostaje,
  zapis atomowy (bez nadpisania: `link`), ≤ 64 MiB. Żadnych binariów Microsoftu w pakiecie — tylko to, co miały instalatory
  posiadanych gier.
- Diagnostyka `runtime.stage 885`: 1 warstwa zainstalowana, 2 warstwa już gotowa, 3 nowy prefiks cienki, 4 cienki
  zachowany, 5 cienki → gruby, 6 + 10 × n — n DLL dodanych do puli; `runtime.failed 885` = errno instalacji warstwy (prefiks
  zostaje / staje się gruby).

**Nie zrobione (BACKLOG):** usuwanie warstw starszych niż poprzednia wersja (kontrakt: trzymać bieżącą i poprzednią —
dziś zostają wszystkie, każda ~ rozmiar `drive_c/windows` szablonu); scalanie `<runtime>/prefix-vcredist.reg` /
`prefix-fonts.reg` z istniejącymi prefiksami (nowe prefiksy dostają je z szablonu `.19`); publikowanie do puli DLL
wyciągniętych przed aktualizacją (pula zbiera od pierwszego startu z `.19`).

## 8. Pliki

`src/runtime_prospero.{h,c}` (możliwości, generator, cienki prefiks, warstwa), `src/game_profile.{h,c}` (rekord v12),
`src/game_preset.c`, `src/game_launch.{h,c}` (`prefix_stage`, `base_lines`, `runtime19_spec`, M2 w `session_reason_note`,
pula w etapie PhysX/VC++), `src/session_state.{h,c}`, `src/redist_pool.{h,c}`, `src/vc_redist.{h,c}`, `src/app_paths.{h,c}`
(`APP_PATH_PW_BASE`, `_REDIST`, `_STATE`), `src/ui_model.h`, `src/ui_bridge.c`, `src/app_shell.{h,c}`,
`src/ui_screens_system.c`, `lang/*.lang`.
