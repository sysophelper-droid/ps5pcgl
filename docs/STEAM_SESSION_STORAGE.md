# Sesja Steam na Macu — zadanie 16

[English version](en/STEAM_SESSION_STORAGE.md)

Token SteamClient pozwala zalogować się do Steam; traktujemy go jak hasło.
Serwis zapisuje go wyłącznie jako wartość wpisu Generic Password w lokalnym
Pęku kluczy macOS. Brak pliku z tokenem, zmiennych środowiskowych z tokenem,
argumentów poleceń z tokenem i domyślnego cache steam-user.

## Uruchomienie i dostęp

`node service/src/main.ts serve --fixtures` kompiluje pomocnik Swift/Security
przy pierwszym uruchomieniu lub zmianie jego źródła. Wymaga narzędzi Apple
Command Line Tools. Binarium i niesekretny manifest są w
`.toolchain/session-vault/` (0700), poza źródłami i archiwum danych użytkownika.
Nie instalujemy dodatkowych zależności Node.

Pomocnik nie pokazuje okien Pęku kluczy. Zablokowany magazyn, odmowa dostępu
lub błąd kompilacji daje stan `unavailable`; istniejąca sesja w pamięci może
działać, ale nie deklarujemy jej trwałego zapisu. Brak zastępczego zapisu
jawnym tekstem. `node service/src/main.ts status` pokazuje `session_store`:
`empty`, `saving`, `saved`, `clearing` albo `unavailable`.
Zmiana tożsamości podpisanego pomocnika może wymagać ponownego nadania dostępu
w systemowym Pęku kluczy. Serwis sam nie zmienia ustawień ochrony ani ACL.

Wpis ma stałą nazwę usługi `org.ps5steam.session.v1`; nazwa konta to SHA-256
rzeczywistej ścieżki projektu i lokalnego CA. Nazwa konta nie zawiera SteamID.
Wartość zawiera wersję 1, skrót klucza sparowanej konsoli, SteamID i token.
Token i SteamID wewnątrz wartości chroni systemowy Pęk kluczy. Wpis nie jest
synchronizowany przez iCloud. Obowiązują uprawnienia i ACL Pęku kluczy;
procesy działające z uprawnieniami użytkownika/root pozostają poza gwarancją
izolacji przed pełnym przejęciem Maca.

## Cykl życia

1. QR przekazuje token wyłącznie wewnątrz procesu. Sprawdzamy format,
   odbiorcę `client`/`derive`, datę ważności i zgodność podmiotu tokena.
   To kontrola wstępna; dopiero prawdziwe `loggedOn` Steam potwierdza konto.
2. Po zgodnym `loggedOn` zapisujemy token w Pęku kluczy i odczytujemy go
   z powrotem dla potwierdzenia zapisu. Publiczne DTO nigdy nie zawiera tokena.
3. `renewRefreshTokens: true` pozwala steam-user 5.3.0 odnowić token przy
   logowaniu. Obsługujemy `refreshToken` przed i po `loggedOn`; przed nim
   kandydat pozostaje wyłącznie w pamięci. Najnowszy token zastępuje stary.
4. Zapisy/usunięcia są szeregowane, a oczekujące rotacje scalane. Numer epoki
   odrzuca spóźnione wywołania starej sesji. Cofnięcie parowania i rozpoczęcie
   nowego QR unieważnia poprzedni zapis. Zamknięcie serwisu zachowuje zapis;
   SIGTERM czeka na zakończenie trwającej operacji Keychain.
5. Po restarcie odczytujemy zapis tylko dla nadal sparowanej konsoli. Odrzucamy
   rekord uszkodzony, nieznaną wersję, token wygasły i niezgodne konto.
   Sesja przechodzi przez `connecting`; połączenie CM ma limit 30 sekund.
   Stan `authenticated` wraca dopiero po potwierdzeniu tego samego konta
   przez Steam. Pozostałe sparowane urządzenia nie dostają tej sesji.
6. Błąd uwierzytelnienia, niezgodny SteamID albo nieprawidłowy obrócony token
   usuwa zapis. Błąd sieci zachowuje poprawny zapis; [zadanie 17](STEAM_RECONNECT.md)
   dodaje ograniczony automatyczny reconnect/backoff i ręczne wznowienie. Pełne
   wylogowanie z interfejsu, odczyt kontrolny usunięcia i dokończenie po restarcie dodano w [zadaniu 18](STEAM_LOGOUT.md).

Dane katalogu i czasu gry nadal są wyłącznie w pamięci; po restarcie
pobieramy je z własnej sesji Steam. Nie odtwarzamy ich z pliku.

## Logi i granice API

Centralna lista dozwolonych zdarzeń/pól przepuszcza tylko liczniki i wybrane
parametry serwisu. Odrzuca dowolne teksty błędów, URL, identyfikatory konta,
klucze parowania, tokeny i nieznane pola. Usuwamy debug-listenery SteamUser
oraz obu LoginSession przed obsługą tokenów. Pomocnik używa wyłącznie
przechwytywanych stdin/stdout, nie shell. Jego surowy stderr i wyniki nie są
przekazywane do logów ani wyjątków. Format API 1 pozostaje bez zmian.

Testy używają wyraźnie syntetycznych tokenów bez ważnego podpisu. Testy CM
korzystają z atrap; rzeczywiste uwierzytelnienie i odtworzenie bez QR muszą
zostać osobno potwierdzone na PS5. Próba prawdziwego Pęku kluczy używa
losowego osobnego wpisu i usuwa go po teście. Błędy zablokowanego magazynu
są symulowane; nie blokujemy systemowego Pęku kluczy użytkownika.

Źródła: [Apple Keychain Services](https://developer.apple.com/documentation/security/keychain-services),
[SteamUser: renewRefreshTokens](https://github.com/DoctorMcKay/node-steam-user#renewrefreshtokens),
[SteamUser: refreshToken](https://github.com/DoctorMcKay/node-steam-user#refreshtoken).
