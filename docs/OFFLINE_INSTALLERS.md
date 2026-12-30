# Instalatory offline

[English version](en/OFFLINE_INSTALLERS.md)

## Przygotowanie USB

Na dysku exFAT utwórz folder `gameinstall/` w katalogu głównym. Skopiuj do niego plik `setup_*.exe` oraz wszystkie pasujące
części `setup_*-N.bin`. Każdy zestaw może też leżeć w osobnym podfolderze `gameinstall/<gra>/`. Części muszą leżeć obok pliku EXE.
Lista pokazuje nazwę i wersję produktu z nagłówka Inno Setup, jeśli są dostępne. Okno wyboru dysku pokazuje rozmiar plików gry po rozpakowaniu
z tabeli plików instalatora albo „Rozmiar nieznany”, gdy tabeli nie udało się odczytać.

## Gra w jednym pliku ZIP

Skopiuj `Moja gra.zip` na dysk USB exFAT lub do `/data`. Lista **Instalatory offline** sprawdza katalog główny,
`Games/` na dysku zewnętrznym, `/data/ps5pcgamelauncher/local/` oraz `gameinstall/` z jednym poziomem podfolderów.
Wybierz **Skanuj dyski ponownie** po zmianie nośnika. Lista mieści 32 pozycje, skan sprawdza do 64 archiwów na nośnik
i do 1024 wpisów na przeszukiwany katalog główny wraz z podfolderami.

Skan czyta spis plików. Szuka programu EXE według reguł gier lokalnych (do sześciu poziomów) lub pojedynczego
skryptu BAT albo CMD. Pomija m.in. narzędzia instalacyjne, typowe foldery modów i zapisów oraz wydania launchera.
Nazwa programu to wskazówka. Pełne rozpoznanie pliku EXE następuje w bibliotece po instalacji.

Wybierz pozycję **ZIP**. Okno pokazuje rozmiar archiwum, rozmiar po rozpakowaniu i dostępne miejsce po odjęciu rezerwy
(60 GiB na `/data`, 16 GiB na pamięci rozszerzonej). Kontrola uwzględnia też miejsce na foldery i zaokrąglenie rozmiarów
plików do bloków. Jeśli wszystkie wpisy mają jeden wspólny folder, jego zawartość trafia bezpośrednio do
`<nośnik>/ps5pcgamelauncher/games/Moja gra/`. Folder `__MACOSX` i pliki `.DS_Store`, które dodaje Finder na Macu, są pomijane. Istniejący folder pozostaje bez zmian. **Usuń grę** usuwa zainstalowany
folder. Archiwum źródłowe zostaje również po błędzie lub anulowaniu.

Obsługiwane są pojedyncze archiwa ZIP i ZIP64 bez szyfrowania, bez kompresji lub z Deflate, także z plikami powyżej
4 GiB. Limity to 1 TiB na archiwum, 512 GiB po rozpakowaniu, 500:1 dla całego archiwum, 100 000 wpisów i 16 MiB spisu.
Ścieżka UTF-8 może mieć do 512 bajtów i 16 elementów po pominięciu wspólnego folderu. Obowiązują zasady nazw Windows
i exFAT. Aplikacja odrzuca m.in. dowiązania, ścieżki bezwzględne, `..`, powtórzenia i różne zapisy wielkości liter
tej samej ścieżki. Rozpakowuje strumieniowo do ukrytego folderu i sprawdza długość i CRC-32 każdego pliku przed
udostępnieniem gry. Po restarcie podłącz nośnik i ponownie wybierz archiwum. Skan odzyskuje miejsce zajęte przez
oznaczone katalogi tymczasowe `.offline-XXXXXXXX` po przerwanym rozpakowaniu ZIP.

## Instalacja i uruchomienie

Otwórz **Instalatory offline** z menu opcji biblioteki lub z Ustawień. Po wybraniu instalatora wskaż dysk docelowy. Aplikacja
sprawdza deklarowany rozmiar danych i dostępne miejsce na wybranym dysku. W **Pobieraniu** widać postęp, można wstrzymać zadanie
lub je anulować. Wznowienie wstrzymanego zadania zaczyna rozpakowywanie od początku.

Po weryfikacji gra pojawia się w bibliotece **Lokalne**. Pliki z instalatora Inno Setup trafiają do `<nośnik>/ps5pcgamelauncher/games/<nazwa instalatora bez .exe>`.
Instalacja zgłosi konflikt, jeśli katalog docelowy już istnieje. Nieudana lub anulowana instalacja usuwa katalog tymczasowy,
gdy nośnik docelowy nadal jest dostępny. Katalogi tymczasowe `.offline-XXXXXXXX` pozostawione po odłączeniu nośnika lub
zaniku zasilania są usuwane na początku kolejnej instalacji offline na ten dysk. Zadania offline są przechowywane w pamięci
na czas pracy aplikacji.

Gra zainstalowana z instalatora ma w bibliotece klucz `offline-data/<folder>` na dysku wewnętrznym albo `offline-usb/<folder>`
na dysku zewnętrznym. Numer gniazda USB nie wchodzi do klucza, więc gra zachowuje identyfikator po podłączeniu dysku do innego portu.

Gdy gra zawiera `goggame-<id>.info`, launcher korzysta z jej zadania startowego, w tym katalogu roboczego i argumentów.
Przy kilku plikach `.info` (gra z DLC) wybiera grę bazową (`gameId` równe `rootGameId`), potem plik z zadaniem startowym,
a na końcu najmniejszy numer.
W pozostałych przypadkach wybiera plik według zasad [gier lokalnych](LOCAL_GAMES.md#12-instalatory-offline-i-skrypty-startowe).

## Zgodność i limity Inno Setup

| Obszar | Obsługa |
| --- | --- |
| Format | Układy Inno Setup 5.2–5.6 oraz 6.0–6.7, w tym Unicode. Zgodność z konkretnymi wydaniami GOG wymaga prób na konsoli. |
| Kompresja | Dane niekompresowane, zlib, LZMA1 i LZMA2, w tym instalatory wieloczęściowe i bloki solid. Szyfrowanie i bzip2 zwracają osobne błędy. |
| Integralność | CRC-32 tabeli offsetów, bloków nagłówka i ramek, Adler-32 strumienia zlib oraz MD5, SHA-1 lub SHA-256 plików według wersji. |
| Zawartość | Pliki z `{app}` i obsługiwane pliki GOG Galaxy. Ścieżki pominiętych plików, w tym wykrytych redistów i plików `external` (kopiowanych z nośnika instalacyjnego, bez danych w instalatorze), są dostępne w raporcie i w `.ps5pcgl-offline-skipped` (do 64 pozycji). Ten sam plik docelowy w kilku wpisach (wersje językowe, pary 32/64-bit) zapisuje się raz, tak jak w Inno: wygrywa wpis dla języka angielskiego lub pierwszego języka instalatora i trybu 64-bit, a przy remisie wpis późniejszy. |
| Limity | 32 instalatory na liście, 256 części, 100 000 wpisów na tabelę, dwa nagłówki po maksymalnie 24 MiB i słownik do 64 MiB. Rozmiar danych do 512 GiB. Dekompresja każdego bloku kończy się na zadeklarowanym rozmiarze, a zapisywane pliki muszą zmieścić się w wolnym miejscu. Brak limitu proporcji kompresji, bo dane wypełnione zerami osiągają w LZMA około 7000:1. |

Aplikacja odczytuje dane instalatora i nie wykonuje jego kodu, rejestracji, skryptów ani instalatorów redystrybucyjnych.
Od wersji 1.4.6 launcher potrafi złożyć pliki gry także z fragmentów GOG Galaxy w `{tmp}`. Obsługuje wariant z osobnymi
blokami zlib w nieskompresowanych blokach Inno z SHA-1. Odczytuje ścieżki, kolejność i rozmiary z parametrów
`before_install` i `after_install`, sprawdza MD5 każdego fragmentu i całego pliku. Zależności z `before_install_dependency`
pomija. Pakiety z częściami RAR i inne warianty składania plików mogą wymagać instalacji na PC.

W pakietach offline Galaxy zawartość `__support/app/` trafia do katalogu gry. Limit 16 elementów ścieżki obejmuje
nazwę pliku i foldery pod katalogiem gry. Prefiks `__support/app/` nie wlicza się do limitu. Zwykły plik gry ma
pierwszeństwo przed plikiem zapasowym o tej samej ścieżce.

Dla Icewind Dale II (GOG 1207658891) instalator zapisuje bezwzględne ścieżki Wine w sekcji `[Alias]` pliku
`icewind2.ini`. Po przeniesieniu lub skopiowaniu gry launcher aktualizuje razem `HD0:`, `CD1:` i `CD2:` tylko
w folderze docelowym. Wymaga prawidłowego znacznika `.ps5pcgl-offline` i pliku INI o rozmiarze do 64 KiB.
Każda wartość musi występować raz i dokładnie odpowiadać lokalizacji źródłowej. Przed zapisem launcher usuwa
pozostałość po przerwanej aktualizacji `.ps5pcgl-offline-ini` tylko wtedy, gdy jest to zwykły plik.
Gdy aktualizacja jest niemożliwa, plik INI pozostaje bez zmian, a diagnostyka zapisuje `download.state` 4282
z kodem 1. Ręczne przeniesienie folderu i zmiana portu USB nie aktualizują ścieżek.

Niektóre zmodyfikowane warianty nagłówków GOG mogą wymagać dodatkowego opisu formatu. Zobacz
[próby odbiorcze](OFFLINE_INSTALLERS_VERIFICATION.md) i [źródła Inno Setup](https://github.com/jrsoftware/issrc).
