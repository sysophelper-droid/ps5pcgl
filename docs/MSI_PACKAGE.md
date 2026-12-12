# Pakiety MSI i WiX Burn bez uruchamiania instalatora

[English version](en/MSI_PACKAGE.md)

Stan: **tylko host** (noc 2026-11-16/17, pozycja C38 z research/PEERS_2026-11-16.md); próby na
konsoli w §9. Pomysł z Playdena (`redist_install.cpp`, `msi_package.cpp`, `burn_bundle.cpp`, GPL-3.0-only) — kod napisany od nowa
w C (deskryptory plików, `memory_budget`, libmspack przez `cab_view.c`).

## 1. Problem

Na Windows Steam przy pierwszym starcie gry wykonuje wpisy „Run Process” z `installscript*.vdf`: instalatory redystrybucji
(PhysX, XNA, Games for Windows Live, środowiska producentów). Konsola nie uruchamia drugiego procesu, więc dotąd działały tylko
dwie wąskie ścieżki: biblioteki Visual C++ (`vc_redist.c`, [VC_REDIST.md](VC_REDIST.md)) i dwie biblioteki PhysX
(`physx_redist.c`, [PHYSX.md](PHYSX.md)). Każda inna redystrybucja w formie pakietu Instalatora Windows (`.msi`) albo pakietu
WiX Burn (`Setup.exe`) nie trafiała do prefiksu.

## 2. Moduły

| Moduł | Rola |
|---|---|
| `src/msi_package.c` | plik złożony OLE (v3/v4, mini strumień, DIFAT, przesunięcie w pliku), baza Instalatora (pula napisów 2/3 B, długie napisy, `_Columns`, tabele kolumnowe), warunki, plan instalacji, zapis plików i rejestru |
| `src/burn_bundle.c` | pakiet WiX Burn: sekcja `.wixburn`, kontener UX z manifestem `0`, kontenery dołączone (także po podpisie), manifest XML, pakiety `MsiPackage` |
| `src/redist_install.c` | skrypty instalacyjne gry, wpisy „Run Process”, klasyfikacja, znaczniki, znacznik `HasRunKey` Steama, foldery redystrybucji bez skryptu |

## 3. Reguły instalacji

Pakiet jest czytany tak, jak zainstalowałby go `msiexec /i <pakiet> ALLUSERS=1 /quiet` na 64-bitowym Windows 7 (właściwości
`VersionNT=VersionNT64=601`, `Msix64`, `Privileged`, `INSTALLLEVEL` z pakietu):

- **Foldery**: tabela `Directory` (`cel:źródło`, `krótka|długa`), katalog ustawiony właściwością (`INSTALLDIR="C:\..."`), foldery
  standardowe niżej; foldery użytkownika (`AppDataFolder`, `PersonalFolder`, `TempFolder`…) i pętle w tabeli — pliki pominięte.
- **Funkcje i składniki**: `Feature` (poziom 1…`INSTALLLEVEL`, rodzic też wybrany), `Condition`, `FeatureComponents`; warunek
  składnika fałszywy — pominięty, nieczytelny — nie wyklucza; atrybut `0x100` = składnik 64-bitowy.
- **Pliki**: `File` + `Media` (pierwszy wiersz z `LastSequence` ≥ sekwencji pliku): kabinet osadzony (`#nazwa` — strumień pakietu;
  ciągły strumień czytany wprost przez widok pliku, poszarpany — kopiowany), zewnętrzny (obok pakietu, wielkość liter dowolna)
  albo plik nieskompresowany (atrybut `0x2000` / brak kabinetu: drzewo źródłowe `Directory` obok pakietu). Rozmiar członka
  kabinetu musi równać się `FileSize`.
- **Nic nie jest nadpisywane**: istniejący plik (nazwa bez rozróżniania wielkości liter) zostaje; plik, który trafiłby do
  `windows/system32` (x64) albo `windows/syswow64` (x86), a Wine ma go jako wbudowany tej architektury — pominięty.
- **GAC**: pliki składników z `MsiAssembly` bez `File_Application` nie są instalowane (liczone).
- **Rejestr** (`runtime_prefix_reg_set`, inne wartości kluczy zostają): `HKLM`/`-1` → `system.reg`, składnik 32-bitowy pod
  `Software\Wow6432Node\`; `HKCR` → `Software\Classes` (32-bit: `Software\Classes\Wow6432Node`); `HKCU` → `user.reg`; `HKU`
  pominięte; tekst formatowany `[Właściwość]`, `[#Plik]`, `[$Składnik]`, `[\x]`, `[%ENV]` (pusty); `#n` → `dword`, `#%` →
  `str(2)`, `#x` → `hex`, `##` → napis zaczynający się od `#`; wielociąg `[~]` pominięty; wartość domyślna (bez nazwy) jako `@=`
  tylko z łatką `runtime_prospero_default_value.patch` (bez niej pominięta). Wiersz `Environment` dopisujący do `PATH` maszyny —
  scalany z obecną wartością `PATH` w `system.reg`. Klucz `Uninstall\{ProductCode}` (`DisplayName`, `DisplayVersion`, `Publisher`).
- **Rejestr tylko po komplecie plików** — pakiet zainstalowany w połowie nie wygląda na zainstalowany.
- Akcje niestandardowe, `SelfReg`, transformacje, łatki i interfejs — nieuruchamiane (liczone).

## 4. Skrypty i klasyfikacja

`installscript*.vdf` na szczycie folderu gry i w folderach redystrybucji (`_CommonRedist`, `CommonRedist`, `Redist`, `__redist`,
`Support`, `__Installer`, `Installers`, `Prerequisites`, `PhysX`, `DirectX`, `vcredist`, `dotnet`…, do 4 poziomów):

| Wpis | Działanie |
|---|---|
| `msiexec … /i "%INSTALLDIR%\…\x.msi"` albo sam `…\x.msi` w folderze gry | pakiet MSI (`msi_package.c`) |
| `Setup.exe` będący pakietem WiX Burn (sekcja `.wixburn` albo kabinety z manifestem) | jego pakiety `MsiPackage` (warunek `InstallCondition` fałszywy — pominięty; literały wersji `v6.1` jak `601`) |
| inny program instalacyjny z pakietem w środku (WISE, PhysX System Software) | pierwszy plik złożony po przesunięciu 0, który jest pakietem z plikami |
| `vcredist*`, `vc_redist*`, `vc_red*.msi`, `vc_runtime*.msi`, `DXSETUP`, `dotnetfx*`, `ndp*`, `xnafx*`, `oalinst` | „pokryte” — pomijane (VC++: `vc_redist.c` i wbudowane Wine; XNA 4.0: Wine Mono; OpenAL Soft) |
| PhysX System Software (wpis albo pakiet z „physx” w nazwie) | tylko gdy program gry importuje `PhysXLoader.dll` i nie ma go obok siebie; inaczej „pokryte” (`physx_redist.c`, własny PhysX gry, PhysX 3+) — gra działająca dziś nie dostaje systemowego PhysX |
| ścieżka poza folderem gry, inny `%TOKEN%` | nieuruchamiane |

Gra bez skryptu (Epic, GOG, lokalna) dostaje pakiety `.msi` z folderów redystrybucji (flaga `REDIST_INSTALL_SCAN_FOLDERS`),
bez pokrytych; gra ze skryptem dostaje tylko to, co uruchamiają jej skrypty (jak w Steamie). Po instalacji pakietu ze skryptu powstaje znacznik Steama: `DWORD` o nazwie wpisu pod kluczem `HasRunKey`
(widok 32-bitowy) — chyba że ten klucz ma już wartość o tej nazwie (pakiet zapisał ją sam, np. „PhysX Version”
pod AGEIA Technologies, którą czyta loader PhysX; nie jest nadpisywana). `%WINDIR%`/`%SYSTEMROOT%` w ścieżce `msiexec` = `C:\Windows`.

## 5. Znaczniki i droga powrotu

`<prefiks>/.ps5pcgl-msi/` (tworzony dopiero przy pierwszym pakiecie): `<odcisk>.done` — lista zainstalowanych plików
(sprawdzana przy każdym starcie: prefiks, który je zgubił, instaluje ponownie), `.none` — program bez pakietu, `.fail` — pakiet
nieczytelny (`EINVAL`/`ENOENT`/`EIO`; inne błędy, np. `ENOSPC`, ponawiane). Odcisk: ścieżka względem gry, rozmiar, czas,
przesunięcie (Burn: + identyfikator pakietu; cały pakiet Burn ma własny znacznik, więc nie jest rozpakowywany ponownie).
„Resetuj Windows” usuwa znaczniki razem z prefiksem. **Droga powrotu per gra**: plik `<gra>/.ps5steam/msi-off` — nic nie jest
instalowane (zmiana dodaje tylko pliki i wartości, nigdy nie nadpisuje, więc jest domyślnie włączona jak poprawka błędu).

## 6. Limity

| Limit | Wartość |
|---|---|
| pakiet / pakiet Burn / program instalacyjny | 1 GiB / 1 GiB / 512 MiB |
| sektory FAT, wpisy katalogu, mini strumień | 4 Mi, 16 384, 16 MiB |
| strumień tabeli, wpisy puli napisów, wiersze tabeli | 16 MiB, 1 Mi, 65 536 |
| pliki / wartości rejestru / kabinety jednego planu | 20 000 / 4096 / 64 |
| zapisane bajty jednej instalacji | 2 GiB (+ rezerwa konsoli 60 GiB na `/data`) |
| manifest Burn, kontenery, ładunki, pakiety | 4 MiB, 64, 4096, 128 |
| skrypty, wpisy, pakiety bez skryptu, kandydaci w programie | 16, 64, 32, 16 |
| zagnieżdżenie warunku / łańcucha folderów | 32 / 64 |

## 7. Diagnostyka

`runtime.stage 899` = pakiety zainstalowane teraz × 1000 + zapisane pliki (< 1000); `runtime.failed 899` = pakiety nieudane × 1000 +
`errno`. Bez nazw gier, pakietów i ścieżek.

## 8. Testy

`tests/test_msi_package.py` (ASan/UBSan, każdy bajt `memory_budget` zwolniony) z fikstur `tests/msi_fixture.py` (bez pobranych
binariów): strumienie v3/v4, mini strumień, DIFAT (> 109 sektorów FAT), poszarpane łańcuchy, przesunięcie; tabele, odwołania
3-bajtowe i napis > 64 KiB; 36 warunków; pełny plan (foldery, funkcje, warunki, GAC, foldery użytkownika, pętla `Directory`,
wbudowane Wine, istniejący plik, rejestr we wszystkich odmianach, `PATH`, `Uninstall`); MSZIP, kabinet zewnętrzny, pliki
nieskompresowane; niezgodny rozmiar (bez rejestru), brak kabinetu; 160 mutacji pakietu i 60 pakietu Burn; pakiety Burn z sekcją,
z podpisem, bez sekcji, z ładunkiem zewnętrznym, z błędnym rozmiarem; klasyfikacja wpisów; gra z wpisami wszystkich rodzajów,
znaczniki, ponowna instalacja po utracie pliku, droga powrotu, gra bez skryptu, `.none`, `.fail`, PhysX tylko dla programu, który
potrzebuje systemowego `PhysXLoader.dll`.

## 9. Odbiór na PS5

| Krok | Działanie | Oczekiwane |
|---|---|---|
| M1 | Gra Steam z „Run Process” do pakietu `.msi` innego niż VC++/XNA (np. Games for Windows Live `xliveredist.msi`, środowisko producenta) | `runtime.stage 899 ≥ 1000`, pliki w `drive_c`, gra startuje dalej niż przed zmianą |
| M2 | Ten sam start drugi raz | bez `runtime.stage 899` (znacznik `.done`), bez `runtime.failed 899` |
| M3 | Borderlands GOTY (8980) i Batman: Arkham Origins (209000) — gry z PhysX, które dziś działają | PhysX „pokryty”: nic z PhysX w `drive_c`, gry działają jak przed zmianą |
| M4 | Gra z pakietem WiX Burn w `Redist` (np. `UE4PrereqSetup`) | pakiety `MsiPackage` zainstalowane, `ExePackage` pominięte, bez awarii |
| M5 | `<gra>/.ps5steam/msi-off` | nic nie instalowane, gra startuje jak przed zmianą |

## 10. Czego nie ma

Akcje niestandardowe (w tym ustawianie folderów akcją typu 51), `SelfReg` (rejestracja COM DLL), GAC, `DuplicateFile`,
`MoveFile`, `IniFile`, `CreateFolder`, `RemoveFile`, skróty, usługi, łatki `.msp`, transformacje `.mst`, kabinety ciągnięte przez
kilka nośników, wielociągi rejestru; pakiety `.msi` z flagą kompresji tylko w strumieniu `SummaryInformation` (bez kabinetu w
`Media` plik uznawany jest za nieskompresowany); zmienne Burn inne niż wersja Windows w `InstallCondition`; instalatory
NSIS/Inno Setup (bez pakietu w środku).
