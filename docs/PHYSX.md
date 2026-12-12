# PhysX System Software w starszych grach

[English version](en/PHYSX.md)

Stan: **potwierdzone na PS5 2026-11-02** (wersja 1.0.2, build `97d7e082e588`): Borderlands GOTY 2009 — aplikacja sama wyjęła
obie biblioteki z instalatora gry (`runtime.stage 864 2`), gra startuje.

## 1. Problem

Gry na PhysX 2.x (era Unreal Engine 3, np. Borderlands GOTY 2009, Steam 8980) mają własne `PhysXCore.dll`, które importuje
`physxcudart_20.dll`. Tę bibliotekę instaluje do `system32` tylko „NVIDIA PhysX System Software”: Steam uruchamia ten instalator
przy pierwszym starcie gry według `installscript.vdf` (`Prerequisites/PhysX_8.10.29_SystemSoftware.exe`, `"run process"`).
Wine na PS5 nie tworzy drugiego procesu, więc instalator nigdy się nie wykonał.

Objaw w logu runtime (`/data/prospero-win/logs/session-N.log`, sesja `steam-8980`):

```
err:module:import_dll Library physxcudart_20.dll (which is needed by ...\Binaries\PhysXCore.dll) not found
err:seh:handle_syscall_fault syscall fault 0xc0000005 ...   (×6)
fixme:faultrep:ReportFault ...
wine: Unhandled page fault on read access to 00000000 at address 01838837
```

Gra pokazuje małe okno błędu (294×173), po jego zamknięciu kończy się i wraca do aplikacji.

## 2. Rozwiązanie

Przy przygotowaniu startu (każda platforma: Steam, Epic, GOG, gry lokalne), przed warstwą Steamworks, `src/physx_redist.c`:

1. W folderze programu gry szuka `PhysXCore.dll` (bez względu na wielkość liter). Brak → nic do zrobienia.
2. Jest już `physxcudart_20.dll` → nic do zrobienia (np. po poprzednim starcie).
3. `PhysXCore.dll` nie wspomina `physxcudart_20.dll` (czytane do 64 MiB) → nic do zrobienia.
4. Szuka instalatora w folderze gry (do 3 poziomów, najwyżej 20 000 wpisów, pomija ukryte): plik z „physx” w nazwie,
   `.exe` lub `.msi`, 64 KiB–512 MiB.
5. W instalatorze szuka archiwów MS Cabinet (`MSCF`, wersja 1.3, rozmiar w granicach pliku; najwyżej 16) — instalator WISE
   trzyma je w całości w środku. Archiwa rozpakowuje **libmspack** (`cabd`: LZX, MSZIP, Quantum).
6. Wyjmuje `physxcudart_20.dll` i `PhysXDevice.dll` (nazwy w CAB to klucze MSI: `physxcudart_20.dll.8411CAB1_…`) i zapisuje je
   obok programu: plik tymczasowy, `fsync`, `rename`; istniejący plik nie jest nadpisywany.

`physxcudart_20.dll` importuje tylko `KERNEL32`; sterownik CUDA (`nvcuda.dll`) ładuje dopiero na żądanie — bez niego PhysX
liczy na procesorze. Nic nie jest pobierane z sieci; biblioteki pochodzą z instalatora dołączonego do gry. Błąd tego kroku nigdy
nie blokuje startu (tylko diagnostyka).

## 2a. PhysX System Software — loader i silniki (od 1.0.19)

Gra, która importuje `PhysXLoader.dll` i nie ma silnika (Shadowgrounds: Survivor, 11200), na Windows korzysta z tego, co instalator
„PhysX System Software” kładzie do systemu. Loader AGEIA 2.7 czyta `HKLM\Software\Ageia Technologies` → `PhysXCore Path`,
dokleja `\v<major>.<minor>.<bugfix>\` wersji SDK gry i ładuje stamtąd `PhysXCore.dll` (i `NxCooking.dll`). Instalator gry
(`PhysX_7.09.13_SystemSoftware.exe`: WISE z 32 kabinetami) ma loader 2.7.3.7 i 21 wersji silnika (2.3.1–2.7.4).
`physx_redist_system`: gdy program wspomina `PhysXLoader.dll`, a `<gra>/.ps5steam/physx` nie ma silnika — przejście przez
wszystkie kabinety (do 64): każdy 32-bitowy `PhysXCore`/`NxCooking`/`PhysXCooking` do `.ps5steam/physx/v<a.b.c>/` (wersja z jego
własnego zasobu wersji; 64-bitowe pomijane), loader obok programu, jeśli go tam nie ma. W kroku rejestru prefiksu
(`prefix_registries`) fragment `PhysXCore Path` = ścieżka Windows tego folderu, w obu widokach (stempel `physx`).
Diagnostyka: `runtime.stage 864` = 1000 + liczba DLL; `runtime.failed 864` = 100000 + `PHYSX_*`·1000 + errno (wyciąganie) albo
200000 + errno (rejestr).

## 3. Kod i biblioteka

- `src/physx_redist.{h,c}` — wykrycie, wyszukanie, własny `mspack_system` (widok pliku od przesunięcia: `<ścieżka>|<od>|<długość>`,
  zapis atomowy, pamięć z `memory_budget`, komunikaty libmspack nigdy nie trafiają do logów).
- `third_party/libmspack/` — libmspack **v1.11** (`305907723a4e7ab2018e58040059ffb5e77db837`, LGPL-2.1-or-later), tylko
  dekompresory (`cabd.c`, `lzxd.c`, `mszipd.c`, `qtmd.c`, `system.c` + nagłówki), sumy w `UPSTREAM.json`. Każdy plik ma własną
  jednostkę kompilacji `src/mspack_*.c` (wspólny `readbits.h` z innymi ustawieniami nie pozwala na jedną); nagłówki przez
  `-idirafter third_party/libmspack/mspack` (szukane na końcu) w `native_app.py`, `ps5.py` i testach.
- `src/game_launch.c` — krok przed warstwą Steamworks; moduły są w `PAYLOAD_NETWORK_SOURCES` (wariant payload bez potoku
  startu ich nie kompiluje).

## 4. Diagnostyka

`runtime.stage 864` = liczba zapisanych bibliotek (1–2). `runtime.failed 864` = `PHYSX_* × 1000 + errno` (errno < 1000): 3000 brak
instalatora w folderze gry, 4000 instalator bez tych bibliotek, 5000 błąd zapisu/odczytu. Przypadki „nie trzeba” i „już jest” nie
są logowane. Bez nazw gier i ścieżek.

## 5. Testy (host)

`tests/test_physx_redist.py` (ASan/UBSan, z jednostkami libmspack): MSZIP, LZX i Quantum z `tests/fixtures/libmspack/mszip_lzx_qtm.cab`
(pliki testowe libmspack) zgodne co do bajtu z wynikiem 7-Zip; archiwum w środku większego pliku z fałszywym nagłówkiem `MSCF`;
nazwy z kluczami MSI; istniejący plik zostaje; uszkodzone archiwa z testów libmspack (CVE-2015-4471, przedwczesne dopasowania
LZX) bez awarii; pełne przygotowanie na drzewie gry i wszystkie przypadki bez zapisu. `tests/test_game_launch.py` i
`tests/test_epic_only_stack.py` budują potok z nowymi źródłami.

Uwaga: w sesji 2026-11-02 automatyczny tryb uprawnień asystenta nie pozwolił uruchomić testów z kodem libmspack — uruchamia je
użytkownik (§6).

## 6. Próby PS5

| Nr | Próba | Oczekiwane |
| --- | --- | --- |
| X0 | Ręcznie (2026-11-02): `physxcudart_20.dll` i `PhysXDevice.dll` z instalatora wgrane do `Binaries` Borderlands | **gra startuje i działa** (użytkownik) |
| X1 | Aplikacja 1.0.2: usuń te dwa pliki z `Binaries` (menedżer plików), uruchom Borderlands | **OK 2026-11-02**: `runtime.stage 864 2`, pliki wróciły (197 912 B i 23 320 B), gra startuje |
| X2 | Drugi start | bez `864` (pliki już są), gra startuje |
| X3 | Gra bez PhysX (dowolna) | bez `864`, start jak dotąd |
