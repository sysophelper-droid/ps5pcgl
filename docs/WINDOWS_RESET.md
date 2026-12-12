# „Resetuj Windows…” — nowy prefiks gry z zachowaniem zapisów

[English version](en/WINDOWS_RESET.md)

Pozycja P3 nocy 2026-11-15 (NIGHT_PLAN_2026-11-15.md), tor B1 (aplikacja). Weryfikacja:
WINDOWS_RESET_VERIFICATION.md.

## 1. Cel

Prefiks Wine gry (`/data/prospero-win/prefixes/<stem>`) z czasem psuje się: zła DLL w `system32`, uszkodzony rejestr,
pozostałości instalatorów. Dotąd jedyną drogą było „Usuń grę i dane” (znikają zapisy) albo ręczne usuwanie przez FTP.
„Resetuj Windows…” robi nowy prefiks i zachowuje to, co należy do gracza.

## 2. Gdzie i jak

Szczegóły gry → □ **Zarządzaj…** → **Resetuj Windows…** (gry Steam/Epic/GOG i lokalne; wiersz jest tylko z obsługą
w buildzie — `ops.windows_reset`). Pytanie: „Zresetować Windows gry?” — „Nie” / „Resetuj Windows”. Potem dymek:

- „Windows gry zostanie odtworzony przy następnym uruchomieniu” — przygotowane;
- „Ta gra nie ma jeszcze prefiksu Windows — nie ma czego resetować” — gra nie była uruchamiana (albo reset już czeka);
- „Nie udało się zresetować Windows gry” — błąd (np. brak przyznania `/data`).

## 3. Co zostaje, co znika

| Zostaje | Jak |
| --- | --- |
| `drive_c/users/<użytkownik>/AppData`, `Documents`, `Saved Games` (każdy użytkownik, także `Public`) | stary folder **zastępuje** nowy w całości (zapisy, ustawienia gier, zapisy emulacji Steam `GSE Saves`) |
| `drive_c/Program Files`, `drive_c/Program Files (x86)`, `drive_c/ProgramData` | **uzupełnienie**: czego nowy prefiks nie ma, przechodzi ze starego (np. PhysX, programy z instalatorów gry); pliki, które ma nowy prefiks (pliki Wine), wygrywają |
| folder gry (dane gry), profil gry i ustawienia aplikacji (`<private>/…`), `.profile` prospero-win, stan Cloud | poza prefiksem — nietknięte |

Znika: rejestr (`system.reg`, `user.reg`, `userdef.reg`), `drive_c/windows`, `dosdevices`, pozostałe foldery użytkownika
(Pulpit, Pobrane…), znaczniki `.ps5steam-*` (rejestr z pakietu runtime, nazwa komputera, klient Steam, `installscript.vdf`
dopisują się przy następnym starcie jak przy nowej grze).

## 4. Działanie — `src/prefix_reset.c`

Dwa kroki, każdy można przerwać i powtórzyć:

1. **Początek** (`prefix_reset_begin`, wątek mostka → `game_launch_reset_windows` pod blokadą uruchamiania — nigdy w trakcie
   przygotowania tej gry): `<prefiks>` → `<prefiks>.reset-old` (`rename`, sekundy, nic nie jest kopiowane ani usuwane).
   Gra nie ma teraz prefiksu.
2. **Dokończenie** (etap 7 uruchamiania, zaraz po `runtime_prefix_prepare`, który zrobił nowy prefiks z szablonu runtime;
   `prefix_reset_finish`): przeniesienie folderów z §3 (`rename` w obrębie `/data/prospero-win/prefixes`), potem usunięcie
   reszty starego drzewa. Ścieżki nowego prefiksu zastępowane przez stare trafiają do `<prefiks>.reset-old/.reset-trash`
   i znikają razem z nim.

Bezpieczeństwo:

- stare drzewo jest usuwane **tylko**, gdy wszystko z §3 przeszło; inaczej start gry kończy się błędem prefiksu
  („Nie udało się przygotować środowiska Windows dla tej gry.”), a dane gracza czekają w `.reset-old` na następną próbę (gra nie startuje z pustym
  prefiksem);
- gdy przeszło wszystko, a nie udało się tylko usunąć reszty (np. limit 2 000 000 wpisów), gra startuje, resztę usuwa
  następne uruchomienie (`runtime.stage 881 3`);
- ponowny reset przy niedokończonym poprzednim najpierw go kończy; prefiks bez `drive_c` (przerwana kopia szablonu) przy
  czekającym resecie trafia do kosza starego drzewa;
- ścieżka prefiksu: bezwzględna, co najmniej dwa składniki, bez `.`/`..`/pustych składników; stare drzewo to zawsze
  `<prefiks>.reset-old` i musi być prawdziwym katalogiem (lstat + porównanie otwartego deskryptora); dowiązania są
  przenoszone albo usuwane jako dowiązania, nigdy śledzone; głębokość ≤ 48, scalanie ≤ 16 poziomów, ≤ 64 użytkowników;
- „Usuń grę i dane” usuwa też czekające `<prefiks>.reset-old` (`prefix_reset_discard` w `game_launch` → `purge`);
  „Wyczyść dane odinstalowanych gier” pomija takie nazwy (nie są stemami gry).

Miejsce: do dokończenia na dysku są jednocześnie stary prefiks i nowa kopia szablonu (sprawdzanie miejsca przez
`runtime_prefix_prepare` jak przy nowej grze).

## 5. M1 (cienki prefiks) — hak dla integracji

Decyzja nocy: M1 tylko dla nowych gier **i po „Reset Windows”**. Tor runtime (A4) dodaje wspólną warstwę; integracja
przed `runtime_prefix_prepare` pyta `prefix_reset_pending(<prefiks>)` — 1 oznacza, że nowy prefiks powstaje po resecie
i może być cienki. `prefix_reset_finish` działa tak samo dla grubego i cienkiego prefiksu (przenosi tylko foldery z §3).

## 6. Diagnostyka

`runtime.stage 881`: 1 reset rozpoczęty, 2 dokończony, 3 dokończony, ale reszta starego drzewa czeka, 4 nie było czego
resetować. `runtime.failed 881`: errno. Bez nazw i ścieżek.

## 7. Ograniczenia

- Programy z instalatorów gry wracają jako pliki, ale ich klucze rejestru (np. `HKLM\Software\…`) nie — rejestr jest nowy.
  Gry, które ich potrzebują, odtwarzają je same albo przez `installscript.vdf` (Steam) przy starcie.
- Gdy nowy szablon ma inną nazwę użytkownika niż stary, foldery starego użytkownika przechodzą pod jego starą nazwą.
