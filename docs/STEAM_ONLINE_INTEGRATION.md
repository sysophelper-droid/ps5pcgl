# Steam Online dla programistów

[English version](en/STEAM_ONLINE_INTEGRATION.md)

[Instrukcja gracza](STEAM_ONLINE.md) · [Runtime .45](RUNTIME_45.md) · [Pochodzenie kodu](DEPENDENCIES.md)

- `scripts/native_app.py` kompiluje moduł [steam_online](../steam_online) i wspólny rdzeń pomocników. LLVM 18 buduje oba pliki PE ze źródeł. Przed pakowaniem porównujemy ich SHA-256 z `host_sha` w `client.c`. Pliki Valve pozostają poza pakietem aplikacji.
- Po instalacji sprawdzamy pełny wykaz z archiwum. Przy kolejnych uruchomieniach sprawdzamy sumy plików DLL i EXE, dopuszczając zmiany danych klienta. Dodatkowe programy i biblioteki w katalogu klienta oraz w `bin` są odrzucane. Wątek sesji ponownie sprawdza tylko wybranego pomocnika i ładowane przez niego biblioteki. Sprawdzanie sum można anulować.
- Skan CEG pomija metadane instalacji, redystrybucje i programy bez sygnatury PE. Ograniczenia przeszukiwania oznacza pole `SoCeg.incomplete`. Trafienia zachowują ważność, a niepełny skan bez trafień oznacza zwykły start online ze wskazówką. Przy CEG pięć wpisów zajmują wyłącznie wymagane zmienne. Ustawienia gracza zostają w profilu.
- Usuwamy tylko rozpoznane pliki częściowe. Instalator zachowuje bieżące archiwum, a Warsztat sprząta po pełnej liście i po usunięciu elementu. Niepełna lista nie upoważnia do sprzątania.
- `provider_steam.c` rejestruje opcjonalne funkcje w `SteamNative`. Wątek sesji odbiera pole 6 odpowiedzi QR i zdarzenia 766/767. Wysyłka 716/815 następuje poza odbiornikiem po zgodzie. UI dostaje wiersze z kluczami i18n i tekstem do wyświetlenia.
- Pod blokadą gry przywracamy oryginały, skanujemy CEG i rezerwujemy w `build_spec` cztery albo pięć wierszy. Pliki `pending-*` powstają przed przekazaniem. Po udanym `so_cleanup` wpis przechodzi do `kept-*` przy zgodzie właściciela lub znika. Wpisy `ids-*` pozwalają wycofać własne pliki ID przy powrocie offline. Katalog `steam-online` i dane przekazania pozostają prywatne.
- Warsztat działa w jednej operacji między sesjami. Po zmianie odnawiamy ACF, a po instalacji emulacji także `mods.json`. Nie przenosimy zgody w presetach.

Testy na hoście uruchamiają `python3 -m unittest tests.test_steam_online tests.test_runtime45` oraz `python3 steam_online/tests/run.py --toolchain .toolchain`. Opcja `--fork` przyjmuje także drzewo po 0165 i sprawdza wtedy gotowy kod tytułu.

## Wybór i zgodność klienta

Przy pierwszej instalacji online i w wątku ustawień pobieramy `steam_client_win64` przez HTTPS z weryfikacją certyfikatu, ogólnym nagłówkiem User-Agent i bez danych konta. Czytamy tylko pierwszy kompletny obiekt `win64`. Decyzja gracza dotyczy dokładnie tego opisu `bins_win64`, który pokazano w oknie. Wspólny wątek wyklucza równoczesną aktualizację aplikacji lub runtime’u. Blokada gry wyklucza start i zadania Warsztatu. Suma wykazu plików trafia do prywatnego katalogu nadrzędnego poza folderem klienta. Sprawdzamy nowy katalog przed przeniesieniem starego. Po przerwaniu drugiej zmiany nazwy odzyskujemy starą wersję.

`resolver.c` czyta sekcje PE z pliku jako dane. Z RTTI MSVC odnajduje główną tablicę metod każdej klasy mapującej i sprawdza nazwy wskazywane względem RIP lub przez instrukcje push z adresem. Licencję sprawdzamy publicznym SteamApps009. Prywatny odpowiednik służy wyłącznie do sprawdzenia przesunięcia (181 na 182). W CEG usługa udostępnia nazwany eksport `SteamService_StartThread`.

Sam napis Napis `CLIENTENGINE_INTERFACE_VERSION005` i pięć wzorców kodu służą do kontroli wstępnej. Między badanymi wersjami tablica silnika wzrosła z 81 do 84 wpisów. Przed załadowaniem DLL pomocnicy odtwarzają tablicę metod z pliku o sprawdzonej sumie. Dla znanej sumy wymagamy też zgodności z zapisanym układem. Nowa suma jest dopuszczalna po jednoznacznym rozpoznaniu każdej metody. Indeksy mają 16 bitów, a limit wyszukiwania wynosi 512 wpisów. Starsze tablice bajtowe odtwarzamy lokalnie.

Na obu architekturach w obu pakietach konstruktory umieszczają `IClientUserMap`, `IClientFriendsMap` i `IClientSharedConnectionMap` w polach zwracanych przez pozycje 8, 13 i 69 (24, 32, 280 bajtów w x64 i 20, 24, 148 w x86). Pozycja 14 zwraca `IClientUtilsMap` z rekordu kanału. Każda klasa dziedziczy odpowiedni interfejs z przesunięciem zero przez `InterfaceMapBase`. Pomocnicy wymagają dokładnej tablicy `CSteamClient` oraz niezerowych uchwytów użytkownika i kanału z pozycji 2. Przed wywołaniem metod zwróconych interfejsów oraz ponownie przed przekazaniem tokena sprawdzają wskaźniki tablic, lokalizatory obiektów RTTI, główny łańcuch niewirtualnych klas bazowych i adresy metod w załadowanej DLL. Jedynie sam wskaźnik tablicy może pochodzić ze sterty. Odczytuje go system. Kontrole potwierdzają układ interfejsów, ale nie dowodzą znaczenia dowolnego przyszłego kodu maszynowego.

Etap 07 oznacza niezgodność. Pomocnik nie wywołuje wtedy wylogowania. W katalogu danej instalacji zapisuje atomowo tryb, sumę klienta i wynik. Odzyskiwanie zachowuje `.client-prior` do sygnału gotowości albo zapisuje odrzucenie wersji dla danego trybu przed przywróceniem poprzedniego katalogu. Bez poprzedniej instalacji tylko jawny wybór wbudowanego opisu 1792618285 pozwala cofnąć wersję. Odrzucenie podczas startu pozostaje w mocy po aktualizacji aplikacji. Błąd analizy statycznej można wtedy sprawdzić ponownie. Kontrola wolnego miejsca uwzględnia cały nowy katalog i archiwum obok zachowanych klientów. Bufor wykazu zajmuje do 256 KiB z budżetu pamięci.

Uruchom `steam_online/tests/run.py` z opcjami `--valve VDF ZIP --second VDF ZIP`, aby sprawdzić obie wersje, zmodyfikowane pliki i aktualizację. Nie uruchamiaj ani nie dodawaj do repozytorium materiałów wejściowych.
