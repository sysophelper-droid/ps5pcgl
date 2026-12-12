# Przyczyna ostatniej sesji — „Ostatnia sesja: …”

[English version](en/SESSION_REASON.md)

Pozycja P1 nocy 2026-11-15 (NIGHT_PLAN_2026-11-15.md), tor B1 (aplikacja). Weryfikacja:
SESSION_REASON_VERIFICATION.md.

## 1. Cel

Po powrocie z gry aplikacja mówi, co **prawdopodobnie** poszło nie tak: zamiast samego „Problemy” w zgodności szczegóły gry
pokazują wiersz pod „Ostatnio grane”, np.

- `Ostatnia sesja: brak MFC80.DLL (Visual C++ 2005)`
- `Ostatnia sesja: steam_api64.dll ma złą architekturę (32/64-bit)`
- `Ostatnia sesja: gra próbowała uruchomić instalator vcredist_x86.exe`
- `Ostatnia sesja: OpenGL nie wystartował`
- `Ostatnia sesja: awaria w xaudio2_7.dll +0xF20D`

Czysta sesja (wynik `clean`) nie ma wiersza — i usuwa przyczynę poprzedniej.

## 2. Skąd aplikacja wie o końcu sesji (stan na 1.0.20)

1. `runtime_launch_recover` (`src/runtime_launch.c`, przy starcie aplikacji po powrocie, wątek mostka) bierze wpis dziennika
   `<private>/launch/<uuid>.json`, szuka logu `session-N.log` runtime (`/data/prospero-win/logs`, 8 ostatnich, dopasowanie po
   `PW_REPORT/1 … profile=<stem> … time=`) i klasyfikuje wynik (`runtime_session_classify`: clean / crash / no-frame / …).
2. `net_launch_recover` (`src/ui_bridge_net.c`) woła `game_launch_finish` (`src/game_launch.c`): ostatnio grane, zgodność,
   czas gry Epic/GOG, przekazanie gry przez launcher.
3. **Nowe:** `game_launch_finish` → `session_reason_note`: ten sam log (`RuntimeSessionReport.index`) czyta klasyfikator
   przyczyny (`session_reason_read_log`), zanim czyszczenie logu Epic go przepisze; wynik trafia do
   `<private>/launch/<stem>.last` (`session_reason_store`). Brak logu → przyczyna z samego wyniku (`no-log`).
4. Szczegóły gry: `net_profile_read` (wątek mostka) dokłada do `UiProfileSummary` pola `last_*` (`game_launch_last_session`),
   `model_detail` kopiuje je do `UiGameDetail` (kod + nazwa), a ekran (`ui_screens.c`, `last_session_text`) składa tekst
   z katalogu i18n w bieżącym języku (`details.last_session.*`).

## 3. Klasyfikator — `src/session_reason.c`

Czysty moduł C (bez alokacji przy klasyfikacji, każda linia ≤ 4096 B, log ≤ 4 MiB czytany z limitem). Wejście: tekst logu,
wynik sesji (`RUNTIME_OUTCOME_*`) i to, czy gra pokazała klatkę. Wybiera **jedną** przyczynę, od najbardziej konkretnej:

| Kod | Token | Rozpoznanie w logu (`WINE …` = stderr Wine, `PW_WINE64 …` = tytuł) |
| --- | --- | --- |
| 2 | `missing-mfc` | `import_dll Library mfc<NN>[u…].dll (…) not found` → wydanie Visual C++: 42 → 6.0, 70 → .NET 2002, 71 → .NET 2003, 80 → 2005, 90 → 2008, 100 → 2010, 110 → 2012, 120 → 2013, 140 → 2015–2022 (także `mfcm…`, satelity `mfc140enu`) |
| 3 | `wrong-arch` | `import_dll Loading library X (…) failed (error c000007b)` albo `Bad EXE format for …` |
| 1 | `missing-dll` | pierwsza `import_dll Library X (…) not found` (inna niż MFC) |
| 4 | `installer` | `CreateProcessInternalW` programu instalatora: `vcredist*`, `vc_redist*`, `DXSETUP`, `dotnetfx*`, `ndp4*`, `physx*`, `oalinst`, `xnafx*`, `UE*Prereq*`, `msiexec`, `setup*`, `install*`, `*redist*`, `*prereq*` lub ścieżka z `_CommonRedist` / `\Redist\`; nie: `unins*`, `winedbg`, crashpad, `wmic` |
| 5 | `opengl` | brak klatki, gra ładuje `opengl32.dll` / `libgallium_wgl.dll` (albo linia `zink provider=`) i jest błąd: `zink provider=` ≠ `ok`, `err:wgl:` (poza `internal_context_create`, który jest w każdej sesji), `err:opengl:`, `ZINK: failed`, `MESA: error`, albo tekst gry z „OpenGL” i „fail/unable/could not/cannot/not supported” |
| 6 | `crash-at` | pierwszy `wine: Unhandled … at address A` (zapasowo `PW_WINE64 fault signal=… rip=A`) i moduł z linii `Loaded L"…" at BASE` **przed** awarią o największej bazie ≤ A, A − BASE < 256 MiB → moduł + przesunięcie |
| 7–12 | `crash`, `no-frame`, `start-failed`, `close-timeout`, `no-log`, `unknown` | sam wynik sesji, gdy nic konkretnego |
| 13, 14 | `guard-memory`, `guard-no-frame` | **zarezerwowane dla M2** (ochrona pamięci tytułu) — patrz §5 |

Kolejność: gdy gra pokazała klatkę i jest miejsce awarii → `crash-at` (biblioteka wtyczki, której zabrakło, rzadko jest
przyczyną po wielu klatkach); inaczej MFC → zła architektura → brakująca DLL → instalator → OpenGL → miejsce awarii →
wynik. Wynik `clean` zawsze daje `none`.

Nazwy (DLL, moduł, program) to nazwy plików bez ścieżki; dozwolone znaki `[A-Za-z0-9 ._+~()-]`, inne → `_`, do 47 bajtów.

## 4. Zapis i prywatność

- Plik `<private>/launch/<stem>.last` (np. `steam-220.last`, `epic-7.last`), 0600, zapis atomowy, tekst:
  `ps5pcgl-last/1` + wiersze `code=`, `outcome=`, `at=` (start sesji), `vc=`, `seconds=`, `offset=`, `name=`. Nieznane klucze
  są pomijane (zapas na przyszłość), uszkodzony rekord = brak wiersza. Porządki dziennika (`runtime_journal_prune`) go nie
  ruszają (tylko `<uuid>.json`).
- Nazwy plików z logu mogą zawierać nazwę gry (`Game.exe`), dlatego **nie** trafiają do diagnostyki: zdarzenie
  `runtime.stage 880` niesie tylko kod (`SESSION_REASON_*`), a dla MFC drugie zdarzenie `1000000 + rok Visual C++`.
  `runtime.failed 880` = errno zapisu.

## 5. Hak dla M2 (integracja)

Runtime `.19` (tor A1) zamknie grę sam przy krytycznym progu pamięci albo po N s bez klatki i zapisze kod przyczyny
w pliku stanu sesji ([RUNTIME_19.md](RUNTIME_19.md) §0 — format ustala tor runtime). Integracja:

1. w `session_reason_note` (`src/game_launch.c`, komentarz „M2 hook”) czyta plik stanu tej sesji;
2. woła `session_reason_guard(&why, SESSION_GUARD_MEMORY | SESSION_GUARD_NO_FRAME, sekundy)` — zamknięcie przez strażnika
   wygrywa z tym, co mówi log, zostawia `outcome` i `at`;
3. teksty już są: `details.last_session.guard_memory`, `…guard_no_frame` (`{seconds}`), `…guard_no_frame_any` (gdy limit
   nieznany).

**Zrobione w integracji** (2026-11-16, [RUNTIME_INTEGRATION_19.md](RUNTIME_INTEGRATION_19.md) §3): plik stanu
`/data/prospero-win/state/<stem>.state` (usuwany przed startem) czyta `session_state_read` (`src/session_state.c`);
`reason=memory_*` → 13, `reason=no_frame` → 14 (sekundy = najdłuższa przerwa bez klatki), `state=running` → decyduje log;
diagnostyka `runtime.stage 884`.

## 6. Ograniczenia

- Klasyfikator widzi tylko to, co jest w logu: `trace:process` i `trace:loaddll` są w domyślnym `WINEDEBUG` tytułu
  (`err+all,+loaddll,+process`); własne kanały gracza bez nich wyłączają rozpoznanie instalatora i miejsca awarii.
- Moduł awarii to przybliżenie (baza ≤ adres, bez rozmiaru obrazu) — adres w JIT/stercie daje najbliższy moduł poniżej,
  o ile w zasięgu 256 MiB; dalej → zwykłe „awaria gry”.
- Wynik pokazuje szczegóły gry; ekran wyniku sesji (zaraz po powrocie) bez zmian.
