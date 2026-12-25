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

Sam napis `CLIENTENGINE_INTERFACE_VERSION005` nie identyfikuje metod bez nazw. Między badanymi wersjami tablica `CSteamClient` wzrosła z 81 do 84 wpisów. Pozycje 8, 13 i 69 zwracają różne pola rekordu użytkownika (24, 32, 280 bajtów w x64 i 20, 24, 148 w x86). Pozycja 14 odwołuje się do rekordu kanału. Pozycja 2 ma odrębną ścieżkę tworzenia. Te wzorce pozwalają sprawdzić znany kod, lecz nie dowodzą zgodności nowej DLL. Obaj pomocnicy wymagają zgodnej sumy sprawdzonej biblioteki i tablicy metod przed załadowaniem oraz ponownie przed przekazaniem tokena. Przed rozszerzeniem `client_build.h` trzeba niezależnie sprawdzić nowe biblioteki. Zapamiętujemy nieobsługiwane wydanie dla danego trybu i wersji aplikacji. Wbudowany opis 1792618285 proponujemy wyłącznie przy pierwszej instalacji.

Uruchom `steam_online/tests/run.py` z opcjami `--valve VDF ZIP --second VDF ZIP`, aby sprawdzić obie wersje, zmodyfikowane pliki i aktualizację. Nie uruchamiaj ani nie dodawaj do repozytorium materiałów wejściowych.
