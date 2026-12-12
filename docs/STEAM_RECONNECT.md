# Odnowienie i utrata połączenia — zadanie 17

[English version](en/STEAM_RECONNECT.md)

## Zachowanie

Po przejściowym błędzie połączenia Steam serwis zamyka stary transport, usuwa
jego pamięć katalogu/czasu i przechodzi w `reconnecting`. Zachowuje poprawny
refresh token w Pęku kluczy. Dopiero nowy `loggedOn` potwierdzający to samo
indywidualne konto ponownie udostępnia prywatne API.

Na ekranie logowania PS5 stan odświeża się automatycznie. W trakcie łączenia
nie ma QR. Po odzyskaniu połączenia wraca aktywna sesja; katalog i czas gry
pobiera się ponownie. „Wstrzymaj łączenie” zatrzymuje oczekującą próbę;
„Ponów połączenie” świadomie rozpoczyna nowy ograniczony cykl. Wyjście do
menu zatrzymuje odpytywanie PS5, a serwis może dokończyć odzyskiwanie.

Odrzucenie/wygaśnięcie tokena (także InvalidSignature 121 i CachedCredentialInvalid 126), niezgodny SteamID lub żądanie kodu Steam Guard
kończy się `session_invalid`, usunięciem tokena z pamięci i Pęku kluczy oraz
komunikatem „Sesja wygasła. Zaloguj się ponownie.”. Nie ponawiamy takiego
tokena i nie prosimy o hasło. Użytkownik rozpoczyna nowy QR w Steam Guard.

## Limity

- Jeden pierwszy transport i najwyżej **trzy ponowienia** na cykl.
- Odstępy **5, 10 i 20 sekund**, losowo zmieniane o ±20%.
- Każde zestawienie CM: najwyżej 30 sekund. Cały cykl: najwyżej 240 sekund.
- Steam `LimitExceeded`, `RateLimitExceeded`, `AccountLoginDeniedThrottle`:
  co najmniej 60 sekund odstępu; ręczne ponowienie i nowy QR nie skracają tego
  czasu. Limit liczby prób i całego cyklu obowiązuje także wtedy.
- Dopiero 60 sekund stabilnej sesji zeruje zużyty limit; szybkie przełączanie
  połączono/rozłączono nie uruchamia nieskończonej serii nowych cykli.
- Po wyczerpaniu prób serwis zatrzymuje się w `failed` i czeka na świadomą
  akcję użytkownika. Odczyty statusu niczego nie restartują.
- Odpytywanie PS5: 2 s dla aktywnej sesji, wskazówka 1–30 s podczas powrotu.
  Przejściowy błąd LAN: najwyżej trzy ponowienia z odstępami 2/4/8 s;
  potem automatyczne odpytywanie ustaje. HTTP 429 respektuje `retry_after_ms`.

Sterownik SteamUser 5.3.0 ma ponawianie również przy `autoRelogin=false`.
Adapter zachowuje kolejność LogOnResponse przed zamknięciem transportu
(w tym kolejkę pakietów Multi). Przejmuje początkowe błędy CM, zamknięcie transportu i kolejne
wywołanie `_doConnection`, przekazując je jednemu ograniczonemu mechanizmowi.
Odrzucony klient jest natychmiast zamykany; jego spóźnione zdarzenia, timer
lub token nie mogą zmienić nowszej sesji. To adapter do konkretnej przypiętej
wersji; przy zmianie zależności wymaga przeglądu i ponownego odbioru.

## API 1 i poufność

GET `/v1/session` jest odczytem. POST `/v1/session/retry` jawnie rozpoczyna
nowy cykl po zatrzymaniu. POST `/v1/session/cancel` wstrzymuje ponawianie.
Wszystkie wymagają klucza sparowanej konsoli i `request_id`; nie przyjmują
sekretów Steam ani identyfikatora konta w zapytaniu. Stan drugiej konsoli
pozostaje `signed_out`. POST na żądanie innego właściciela nie zmienia sesji.

Dotychczasowy kontrakt `reconnecting` zawiera ostatni znany SteamID, bez
identyfikatora próby i QR. To informacja o wznawianej sesji, nie przyznanie
dostępu do biblioteki. Sam `authenticated` wymaga ponownego potwierdzenia CM.
Stare snapshoty i cache nie są przenoszone do nowego transportu. Logi mają
wyłącznie stałe nazwy, numery błędów, liczniki i odstępy, bez tokenów/ID/URL.
Zapis i rotacja nadal korzystają z [Pęku kluczy](STEAM_SESSION_STORAGE.md).

Wstrzymanie łączenia zachowuje ważny zapis i pozwala wznowić sesję. Pełne
wylogowanie z potwierdzeniem i usunięciem powiązania odebrano w [zadaniu 18](STEAM_LOGOUT.md).

## Powtarzalne próby

Serwis uruchomiony z `--diagnostics` udostępnia dodatkowe polecenia wyłącznie
przez lokalny socket administracyjny 0600, bez endpointu HTTP:

```
node service/src/main.ts serve --fixtures --diagnostics
node service/src/main.ts cm-drop
node service/src/main.ts cm-reject
```

`cm-drop` zamyka rzeczywisty transport CM, aby sprawdzić automatyczny powrót.
`cm-reject` zmienia podpis tokena wyłącznie w pamięci przed nowym połączeniem,
aby otrzymać autentyczną odmowę Steam. Nie zapisuje tego kandydata i nie
unieważnia innych urządzeń Steam. Po odmowie aplikacja wymaga ponownego QR.
Domyślne uruchomienie nie zezwala na te komendy. Nie zmieniamy firewalla ani
ustawień sieci Maca/PS5. To test przerwania konkretnego transportu, nie awaria
operatora. Limity, długie przerwy i błędy Steam sprawdzają osobno atrapy.

Źródło: [SteamUser — autoRelogin, error i disconnected](https://github.com/DoctorMcKay/node-steam-user#autorelogin).
Wynik sprzętowy zapisujemy w osobnym raporcie po potwierdzeniu użytkownika.
