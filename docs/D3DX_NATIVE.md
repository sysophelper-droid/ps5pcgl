# Natywny D3DX

[English version](en/D3DX_NATIVE.md)

Od aplikacji 1.2.9. Moduł `src/d3dx_native.c`, krok `d3dx_native_step` w `build_spec` (`src/game_launch.c`).

## Po co

Wbudowany w Wine D3DX (`d3dx9_NN` i kompilator HLSL vkd3d-shader) nie kompiluje części shaderów starych gier:

| Gra | Objaw z wbudowanym D3DX |
| --- | --- |
| Call of Juarez (GOG, `d3dx9_29`) | w rozgrywce czarny świat; widać tylko HUD (celownik, kompas, cele) |
| Call of Juarez: Bound in Blood (GOG/Steam, `d3dx9_39`) | po utworzeniu urządzenia D3D9 awaria w `engine_x86.dll+0x154c0` (śmieciowy obiekt profilu shaderów `ps_`/`vs_`) |

Natywny D3DX Microsoftu (jak `winetricks d3dx9` na PC) naprawia takie gry.

## Skąd biorą się biblioteki

Niczego Microsoftu nie dołączamy ani nie pobieramy. Biblioteki pochodzą z kabinetów redystrybucji DirectX, które mają
posiadane gry (`Feb2006_d3dx9_29_x86.cab`, `Aug2008_d3dx9_39_x86.cab` …: `DirectX\` Bound in Blood,
`Support\DirectX\Jun2010\` Gunslingera, `_CommonRedist\DirectX\…` gier Steam):

1. pamięć podręczna `<prospero>/redist/d3dx/{syswow64,system32}/<nazwa>.dll` (wspólna dla wszystkich gier);
2. inaczej kabinet `*_<nazwa>_x86.cab` (`_x64` dla gier 64-bitowych) w folderze gry, potem w folderach gier obok niej
   (ten sam katalog gier); szukamy do 4 poziomów w głąb, tylko w folderach o nazwach redystrybucji (`DirectX`, `Redist`,
   `Support`, `_CommonRedist`, `Jun2010` …), najwyżej 512 folderów gier i 4096 folderów;
3. plik wyjęty z kabinetu musi być DLL PE właściwej architektury; trafia do pamięci podręcznej, potem do
   `<prefiks>/drive_c/windows/syswow64` (gry 32-bitowe) albo `system32` (64-bitowe), a profil dostaje `<nazwa>=n`.

Nazwy: `d3dx9_24`–`d3dx9_43`, `d3dx10` i `d3dx10_33`–`_43`, `d3dx11_42`/`_43`, `d3dcompiler_33`–`_43`; `d3dx9/10/11_NN` od 40
dociąga `d3dcompiler_NN`. Położone nazwy są zapisane w `<prefiks>/.ps5steam-d3dx`; kolejny start usuwa te, których gra już nie
chce (natywny DLL w folderze systemowym wygrałby nawet bez override). Plików, których aplikacja nie położyła, nie rusza.

## Kiedy

| „Natywny D3DX” (Opcje runtime, rekord profilu v15) | Co dostaje gra |
| --- | --- |
| Automatycznie (domyślnie) | biblioteki z wierszy „tylko natywny” tabeli poprawek (`assets/game_fixes.tsv`: Call of Juarez GOG `1909524379` → `d3dx9_29`, Bound in Blood GOG `1770556474` i Steam `21980` → `d3dx9_39`) |
| Włączony | to samo plus importy D3DX plików `.exe`/`.dll` z folderu pliku startowego (najwyżej 64 pliki, architektura gry) |
| Wyłączony | nic (także wbrew tabeli); wcześniej położone biblioteki są usuwane |

Gry, które dziś działają, nie zmieniają się, dopóki gracz nie włączy opcji albo gra nie trafi do tabeli. Gdy żadna posiadana
gra nie ma kabinetu z potrzebną wersją, start trwa dalej z wbudowanym D3DX.

## Diagnostyka

`runtime.stage 871` = biblioteki w prefiksie + 10 × brakujące (bez kabinetu) + 100 × wyjęte teraz z kabinetów + 1000 × usunięte
(każda składowa < 10); `runtime.failed 871` = errno. Bez nazw gier i ścieżek.

## Testy hosta

- `tests/test_d3dx_native.py`: nazwy i `d3dcompiler` dla 40+, importy wg architektury (także opóźnione, bez dowiązań),
  wyjęcie z kabinetu tej gry i gry obok (zapisany i MSZIP), zła architektura, foldery spoza redystrybucji, pamięć podręczna,
  64-bit, znacznik i usuwanie, cudze pliki nietknięte.
- `tests/test_game_launch.py` `test_native_d3dx_from_a_sibling_games_cabinet`: Automatycznie bez wiersza → nic; Włączony →
  DLL w `syswow64` i `d3dx9_29=n` w profilu; Wyłączony → usunięte.
- `tests/test_game_profile.py` `test_version_15_record_carries_the_d3dx_choice`, `tests/test_app_shell.py` (wiersz na końcu
  Opcji runtime).

## Próby PS5

| Próba | Kryterium |
| --- | --- |
| **D1** Call of Juarez (GOG) | `d3dx9_29` z kabinetu Bound in Blood albo Gunslingera (foldery obok); świat widoczny w rozgrywce |
| **D2** Bound in Blood (GOG) | gra przechodzi przez utworzenie urządzenia bez awarii w `engine_x86.dll` |
| **D3** Wyłączony | biblioteki znikają z prefiksu, gra wraca do wbudowanego D3DX |
