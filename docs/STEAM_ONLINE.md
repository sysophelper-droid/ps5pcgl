# Steam Online w PS5 PC Game Launcher 1.5.0

[English version](en/STEAM_ONLINE.md)

**Funkcja eksperymentalna.** Każda gra zaczyna w trybie offline. Włączenie gry online daje grze i jej modyfikacjom dostęp do Twojej sesji Steam. Używaj tylko zaufanych plików. Systemy ochrony przed oszustwami mogą blokować grę lub konto. Pierwszą próbę przeprowadź w prywatnej sesji bez takiej ochrony. Zrób kopię samych zapisów gry.

## Pierwszy start

1. Zaloguj się do Steam i zainstaluj grę. W szczegółach wybierz **Steam Online (eksperymentalne)**. Opcja wymaga zgodnego runtime’u z obsługą procesów potomnych i pomocnika Steam, przewidzianego w [wersji .45](RUNTIME_45.md).
2. Zmień **Funkcje Steam** i przeczytaj pytanie o ryzyko. Domyślna odpowiedź odmawia zgody. Jeśli launcher prosi o ponowne logowanie, wyloguj się i użyj kodu QR. Starsza sesja może nie zawierać nazwy logowania.
3. Launcher przywróci oryginalne pliki i sprawdzi, czy gra wymaga CEG. Możesz anulować sprawdzanie. Przy pierwszym starcie online pobiera najnowszy pakiet klienta Windows wskazany przez Valve i sprawdza jego zawartość oraz zgodność. Gra ruszy dopiero po potwierdzeniu gotowości klienta. Gra i środowisko Windows muszą pozwalać na zapis.
4. Aby wrócić do emulacji, wybierz **Emulacja offline**. Zapisy pozostają w tym samym środowisku gry. Osiągnięcia zdobyte offline nie przechodzą do Steam. W razie konfliktu Steam Cloud sprawdź daty i rozmiary obu kopii przed wyborem.

Jeśli sprawdzanie objęło tylko część plików, launcher zachowuje każde potwierdzone wykrycie CEG. Gdy niczego nie wykryje, wyświetli wskazówkę i uruchomi zwykły tryb online. Niepełny wynik nie wyklucza CEG. Błąd odczytu lub anulowanie przerywa start.

CEG zajmuje wszystkie pięć wpisów środowiska. Własne wpisy z profilu są pomijane tylko przy takim uruchomieniu.

## Aktualizacje klienta Valve

W **Ustawieniach → Aplikacja** zobaczysz zainstalowaną wersję. Opcja **Sprawdź aktualizacje klienta Valve przy starcie** jest domyślnie włączona. Działa w tle tylko po instalacji klienta. Pomija start z kafelka i powrót z gry. Błąd połączenia w tle nie wywołuje komunikatu. Po wyłączeniu opcji zainstalowana wersja pozostaje bez zmian. **Sprawdź teraz klienta Valve** działa niezależnie i uwzględnia pominięte wersje.

Okno pokazuje obie wersje i rozmiar pobierania. **Zainstaluj** rozpoczyna pobieranie aktualizacji. Możesz je anulować do chwili przełączenia wersji. **Później** zamyka okno. **Pomiń tę wersję** wyłącza automatyczne przypomnienia o tym wydaniu. Start gry używa zainstalowanego klienta bez aktualizacji. Jeśli Steam odrzuca logowanie, sprawdź aktualizacje na ekranie wyniku sesji. Jedną z przyczyn może być zbyt stara wersja klienta.

Okno ostrzega, gdy danej wersji jeszcze nie sprawdzono z aplikacją. Zostaw miejsce na archiwum i obie wersje klienta. Kopia zapasowa zajmuje zwykle około 150 MB. Launcher zachowuje ją do potwierdzenia działania wszystkich wcześniej obsługiwanych trybów lub do trzeciego udanego startu, zależnie od tego, co nastąpi wcześniej.

Jeśli klient się nie załaduje lub nie przejdzie kontroli zgodności, launcher przywróci poprzednią wersję. Przywracanie uruchamia się też po dwóch przerwanych startach albo trzech kolejnych nieudanych próbach otwarcia sesji w jednym trybie przed logowaniem. Błędy połączenia i logowania się nie liczą. Przy starcie aplikacja nie zaproponuje ponownie wersji, która nie ruszyła, dopóki nie zmieni się aplikacja lub jej pomocniki. Ręczne sprawdzanie pozwala ponowić próbę i przypomina o nieudanym starcie. Po przywróceniu wersji uruchom raz z biblioteki każdą grę z zapamiętanym logowaniem z kafelka PS5.

Jeśli nie ma poprzedniej wersji lub klient obsługuje tylko jeden z trybów (zwykły online albo CEG), możesz wybrać sprawdzoną wersję **1792618285**, o ile Valve nadal ją udostępnia. Po aktualizacji aplikacji lub pomocnika launcher ponownie sprawdzi brakujący tryb przy najbliższym starcie online.

Jeśli plików brakuje lub są uszkodzone, wybierz **Napraw** w oknie albo **Ustawienia → Aplikacja → Sprawdź teraz klienta Valve**. Launcher odświeża własne pomocniki lokalnie. Podczas naprawy pobierze czystą kopię zainstalowanego klienta. Jeśli Valve wycofało pakiet, launcher sprawdzi najnowszą wersję i ponownie zapyta przed jej pobraniem. Możesz anulować naprawę do chwili przełączenia wersji.

## Logowanie z kafelka PS5

Domyślnie launcher przekazuje sesję tylko do jednego startu. Jeśli gra otwiera dodatkowy program, możesz zezwolić na przekazanie sesji następnemu procesowi.

**Zapamiętaj dla kafelka PS5** pozostawia jawny token w folderze środowiska tej gry. Może go odczytać gra, mod lub osoba mająca dostęp do plików konsoli. Nie kopiuj całego prefiksu i nie udostępniaj go innym. Sam kafelek nie zawiera tokena. Po zmianie opcji, aktualizacji klienta lub wygaśnięciu sesji uruchom grę ponownie z biblioteki.

Wyłącz zapamiętywanie przed przekazaniem konsoli. Wylogowanie i zmiana konta usuwają zapamiętane sesje i wyłączają zapamiętywanie dla wszystkich kont. Usunięcie gry, wyczyszczenie jej danych lub reset środowiska Windows wyłącza tę opcję dla tej gry na wszystkich kontach. Jeśli widzisz ostrzeżenie o nieudanym usunięciu, sprawdź wolne miejsce i dostęp do plików, a następnie uruchom aplikację ponownie. Do czasu udanego sprzątania gra online jest zablokowana.

Wylogowanie z aplikacji usuwa lokalne dane logowania. Nie unieważnia tokena w Steam. Jeśli ktoś mógł go skopiować, otwórz w Steam **Szczegóły konta → Zarządzaj Steam Guard → Autoryzowane urządzenia** i wybierz **Wyloguj się zewsząd**. Na swoich urządzeniach zaloguj się ponownie. Zobacz [zalecenia Steam dotyczące bezpieczeństwa konta](https://help.steampowered.com/pl/faqs/view/6639-EB3C-EC79-FF60) ([wersja angielska](https://help.steampowered.com/en/faqs/view/6639-EB3C-EC79-FF60)).

## Znajomi i zaproszenia

Wybierz widoczność przed otwarciem listy znajomych. Tryb niewidoczny nadal korzysta z sieci. Odśwież listę po zalogowaniu. Wybierz znajomego i dołączenie do jego lobby w tej samej grze albo zaznacz do 16 osób do zaproszenia. Powtórzenie usuwa wybór. Wróć do szczegółów i uruchom grę. Zaproszenia są wysyłane dopiero po wejściu do lobby.

Przy ustawieniu **Zapytaj** naciśnij razem L3 i R3 po pojawieniu się pytania. Działanie zależy od gry. Nie ma nakładki Steam. Gra wymagająca CEG korzysta z oddzielnego pomocnika i wymaga obsługi rejestrów debugowania. Pomocnik CEG nie obsługuje zaproszeń, zmiany widoczności ani własnych powiadomień o osiągnięciach.

## Warsztat Steam

Subskrypcje zmieniaj w Steam. Po utworzeniu środowiska gry otwórz listę Warsztatu i wybierz synchronizację. Poczekaj na podsumowanie albo anuluj. Przy niepełnej liście odśwież ją przed usuwaniem plików.

- Wyłączenie usuwa lokalną kopię i pomija element przy kolejnych synchronizacjach. Po włączeniu zsynchronizuj ponownie.
- Usunięcie samej kopii pozwala na jej pobranie przy następnej synchronizacji. Obie operacje zachowują subskrypcję.
- Jeśli ręcznie zmieniono plik konfiguracji modów, zachowaj jego kopię i sprawdź różnice. Launcher chroni ręczne zmiany. Synchronizację wykonuj między sesjami, po zakończeniu instalacji.
