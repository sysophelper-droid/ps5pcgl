# Biblioteki Visual C++ z instalatorów gry

[English version](en/VC_REDIST.md)

Stan: **potwierdzone na PS5 2026-11-02** (wersja 1.0.9, build `52027dbaee2b`): Fahrenheit: Indigo Prophecy Remastered (Steam 312840)
— depot VC 2005 pobrany z aktualizacją gry, `mfc80.dll` (1 101 824 B) zapisane obok `FahrenheitSub.exe`, Wine ładuje je
(`Loaded …\MFC80.DLL … native`), gra działa.

## 1. Problem

Na Windows Steam przy pierwszym starcie gry uruchamia instalatory Visual C++ (`vcredist_x86.exe`, `vc_redist.x64.exe`) ze
wspólnych depotów „Steamworks Common Redistributables” (aplikacja 228980) albo z `_CommonRedist` gry. Konsola nie uruchamia
drugiego procesu, a aplikacja dotąd w ogóle nie pobierała wspólnych depotów. Większość bibliotek (CRT `msvcr*`, `msvcp*`,
`vcruntime*`, `atl*`, `vcomp*`) Wine ma wbudowane, ale **MFC** (`mfc80.dll`, `mfc90.dll`, `mfc140.dll`…) nie. Gra, która
importuje MFC, kończy się przed pierwszą klatką: `import_dll Library MFC80.DLL … not found`, `c0000135`.
Przykład: `FahrenheitSub.exe` (Fahrenheit: Indigo Prophecy Remastered).

## 2. Pobieranie (Steam)

`steam_depot_vc_redist`: wspólne depoty aplikacji 228980 o nazwie „VC <rok> Redist” (albo bez nazwy: 228981–228989 — VC++ 2005…2022; 228990 to DirectX; od 1.0.11, bo Horizon Zero Dawn podaje depot 228988 bez nazwy), nie
większe niż 128 MiB, są wybierane razem z grą i trafiają do jej folderu (`_CommonRedist/vcredist/<rok>/…`). Nazwę, gid
manifestu i rozmiar bierzemy z appinfo aplikacji 228980 (jedno zapytanie PICS na grę). Pozostałe wspólne redystrybucje
(DirectX, .NET, XNA…) nadal są pomijane. Kod żądania manifestu idzie do aplikacji 228980 (`depotfromapp`), klucz depotu —
jak dla każdego depotu; odmowa klucza pomija depot z notatką (`depot.failed 4225`), instalacja trwa dalej.

Zainstalowane gry dostają te depoty przy najbliższej aktualizacji (nowy depot w wyborze = aktualizacja do pobrania).

## 3. Przed startem gry

`vc_redist_prepare` (krok po PhysX w `game_launch.c`, każdy dostawca, nigdy nie blokuje startu):

1. Importy programu gry i bibliotek `.dll` obok niego (ta sama architektura, do 256 plików; zwykłe i opóźnione).
2. Brakująca = nie ma jej w folderze programu i nie jest biblioteką wbudowaną Wine tej architektury
   (`<runtime>/win/wine/lib/wine/i386-windows` lub `x86_64-windows`). Bez czytelnego folderu wbudowanych liczy się tylko MFC.
   Nazwy `api-ms-*`/`ext-ms-*` są pomijane.
3. Instalatory w folderze gry (do 4 poziomów, bez `.`-folderów): `vcredist*.exe`, `vc_redist*.exe`, `vc_red*.msi`.
4. Rozpakowanie rekurencyjne w `<gra>/.ps5steam/vcredist/` (pliki tymczasowe usuwane na bieżąco):
   MS Cabinet (libmspack przez `cab_view.c`, osobny dekompresor na każdy kabinet) → pliki; plik złożony OLE (MSI, moduł
   scalający `.msm`) → strumienie zaczynające się jak kontener albo PE; `.exe` → kabinety w środku (IExpress, kontener WiX
   Burn); `.dll` → kandydat. Bibliotekę rozpoznaje **nazwa w katalogu eksportów i architektura** (`pe_export_name`),
   nie klucze plików MSI (`nosxs_mfc80.dll.9BAE…`, `FL_mfc90_dll_…`).
   VC++ 2005: `exe → kabinet → vcredist.msi → Microsoft_VC80_MFC_x86.msm → MergeModule.CABinet → mfc80.dll`.
5. Znalezione biblioteki zapisujemy obok programu (nazwa z importu, małymi literami; atomowo; istniejący plik zostaje).
   Importy nowych bibliotek sprawdzamy jeszcze raz (do 3 rund).
6. Wyszukiwanie bez wyniku zapisuje `vcredist.stamp` (skrót brakujących nazw i instalatorów: ścieżka, rozmiar, czas) —
   następne starty z tym samym stanem nic nie rozpakowują (`VC_REDIST_UNCHANGED`).

Limity: kontener w kontenerze do 6 poziomów, jeden plik do 256 MiB, łącznie 1 GiB i 20 000 plików na start, instalator do
512 MiB, 32 brakujące nazwy naraz. Strumienie mini (< 4 KiB) plików OLE i pliki kabinetów mniejsze niż 4 KiB są pomijane bez
rozpakowania i liczenia (od 1.0.10: pakiet VC++ 2015–2022 ma ok. 17 000 małych manifestów XML w zagnieżdżonych kabinetach, które
wcześniej zużywały limit 20 000 plików przed kabinetem z `mfc140.dll`).

Prawdziwy `vcredist_x86.exe` 2005 SP1 (8.0.50727.6195, 2 710 520 B): 14 kontenerów, `mfc80.dll`, `mfc80u.dll`,
`mfcm80.dll`, `msvcr80.dll` identyczne z wynikiem 7-Zip, 0,7 s na Macu (próba lokalna, plik poza repozytorium).
Prawdziwy `vc_redist.x64.exe` 2015–2022 (25 635 768 B, WiX Burn: kontener doklejony do `.exe`, MSZIP → `a0…a13` → kabinety MSI):
`mfc140.dll`, `mfc140u.dll`, `mfcm140.dll` w 1,5 s (Horizon Zero Dawn importuje `mfc140.dll`).

## 4. Diagnostyka

`runtime.stage 865` = liczba zapisanych bibliotek. `runtime.failed 865` = `VC_REDIST_* × 1000 + liczba brakujących nazw`:
2000 brak instalatora, 3000 brak w instalatorach, 4000 błąd. Bez nazw bibliotek i ścieżek.

## 5. Testy

`tests/test_vc_redist.py` (ASan/UBSan, libmspack): syntetyczny układ VC++ 2005 (exe → kabinet → MSI → `.msm` → kabinet →
DLL), rozpoznanie po nazwie eksportu i maszynie, istniejący plik zostaje, uszkodzone kontenery bez awarii, `prepare` na
drzewie gry (brakująca biblioteka zapisana raz, biblioteka z biblioteki obok programu), pieczątka, brak folderu wbudowanych.
`tests/test_steam_depot.py`: wybór depotu VC (nazwa), pominięcie DirectX i zbyt dużego depotu.

## 6. Odbiór na PS5

| Krok | Działanie | Oczekiwane |
|------|-----------|------------|
| V1 | Aktualizacja Fahrenheit (pojawi się depot VC 2005) | pobranie kilku MB, `_CommonRedist/vcredist/2005/` w folderze gry |
| V2 | Start (profil: plik automatyczny = `FahrenheitSub.exe`) | `runtime.stage 865 ≥ 1`, `mfc80.dll` obok programu, gra startuje |
| V3 | Drugi start | nic nie rozpakowane (biblioteka już jest), bez `runtime.failed 865` |

Wynik 2026-11-02: V1 i V2 **OK** (gra działa; mysz — kółko i środkowy przycisk — też). V3 nie sprawdzane osobno.
