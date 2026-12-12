# MVP PS5Steam — uruchomienie i obsługa

[English version](en/MVP.md)

Wersja odbierana: **51166245cb5d**, natywna aplikacja **PPSA99587**.
Zakres: logowanie Steam Guard, własna prywatna biblioteka, okładki,
wyszukiwanie i sortowanie z DualSense, szczegóły oraz czas gry.
Mac pozostaje serwisem pomocniczym. Samodzielny moduł Steam na PS5
jest następnym etapem; pobieranie i uruchamianie gier nie należą do tego MVP.
Odbiór i pokrycie.

## Sprawdzone środowisko

PS5 13.60, Relapse, ShadowMount+ i pldmgr 0.6.3. Obecne adresy LAN:
PS5 $PS5_HOST, Mac $LOG_HOST. Interfejs uruchamia się z kafelka
**PS5Steam — test ekranu**. Bezpośredni payload ELF służy do instalowania,
aktualizacji i diagnostyki; nie zastępuje uruchomienia aplikacji z kafelka.

Na Macu: Node.js **22.23.2**, zależności z service/package-lock.json,
LLVM **18.1.8**, otwarty ps5-payload-sdk **v0.44** oraz przypięte zależności
z toolchain.lock.json i network-deps.lock.json. Do budowania potrzebne są
Homebrew, Python 3 i macOS Command Line Tools z kompilatorem C++20.

## Uruchomienie istniejącej instalacji

W katalogu projektu sprawdź stan:

```sh
cd ps5-pc-game-launcher
node --version
node service/src/main.ts status
```

Jeśli serwis jest zatrzymany, uruchom go w terminalu:

```sh
node service/src/main.ts serve --fixtures
```

Pozostaw ten terminal działający podczas używania MVP. Nie uruchamiaj drugiej
kopii. Flaga fixtures udostępnia osobne trasy diagnostyczne; Biblioteka używa
chronionego API rzeczywistego konta, nie danych przykładowych.

Przy działającym środowisku homebrew otwórz kafelek PS5Steam. Start sprawdza
zachowaną sesję. Wybierz **Biblioteka**. Ważna sesja i zachowane parowanie
pozwalają wejść bez QR. Po uruchomieniu może wrócić poprzedni katalog z datą
UTC i dopiskiem „zapis”. **Odśwież bibliotekę** pobiera aktualny pełny zestaw.
Przy błędzie zachowywany jest ostatni poprawny zestaw.

Po zakończeniu sesji pracy zatrzymaj serwis przez **Ctrl+C** w jego terminalu.
To zamyka transport Steam i serwery HTTPS, pozostawiając parowanie oraz
chroniony zapis sesji w Pęku kluczy. Ponowny start może odtworzyć sesję.
Pełne usunięcie konta wykonuje osobna funkcja wylogowania w PS5Steam.

## Pierwsze przygotowanie lub zmiana adresu

Dla nowego środowiska, z dostępnym Node 22.23.2:

```sh
make setup
make doctor
make service-setup
```

Konfigurację LAN i certyfikaty przygotowuje scripts/service.py. Jeśli adres
Maca się zmienia, wykonaj przy zatrzymanym serwisie:

```sh
python3 scripts/service.py setup --host $LOG_HOST
```

Adresy są w config/network.json; CA w config/server-ca.pem. Klucze prywatne
pozostają w .local/service/. Zmiana adresu/CA wymaga przebudowania klienta.
PS5_HOST określa dozwolony adres konsoli po stronie serwisu. Skrypty odrzucają
inne wersje narzędzi niż przypięte; make setup nie instaluje Node.

Dla istniejącej, zamkniętej aplikacji na tej konsoli:

```sh
PS5_HOST=$PS5_HOST make update-screen
```

Polecenie dobiera adres Maca, buduje aplikację i aktualizuje przez pldmgr.
Wymaga aktywnego lokalnego loadera ELF. Weryfikuje wszystkie cztery poprzednie
pliki względem lokalnego zapisu .toolchain/deployed/PPSA99587. Przy niezgodności
odmawia nadpisania. Dla nowego katalogu aplikacji służy make install-screen;
nie stosuj pierwszej instalacji do już istniejącego PPSA99587. Zachowane
archiwum dist/known-good/51166245cb5d zawiera odebrany pakiet i źródła.

## Parowanie i logowanie

Na PS5: Start → **Połączenie** → **Paruj konsolę**. Sześciocyfrowy kod z TV
zatwierdź lokalnie na Macu:

```sh
node service/src/main.ts approve KOD_Z_TELEWIZORA
```

Potem na PS5 wybierz **Sprawdź dostęp**. Kod zatwierdzenia jest jednorazowy;
nie zapisuj go razem z danymi sesji. Kolejne uruchomienia zachowują parowanie.

Start → **Konto Steam** → **Rozpocznij logowanie**. Przy aktywnej sesji przycisk
nazywa się **Zaloguj ponownie**. Zeskanuj QR skanerem Steam Guard w oficjalnej
aplikacji Steam, sprawdź nazwę PS5Steam i zatwierdź właściwe konto. Biblioteka
otworzy się samoczynnie po potwierdzeniu sesji; nie trzeba dodatkowego X.
Prywatne „Szczegóły gier” mogą pozostać prywatne. Nie potrzeba klucza Web API.
Wygaśnięty lub anulowany QR znika; rozpocznij nową próbę w tym samym ekranie.

## Sterowanie biblioteką

Krzyżak i lewa gałka zmieniają zaznaczenie; **X** otwiera, **kółko** wraca.
Lista ma osiem wierszy. Filtr **Gry** jest domyślny; pozostałe typy aplikacji
mają osobne filtry. Licznik gier różni się od licznika wszystkich aplikacji.

Z pierwszego wiersza **góra** prowadzi do **Szukaj**. Klawiatura ekranowa
obsługuje polskie litery, kasowanie, czyszczenie, Szukaj i Anuluj.
Wyszukiwanie dotyczy całego katalogu. Kółko odrzuca roboczą zmianę zapytania.
**Wyczyść nad listą** przywraca pełen bieżący filtr.

Z zaznaczonej gry **prawo → X** przełącza Sortuj: nazwa A–Z, nazwa Z–A,
czas rosnąco, czas malejąco. Zaznaczona pozostaje ta sama gra, nawet jeśli
zmieni stronę. Brakujące czasy są zawsze na końcu, a 0 min oznacza znane zero.

X na wierszu otwiera szczegóły: pełną nazwę, okładkę lub „Brak okładki”,
AppID, typ, źródło własnych uprawnień, czas łącznie i datę synchronizacji UTC.
X lub kółko wraca do tej samej gry, strony, zapytania i kolejności.
Czas na liście i w szczegółach pochodzi z tego samego pola Steam.
„Brak danych” nie oznacza zera. Odłączenie pada zachowuje stan;
po powrocie wybierz ten sam profil, puść przyciski i wyśrodkuj gałkę.

Start → **Zakończ**, wybierz Zakończ w potwierdzeniu. Domyślne Zostań
anuluje wyjście. Zwykłe zakończenie aplikacji zachowuje konto i parowanie.

## Wylogowanie i problemy

**Konto Steam → Wyloguj i rozłącz PS5** wymaga potwierdzenia. Usuwa sesję
PS5Steam, powiązanie i prywatny cache aplikacji. Nie wylogowuje oficjalnego
Steam na pozostałych urządzeniach. Ponowne korzystanie wymaga parowania i QR.
Przy niedostępnym Macu zapisuje się zamiar wylogowania; dane są ukryte,
a po powrocie serwisu operacja może zostać dokończona.

Błąd Maca: uruchom serwis i wybierz Ponów pobieranie. Błąd Steam może mieć
odliczanie i najwyżej trzy automatyczne ponowienia. Wygasła sesja wymaga QR.
Uszkodzona odpowiedź lub niepełne strony nie zastępują poprawnego katalogu.
Brak okładki nie blokuje nazw ani sterowania. Nie wyłączaj weryfikacji TLS.

Diagnostyka: `PS5_HOST=$PS5_HOST make capture-screen` uruchamia ograniczony
odbiornik UDP; aplikację otwierasz z kafelka w czasie jego działania.
Manifest to dist/native-build-info.json. Logi zawierają stany i agregaty,
bez QR, tokenów, SteamID, nazw oraz wpisywanego zapytania. Nie są potrzebne
zdjęcia prywatnej biblioteki. Szczegóły: [błędy](ERROR_RECOVERY.md),
[cache](METADATA_CACHE.md), [wylogowanie](STEAM_LOGOUT.md).
