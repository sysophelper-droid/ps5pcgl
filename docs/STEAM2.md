# Zastępnik Steam2 (`steam.dll`) — od 1.1.6

[English version](en/STEAM2.md)

Gry Steama sprzed 2008 r. korzystają ze starego **API Steam2**: program ładuje `steam.dll` z folderu klienta Steam
(`LoadLibraryA("steam.dll")`) i pobiera funkcje przez `GetProcAddress`. Przykład: Shadowgrounds (Steam 2500, build z 2006 r.) —
zaszyfrowany `Shadowgrounds.exe` (sekcje `.text`/`.rsrc`, import tylko `kernel32.dll`) woła `SteamStartup`,
`SteamIsAppSubscribed`, `SteamCleanup`. Bez `steam.dll` gra pokazuje „failed to find steam”, z pustą DLL „problem accessing
steam”. Próba na konsoli 2026-11-15: ręcznie zbudowany zastępnik uruchomił grę, grywalna (z DXVK,
[GAME_PROFILES.md](GAME_PROFILES.md) 2d).

## 1. Biblioteka

Źródło: `pe_helpers/steam2/steam2.c` (własny kod, GPL-3.0-or-later; [pe_helpers/README.md](../pe_helpers/README.md)).
x86, bez CRT i bez importów, bez stanu. Eksporty (wszystkie `__cdecl`, wynik 1 = sukces, `TSteamError` wyzerowany):

| Funkcja | Odpowiedź |
| --- | --- |
| `SteamStartup(mask, err)`, `SteamCleanup(err)`, `SteamClearError(err)` | sukces |
| `SteamIsAppSubscribed(app, *sub, *pending, err)`, `SteamIsSubscribed(…)` | `*sub = 1`, `*pending = 0` |
| `SteamIsLoggedIn(*in, err)` | `*in = 1` |
| `SteamGetCurrentEmailAddress(buf, size, *len, err)` | pusty tekst, długość 0 (adres nieznany — brak danych, nie fikcja) |
| `PS5PCGL_STEAM2_STANDIN` (dane) | znacznik `ps5pcgl-steam2/1` — plik jest nasz |

`TSteamError` = `{int eSteamError, eDetailedErrorType, nDetailedErrorCode; char szDesc[255];}`. Punkt wejścia `DllEntry`
(`__stdcall`) zwraca 1.

## 2. Budowa (powtarzalna)

`python3 scripts/pe_helpers_build.py` — przypięty LLVM (`toolchain.lock.json`: Homebrew `llvm@18` 18.1.8, albo
`PE_HELPERS_LLVM=<folder bin>`): `clang --target=i686-pc-windows-msvc -O2 -ffreestanding -fno-stack-protector -fno-builtin
-fno-ident` w pustym folderze tymczasowym, `lld-link /dll /nodefaultlib /entry:DllEntry /subsystem:windows /machine:x86
/Brepro /opt:ref` (bez informacji debugowania; znacznik czasu = skrót obrazu). Wynik trafia do wygenerowanego nagłówka
`src/steam2_stub_data.h` (bajty, rozmiar, SHA-256 DLL i źródła) — nagłówek jest w repozytorium, build aplikacji nie
potrzebuje kompilatora Windows. `--check` porównuje (0 identyczny, 1 różny, 77 brak narzędzi — pominięte).

Build 1.1.6: `steam.dll` **2560 B**, SHA-256 `d65ce0c818b0bdb11e3b7a99ebf0ffa2fef024b2ac1286add1bf2247b5dca376`.

Test `tests/test_pe_helpers.py`: nagłówek pasuje do źródła (SHA-256), DLL i386 bez importów z kompletem eksportów i znacznikiem;
z obecnym LLVM przebudowa daje identyczne bajty (inaczej test pominięty).

## 3. Przy starcie gry (`src/game_launch.c` `steam2_standin`)

Tylko gry **Steam** (`prepare_locked`), **32-bitowe** (`p->arch == 32`), po przygotowaniu prefiksu (etap 7, po „Resetuj
Windows”). Najlepsza próba — nigdy nie blokuje startu.

1. Gra ma własny `steam.dll` (dowolna wielkość liter) w folderze pliku startowego albo w katalogu roboczym → nic nie jest
   zapisywane; nasz plik w prefiksie (jeśli był) jest usuwany (kopia w katalogu roboczym przegrałaby z folderem systemowym).
2. `<prefiks>/drive_c/windows/syswow64/steam.dll` identyczny bajt w bajt → bez zmian.
3. Plik bez znacznika `ps5pcgl-steam2/` (cudzy program), dowiązanie, plik > 256 KiB albo `steam.dll` w innej wielkości liter →
   **zostaje** (nigdy nie nadpisujemy cudzego pliku).
4. Brak pliku albo starsza wersja naszego (ze znacznikiem) → zapis atomowy (tymczasowy + `rename`, 0644).

Wine szuka `steam.dll` najpierw w folderze programu, potem w folderze systemowym (dla procesu 32-bitowego `syswow64`), więc
własny `steam.dll` gry zawsze wygrywa. Gry, które nie ładują `steam.dll`, nie widzą różnicy. Gry 64-bitowe (Steam2 był tylko
32-bitowy) i innych dostawców (Epic, GOG, lokalne) nie dostają pliku.

**Dlaczego prefiks, a nie wspólna warstwa (M1):** warstwa bazowa runtime’u powstaje z szablonu danej wersji (sumy z
`template.json`), a pula redystrybucji (`/data/prospero-win/redist/windows/syswow64`) jest wspólna dla **wszystkich** gier,
także GOG i lokalnych — tam `steam.dll` udawałby klienta Steam grom, które o niego nie pytają, i działałby tylko w runtime’ach
z `base_layers`. Plik w prefiksie dotyczy tylko gier, które spełniają warunki, działa w każdym runtime, a w cienkim prefiksie
plik prefiksu i tak ma pierwszeństwo przed warstwami (Wine 1083) — cienki prefiks zachowuje własne foldery `drive_c/windows`.
Odświeżenie prefiksu z szablonu albo „Resetuj Windows” mogą plik usunąć — wraca przy następnym starcie.

Diagnostyka `runtime.stage 888`: 1 zapisany, 2 już był, 3 gra ma własny `steam.dll` (nasz usunięty), 4 cudzy `steam.dll`
zostawiony; `runtime.failed 888` = errno. Bez nazw i ścieżek.
