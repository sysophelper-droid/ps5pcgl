# Rodzina Steam

[English](en/STEAM_FAMILY.md) · Aplikacja 1.5.1 przed wydaniem. Sprawdzona na konsoli 2026-12-29 z prawdziwą Rodziną Steam: gry widoczne, dwie zagrane, własne gry bez zmian. Bez próby: DLC rodziny, utrata dostępu, start offline, zajęta kopia.

## Jak korzystać z gier rodziny

Zaloguj się na **własne konto Steam**. W oknie konta Steam wybierz **Synchronizuj bibliotekę**. Gry udostępnione Tobie mają oznaczenie **Rodzina** i opis w szczegółach. Jeśli masz też własną licencję, zobaczysz tylko własny egzemplarz. Dodatki z egzemplarza rodziny nie przechodzą na własny.

Gdy w oknie konta widać **Sprawdzanie gier z Rodziny Steam…**, można już przeglądać własne gry. Jeśli sprawdzenie się nie uda, w tym samym oknie pojawi się informacja, że lista może być nieaktualna. Wcześniejsze gry rodziny mogą pozostać widoczne. Ponowna synchronizacja powtórzy sprawdzenie.

Instaluj, aktualizuj, sprawdzaj pliki i graj jak zwykle. Przy pierwszym użyciu zapisanej gry rodziny online aplikacja potwierdza egzemplarz podczas sprawdzania licencji lub pobierania danych gry. Możesz anulować operację. Jeśli zabraknie potwierdzenia, operacja się zatrzyma. Możesz spróbować ponownie. Lista DLC zależy od wybranego egzemplarza i zgody Steam. Przy kilku egzemplarzach aplikacja wybiera pierwszego pasującego właściciela z odpowiedzi Steam. Nie łączy DLC od kilku osób ani nie zmienia egzemplarza po odmowie. Osiągnięcia, czas gry i zapisy w chmurze dotyczą Twojego konta. W trybie Steam Online licencję nadal sprawdza klient Valve.

Opcja **Ustawienia → Ogólne → Pokaż gry z Rodziny Steam** pojawia się, gdy w bibliotece są takie gry. Domyślnie jest włączona. Wyłączenie ukrywa gry w bibliotece, wśród zainstalowanych i ulubionych oraz na ekranie startowym. Instalacje, wpisy w ulubionych i pobieranie pozostają bez zmian. Przy samych grach Epic, GOG lub lokalnych nowa opcja się nie pojawia.

Po utracie dostępu zsynchronizuj bibliotekę. Zainstalowana gra pozostanie w zakładce **Zainstalowane** z informacją o braku licencji i opcją odinstalowania. Pliki i zapisy zostaną na dysku. Jeśli Steam blokuje grę rodziny lub Steam Online, zakończ drugą sesję i spróbuj ponownie. Przy własnej grze w emulacji offline aktywna sesja na PC może uniemożliwić naliczanie czasu przez Steam. Nadal możesz grać. Blokadę zgłoszoną pod nieobecność aplikacji możesz zobaczyć po powrocie. Sama blokada nie wskazuje osoby ani nie potwierdza, że zajęty był jedyny egzemplarz.

**Gra bez sieci** wymaga znanego konta Steam, wpisu w jego bieżącej lub zapisanej bibliotece i pełnej instalacji. Własne gry uruchamiają się jak dotąd, również gdy CM nie odpowiada mimo widocznego połączenia (stan 3), lista licencji jeszcze nie dotarła lub Steam łączy się ponownie (stan 7). Zapisany egzemplarz rodziny można uruchomić offline tylko wtedy, gdy już trwa ponowne łączenie. Gdy Steam nie dostarcza danych startowych, potrzebny jest poprawny plik `.ps5steam/appinfo.bin` tej gry z wcześniejszego przygotowania do startu przy dostępie do sieci. Nadal obowiązują kontrole gry i runtime'u. Plik nie zastępuje logowania po wylogowaniu ani nie unieważnia potwierdzonej utraty dostępu lub odmowy. Gdy nie znamy właściciela egzemplarza rodziny, aplikacja nie zgłasza gry i nie kolejkuje czasu. Steam Online wymaga klienta Valve i jego autoryzacji.

## Jak aplikacja ustala dostęp

Wątek konta udostępnia własny katalog gracza przed opcjonalnymi pytaniami o rodzinę. Zachowuje dotychczasową klasyfikację pakietu 0 i `Player.GetOwnedGames#1`. Pakiet gracza ma pierwszeństwo, nawet gdy ta sama gra występuje w innym pakiecie. Aplikacja pyta CM komunikatem 151, najpierw `FamilyGroups.GetFamilyGroupForUser#1`, potem `FamilyGroups.GetSharedLibraryApps#1`. Nie korzysta z Web API ani z nowych danych logowania.

| Dane | Wynik po synchronizacji |
| --- | --- |
| Gra dopuszczona do udostępniania i pasująca aktywna licencja | Dodaj grę rodziny, jeśli gracz nie ma własnej licencji. |
| Potwierdzony brak grupy, poprawna pusta lista, wykluczenie lub zniknięcie gry | Usuń odpowiednie wpisy rodziny, nawet gdy pozostały cudze licencje. |
| Grupa i gry są, ale brakuje aktywnych pasujących licencji CM | Brak uprawnienia. Pełna lista licencji zastępuje poprzednią. Jeśli Steam pomija licencje rodziny na tym koncie, takie gry mogą się nie pojawić. |
| Brak właściciela, powtórzony właściciel lub osoba spoza grupy, powtórzony AppID, brak tokenu pakietu, pakiet nieznany lub nieczytelny | Pomiń wadliwe wpisy, w tym wszystkie wystąpienia powtórzonego AppID. Zachowaj pozostałe dopasowania. |
| Awaria usługi, brak odpowiedzi, uszkodzony protobuf, niewłaściwa grupa, niepełny odczyt pakietów lub limit | Zachowaj poprzednie gry rodziny tego gracza obok odświeżonych własnych gier. Nie dodawaj nowych uprawnień. Wykluczenia z pełnej odpowiedzi obowiązują również po błędzie odczytu pakietów. Użycie przy dostępie do sieci wymaga potwierdzenia egzemplarza. Po zerwaniu połączenia CM łączy się ponownie. |

`ClientLicenseList` (780) rozdziela cudze licencje według właściciela i pakietu. Sprzeczne tokeny wykluczają daną parę właściciela i pakietu. Błędne cudze wpisy są pomijane, także gdy właściciel jest w ostatnim polu. Błędy we własnych wpisach i uszkodzenie struktury komunikatu nadal powodują odrzucenie listy. Pole 2 zewnętrznej odpowiedzi z listą gier jest ignorowane. Pasuje tylko inny właściciel o niezerowym numerze, wymieniony przy tej grze, pakiet inny niż zero, bez flagi Expired (8) i bez bezpłatnego typu rozliczenia. Brak typu oznacza wartość nieznaną. Domyślne wartości protobuf Steam to Included (0) i Game (1). Każdy niezerowy powód wykluczenia, również nieznany, wyklucza grę. Pytamy też o aplikacje inne niż gry, aby znaleźć DLC (32). Dodatek musi być dopuszczony dla tego samego właściciela, powiązany z grą w jej danych i objęty licencją na aplikację lub depot. Sam pakiet nie dodaje gry do biblioteki. Brak informacji o właścicielu lub DLC może ograniczyć listę. Przy sprawdzaniu kluczy depotów, kodów manifestów, biletów własności i Steam Online obowiązują odpowiedzi Steam. Nie ma nowego wymogu biletu. CEG i zabezpieczenie Denuvo/SUD działają bez zmian.

Start własnej gry nie dodaje zapytania do CM. Pakiet 0, darmowe pakiety, narzędzia, wersje demo i gry przeniesione do kategorii Inne zachowują własne licencje. Sam tytuł w `titles.bin` nie potwierdza ani posiadania, ani utraty dostępu. Przy braku wpisu w katalogu obowiązują dotychczasowe kontrole depotów i DLC. Oznaczenie Rodzina w bieżącej lub zapisanej bibliotece wymaga potwierdzenia online, również przy weryfikacji, naprawie i aktualizacji. Lokalne sprawdzenie plików nadal działa bez sieci.

Powiązania członków z pakietami są w RAM na czas jednej generacji licencji. Przy wpisie z pamięci podręcznej (`-2`) decyduje oznaczenie gry. Po potwierdzeniu kolejne etapy korzystają z tej samej odpowiedzi. Nadal sprawdzane są konto gracza, generacja licencji i blokada gry. Rozłączenie, wymiana listy lub wylogowanie je usuwa. Biblioteka zapisuje tylko rodzaj uprawnienia (bajt 7 dotychczasowego rekordu, wcześniej zero). Filtr korzysta z bitu 4 w `ui-ext.bin`, domyślnie 0. Przy grze rodziny poza Steam Online osobny proces obecności potrzebuje numeru konta do `ClientGamesPlayed.GamePlayed.owner_id` (pole 12). Prywatne jednorazowe żądanie `presence.req` w wersji `PSPRES2` (40 bajtów, tryb 0600) uzupełnia zwykłe żądanie o numery kont gracza i właściciela. Payload usuwa plik zaraz po otwarciu, a przed zgłoszeniem sprawdza gracza i grę. Jeśli payload nie ruszy, aplikacja po 2 sekundach usuwa nieodebrane żądanie i uruchamia grę bez zgłaszania obecności. Po awarii przed odbiorem plik może zostać do następnego startu aplikacji. Przy starcie aplikacja usuwa `presence.req` i `presence.req.tmp`, nawet bez dziennika uruchomienia gry. Anulowanie, błąd wysyłania i wylogowanie również usuwają żądanie. Raport problemu korzysta z listy dozwolonych pól i nie odczytuje żadnego z tych plików. Sesja nadal należy do gracza. `ClientPlayingSessionState` (9600) zgłasza blokadę. Pusty plik `presence.blocked` przekazuje ją po powrocie. `NotifyRunningApps` nie rezerwuje egzemplarza ani nie potwierdza odmowy dostępu do jedynej kopii.

Limity wynoszą 6 członków z graczem, 20 000 własnych i 100 000 cudzych wpisów licencji, 64 KiB dla grupy, 8 MiB dla listy i 20 000 aplikacji w odpowiedzi. Pakiety są odczytywane po 64, maksymalnie 524 288 odwołań do aplikacji i 262 144 do depotów. Przy synchronizacji i potwierdzaniu dostępu na żądanie obowiązuje wspólny limit 60 s na sprawdzenie rodziny. Na grupę przypada do 10 s, na listę gier 20 s i na każdą partię PICS 15 s. Anulowanie, wylogowanie lub wyjście przerywa oczekiwanie. Po przekroczeniu czasu odbioru aplikacja odrzuca potencjalnie niepełną ramkę i ponownie łączy się z CM. W bibliotece na 20 000 pozycji pierwszeństwo mają własne wpisy. Duże bufory korzystają z `memory_budget`.

## Jak odczytać log synchronizacji

`catalog.breakdown` zawiera stałe numery pól i liczniki. Czytaj wpisy danej synchronizacji przed ewentualną późniejszą kontrolą przy instalacji. Zdarzenia nie zawierają tożsamości, tytułów gier ani tokenów.

| Pole | Znaczenie |
| --- | --- |
| 31 / 75 | Cudze licencje odebrane / pozostałe po filtrowaniu i usunięciu powtórzeń |
| 70 | 0 sukces, 1 brak grupy, 2 brak cudzych licencji, 3 błąd pytania o grupę, 4 błąd pytania o aplikacje, 5 błędna odpowiedź, 6 limit, 7 błąd odczytu pakietów, 8 zmiana generacji, 9 połączenie już niedostępne |
| 71 / 72 | Wszystkie aplikacje w odpowiedzi / dopuszczone gry |
| 73 / 74 | Dodane gry rodziny / pominięte ze względu na własny egzemplarz |
| 76 / 77 | Wpisy wykluczone lub nieobsługiwane / gry bez pasującego pakietu |
| 78 / 79 | Gry ponad limit katalogu / dopuszczone DLC przed kontrolą dla konkretnej gry |
| 80 | Gry rodziny zachowane z pamięci podręcznej po niejednoznacznej synchronizacji |
| 81 / 82 | Pominięte wpisy aplikacji / niedostępne lub nieczytelne pakiety |
| 83 | Błędne lub sprzeczne wpisy cudzych licencji, zliczane przy odbiorze listy licencji |

Porównaj 72 z 73, 74 i 77. Na konsoli warto sprawdzić przypadek grupy z dodatnim 72 i zerowym 75. Liczniki pokazują etap odrzucenia wpisów bez wskazywania konkretnej gry.

## Próba na konsoli

1. Zsynchronizuj dużą rodzinę. Sprawdź podgląd własnych gier, oba języki, położenie oznaczeń i liczniki 70–83. Przerwij jedną synchronizację i ponów ją po powrocie połączenia.
2. Uruchom aplikację ponownie bez synchronizacji. Włącz własną grę przy aktywnej sesji na PC. Sprawdź grę rodziny online i offline z zapisanymi danymi startowymi. Osobno sprawdź Steam Online.
3. Zainstaluj, zaktualizuj i zweryfikuj egzemplarz rodziny z DLC. Anuluj potwierdzanie dostępu. Cofnij udostępnianie, zsynchronizuj i sprawdź zapisy. Przetestuj wylogowanie i brak startu payloadu. Sprawdź katalog prywatny po ponownym starcie oraz wygenerowany raport problemu.

Źródłem opisu protokołu jest [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs). Pomysł porównania dwóch źródeł i pierwszeństwa na poziomie gry pochodzi z projektu [Playden](https://github.com/leolobato/playden-ps5) (GPL-3.0-or-later), zwłaszcza `family_groups` i `entitled_library`. Zobacz też [synchronizację biblioteki](STEAM_LIBRARY_SYNC.md) i [czas gry](PLAYTIME.md).
