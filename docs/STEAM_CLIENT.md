# Sesja SteamUser — zadanie 12

[English version](en/STEAM_CLIENT.md)

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, build `a3a3a0abcfe0`.

## Obsługa

Uruchom `make service` na Macu. Na sparowanej PS5 wybierz „Logowanie Steam” →
„Rozpocznij logowanie”, zeskanuj QR w oficjalnym Steam Guard i zatwierdź własne
konto dla PS5Steam. Po zatwierdzeniu QR znika, a ekran pokazuje „Łączenie ze Steam...”.
Dopiero po połączeniu z siecią Steam pojawia się „Sesja Steam aktywna.”,
„Połączono z siecią Steam.” oraz tekstowy SteamID konta.

„Sprawdź stan” odczytuje chronione GET /v1/session. Po zakończeniu i ponownym
uruchomieniu aplikacji PS5 można w ten sposób zobaczyć tę samą sesję bez nowego QR,
również po restarcie serwisu dzięki magazynowi Keychain z [zadania 16](STEAM_SESSION_STORAGE.md).
Brak ważnego zapisu wymaga QR; ograniczony reconnect/backoff opisuje [zadanie 17](STEAM_RECONNECT.md).

## Warunek uwierzytelnienia

1. LoginSession o przeznaczeniu SteamClient otrzymuje refresh token po zatwierdzeniu QR.
2. Adapter sprawdza format, issuer=steam, aud zawierający client oraz derive,
   przyszłe exp i sub zgodne ze SteamID QR. Dozwolone jest indywidualne konto
   w publicznym uniwersum; logowanie anonimowe jest wykluczone.
3. SteamUser.logOn dostaje refreshToken i oczekiwany SteamID, nazwę PS5Steam
   oraz losowy, niezerowy logonID, aby odróżnić połączenie od innych klientów.
4. Dopiero loggedOn z prawidłowym indywidualnym SteamID, identycznym z oczekiwanym,
   zmienia publiczny stan na authenticated. Odpowiedź API zawiera wyłącznie
   pola kontraktu, w tym tekstowy SteamID. Sprawdzenia JWT przed wysłaniem są
   kontrolą formatu/przeznaczenia; token uwierzytelnia dopiero serwer CM Steam.

Po zatwierdzeniu kończymy transport QR. Jego spóźnione zdarzenia nie wpływają
na etap CM. Anulowanie, nowa próba, cofnięcie parowania i termin z zadania 11
zamykają także powiązany transport SteamUser. Spóźniony loggedOn nie może
uwierzytelnić nowszej lub zakończonej próby. Od zadania 17 limit QR 120 sekund
obowiązuje do zatwierdzenia; po nim każdy transport CM ma limit 30 sekund,
a cały ograniczony cykl ponawiania najwyżej 240 sekund.

Przejściowy błąd CM daje reconnecting i ograniczone ponawianie; wyczerpanie
limitu daje failed. Odrzucenie tokena lub Steam Guard żądany ponownie przez
SteamUser daje session_invalid, bez SteamID, z usunięciem zapisu. Nie otwieramy
formularza hasła/TOTP. Szczegóły opisuje [zadanie 17](STEAM_RECONNECT.md).

## Pamięć, prywatność i zakres

Przypięty steam-user 5.3.0: dataDirectory=null, autoRelogin=false,
renewRefreshTokens=true (od zadania 16), saveAppTickets=false, enablePicsCache=true (od zadania 13),
changelistUpdateInterval=0. Nie powstaje domyślny katalog node-steamuser ani
plik uwierzytelnienia. Automatyczne webLogOn jest wyłączone — ten etap potrzebuje
sesji CM. Nie zgłaszamy uruchomionej gry i nie zmieniamy statusu użytkownika.

Tokeny pozostają tylko wewnątrz obiektów sesji w pamięci Maca. Nie trafiają do
PS5, logów ani archiwum źródeł. Dla przypiętej wersji adapter usuwa listenery
debug i debug-handler również z LoginSession tworzonej wewnątrz SteamUser;
nie modyfikuje plików node_modules. Zdarzenia serwisu zawierają wyłącznie stałe
nazwy i liczby, m.in. steam.client_connecting, steam.client_ready
(identity_match=1, individual=1), steam.client_identity_rejected i steam.client_state.
SteamID widać na ekranie i w chronionym DTO, ale nie jest logowany.

Właścicielem sesji jest sparowane urządzenie, które rozpoczęło QR. Inne sparowane
urządzenie widzi signed_out; brak parowania daje odmowę przed odczytem sesji.
Cofnięcie parowania zamyka również połączenie CM tego właściciela.

Własne licencje i AppID odebrano w zadaniu 13; cache PICS jest wyłącznie w pamięci.
[Zakres odczytu](STEAM_LICENSES.md). Metadane i typy odebrano w [zadaniu 14](STEAM_CATALOG.md). Czas gry odebrano w [zadaniu 15](STEAM_PLAYTIME.md). Trwałe zapamiętywanie i obsługę rotacji dodano w [zadaniu 16](STEAM_SESSION_STORAGE.md).
Odzyskiwanie połączenia odebrano w [zadaniu 17](STEAM_RECONNECT.md); pełne wylogowanie i usunięcie powiązania odebrano w [zadaniu 18](STEAM_LOGOUT.md).

Raport odbioru, [cykl życia QR](STEAM_QR_LIFECYCLE.md).
Źródła: [steam-user — logOn i loggedOn](https://github.com/DoctorMcKay/node-steam-user#logondetails),
[steam-session — SteamClient](https://github.com/DoctorMcKay/node-steam-session#eauthtokenplatformtype).
