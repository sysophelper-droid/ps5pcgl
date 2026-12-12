# Kandydaci do pierwszych gier (zadanie 39)

[English version](en/GAME_CANDIDATES.md)

Wygenerowano: 2026-10-25 przez `scripts/steam_candidates.py` (preflight hosta na prawdziwym koncie, poświadczenie z Pęku kluczy przez stdin, bez SteamID/tokenów/kluczy w wynikach).

Macierz **rozróżnia dostępność plików** (licencja depotu potwierdzona kluczem, manifest pobrany i sparsowany) od **zgodności uruchomienia** (wymaga analizy PE — zadanie 51, SteamStub — 52a, próby na PS5 — 57). Wskazówki o silniku/API graficznym pochodzą wyłącznie z nazw plików w manifeście.

## Podsumowanie konta (agregaty)

| Miara | Wartość |
| --- | --- |
| Aplikacje w bibliotece | 337 |
| Gry (typ `game`) | 51 |
| Gry z appinfo sparsowanym przez `steam_appinfo_parse` | 51 |
| Gry z depotami Windows wybranymi przez `steam_depot_select` | 51 |
| Gry jednoosobowe (kategoria 2) | 47 |
| Serwery CDN (HTTPS) | 16 (16) |
| `cell_id` z logowania | tak |
| Pamięć zarządzana po zakończeniu | 0 B |

## Depot bez licencji (DoD zadania 41)

AppID 1091500, depot 1091501: pakiety konta zawierają depot: nie; żądanie klucza: **odrzucone** (kod -6, EResult 15); bufor klucza wyzerowany: tak.

## Macierz

| Gra (AppID) | Rozmiar Windows | Arch | Pliki | Dostępność plików | Steam API | Silnik / API (nazwy plików) | Pad | Steam Deck | Zgodność uruchomienia |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Mini Thief (481870) | 19.0 MiB | dowolna | 55 | dostępne (klucz + manifest) | steam_api64 | GameMaker | pełne | brak danych | nieznana — SteamStub: sprawdzane po pobraniu (zadanie 51/52a) |
| OTXO (1608640) | 203.6 MiB | dowolna | 22 | dostępne (klucz + manifest) | steam_api64 | GameMaker | pełne | zweryfikowana | nieznana — SteamStub: sprawdzane po pobraniu (zadanie 51/52a) |
| Kao the Kangaroo (2000 re-release) (2360020) | 257.0 MiB | dowolna | 12 | dostępne (klucz + manifest) | nie wykryto | brak wskazówek | brak danych | grywalna | nieznana — SteamStub: sprawdzane po pobraniu (zadanie 51/52a) |
| Hue (383270) | 316.9 MiB | dowolna | 331 | dostępne (klucz + manifest) | steam_api | Mono, .NET | pełne | grywalna | nieznana — SteamStub: sprawdzane po pobraniu (zadanie 51/52a) |
| Kao the Kangaroo: Mystery of the Volcano (2360030) | 476.8 MiB | dowolna | 38 | dostępne (klucz + manifest) | nie wykryto | brak wskazówek | częściowe | grywalna | nieznana — SteamStub: sprawdzane po pobraniu (zadanie 51/52a) |

## Szczegóły kandydatów

### Mini Thief (481870)

- Jednoosobowa: tak, wieloosobowa: tak; Steam Cloud: tak (reguły plików zapisu: 2).
- Uruchomienie (appinfo): `MiniThief.exe` (Windows, dowolna, domyślna); `Mini_Thief` (inny OS, dowolna, domyślna)

- Depot 481871: 19.0 MiB, arch dowolna, język `wszystkie`; pakiet: 1; klucz: 0 (EResult 1); kod manifestu: 0; HTTP: 200; manifest: 0; manifest 6.9 KiB (ZIP), pobranie+parsowanie 530 ms; plików 55, katalogów 1, dowiązań 0, kolizji wielkości liter 0, najdłuższa ścieżka 21 B, fragmentów 70, największy fragment 1.0 MiB (1.0 MiB na CDN); exe w katalogu głównym: `MiniThief.exe`

### OTXO (1608640)

- Jednoosobowa: tak, wieloosobowa: nie; Steam Cloud: tak (reguły plików zapisu: 1).
- Uruchomienie (appinfo): `OTXO_Release.exe` (Windows, dowolna, domyślna)

- Depot 1608641: 203.6 MiB, arch dowolna, język `wszystkie`; pakiet: 1; klucz: 0 (EResult 1); kod manifestu: 0; HTTP: 200; manifest: 0; manifest 10.2 KiB (ZIP), pobranie+parsowanie 484 ms; plików 22, katalogów 0, dowiązań 0, kolizji wielkości liter 0, najdłuższa ścieżka 34 B, fragmentów 231, największy fragment 1.0 MiB (1.0 MiB na CDN); exe w katalogu głównym: `OTXO_Release.exe`

### Kao the Kangaroo (2000 re-release) (2360020)

- Jednoosobowa: tak, wieloosobowa: nie; Steam Cloud: nie (reguły plików zapisu: 0).
- Uruchomienie (appinfo): `kao.exe` (Windows, dowolna, domyślna); `Configuration.exe` (Windows, dowolna)

- Depot 2360021: 257.0 MiB, arch dowolna, język `wszystkie`; pakiet: 1; klucz: 0 (EResult 1); kod manifestu: 0; HTTP: 200; manifest: 0; manifest 10.9 KiB (ZIP), pobranie+parsowanie 369 ms; plików 12, katalogów 0, dowiązań 0, kolizji wielkości liter 0, najdłuższa ścieżka 17 B, fragmentów 282, największy fragment 1.0 MiB (896.8 KiB na CDN); exe w katalogu głównym: `Configuration.exe`, `kao.exe`

### Hue (383270)

- Jednoosobowa: tak, wieloosobowa: nie; Steam Cloud: tak (reguły plików zapisu: 0).
- Uruchomienie (appinfo): `Hue.exe` (Windows, dowolna, domyślna); `Hue.app\Contents\MacOS\Hue` (inny OS, dowolna, domyślna); `Hue.x86` (inny OS, x86, domyślna); `Hue.x86_64` (inny OS, x64, domyślna)

- Depot 383271: 316.9 MiB, arch dowolna, język `wszystkie`; pakiet: 1; klucz: 0 (EResult 1); kod manifestu: 0; HTTP: 200; manifest: 0; manifest 52.1 KiB (ZIP), pobranie+parsowanie 485 ms; plików 331, katalogów 12, dowiązań 0, kolizji wielkości liter 0, najdłuższa ścieżka 56 B, fragmentów 575, największy fragment 1.0 MiB (1.0 MiB na CDN); exe w katalogu głównym: `Hue.exe`

### Kao the Kangaroo: Mystery of the Volcano (2360030)

- Jednoosobowa: tak, wieloosobowa: nie; Steam Cloud: nie (reguły plików zapisu: 0).
- Uruchomienie (appinfo): `kao_tw.exe` (Windows, dowolna, domyślna)

- Depot 2360031: 476.8 MiB, arch dowolna, język `wszystkie`; pakiet: 1; klucz: 0 (EResult 1); kod manifestu: 0; HTTP: 200; manifest: 0; manifest 20.9 KiB (ZIP), pobranie+parsowanie 751 ms; plików 38, katalogów 6, dowiązań 0, kolizji wielkości liter 0, najdłuższa ścieżka 38 B, fragmentów 521, największy fragment 1.0 MiB (1.0 MiB na CDN); exe w katalogu głównym: `Configuration.exe`, `kao_tw.exe`

## Legenda i ograniczenia

- „Dostępność plików”: klucz depotu (EMsg 5438/5439, EResult 1) + kod manifestu + manifest pobrany przez HTTPS (`steam_http_get`, limit 8 MiB) i sparsowany przez `steam_manifest_parse` (CRC, odszyfrowanie nazw, walidacja ścieżek). Manifesty większe niż 8 MiB czekają na klienta CDN (WP-C).
- „Zgodność uruchomienia”: zawsze „nieznana” do czasu analizy PE (zadanie 51), SteamStub (52a) i prób na PS5 (57). Wskazówki anti-cheat/DRM obniżają szanse.
- Kolumna „Pad” pochodzi z `common/controller_support` i kategorii 18/28; „Steam Deck” z `common/steam_deck_compatibility/category` (1–3) — tylko orientacyjnie (Proton ≠ prospero-win).
- Kandydaci: najmniejsze gry jednoosobowe z treścią Windows ≤ 8 GiB (gdy jest ich mniej niż 3 — dowolne gry).


## Wyniki prób na PS5 (2026-10-25)

| Gra | Nośnik | Wynik |
| --- | --- | --- |
| Mini Thief (481870) | pamięć wewnętrzna | instalacja OK (55 plików, ~4,5 s), Steamworks (gbe), start w prospero-win, sterowanie, powrót do PS5Steam i Cloud po grze — **działa** |
| OTXO (1608640) | wybrany przez użytkownika | start, obraz, dźwięk, pad, powrót — **działa** (0e41925d7608) |
| Hue (383270) | wybrany przez użytkownika | start, obraz, dźwięk, pad, powrót — **działa** (0e41925d7608) |
| Kao the Kangaroo (2000) (2360020) | USB exFAT | instalacja OK, SteamStub zdjęty z kopii, start z USB, OpenGL (Zink); pad XInput nie działa (gra bez XInput), mapowanie pada na klawiaturę działa, dźwięk OK; grafika z dołączonym wrapperem `ddraw.dll` błędna; po ustawieniu w profilu **DirectDraw = Wbudowany Wine** (`ddraw=b`) grafika poprawna — **działa** (build 0e41925d7608) |
