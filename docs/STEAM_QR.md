# Logowanie Steam przez QR — zadania 10–12

[English version](en/STEAM_QR.md)

Od zadania 21 zatwierdzenie nowego QR na ekranie Konto Steam otwiera automatycznie
Bibliotekę. Anulowanie i kółko zatrzymują oczekujące przejście.
[Bieżąca obsługa](INTEGRATED_QR.md), odbiór.

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, bieżący build `a3a3a0abcfe0`.

## Obsługa

Uruchom `make service` na Macu, a na PS5 kafelek **„Logowanie Steam”** w głównym
menu. Wybierz „Rozpocznij logowanie”. Po przygotowaniu wyzwania ekran pokazuje QR
i odliczanie jego ważności. W oficjalnej aplikacji Steam na telefonie otwórz
Steam Guard, zeskanuj kod z telewizora, sprawdź nazwę urządzenia **PS5Steam**
i zatwierdź logowanie do własnego konta.

Stan odświeża się automatycznie co około sekundę. Po zatwierdzeniu aplikacja
usuwa QR i łączy SteamUser z siecią Steam. Po zgodnym loggedOn pokazuje
„Sesja Steam aktywna.” oraz tekstowy SteamID. „Anuluj próbę” kończy aktywne
oczekiwanie, a „Rozpocznij logowanie” tworzy nowe wyzwanie. Kod wygasa najpóźniej
po 120 sekundach od rozpoczęcia próby; nie jest automatycznie odświeżany na nowy.
Kółko wraca do menu; kod jest od razu ukrywany, a serwis otrzymuje żądanie anulowania
aktywnej próby. Po odłączeniu pada kod zasłania komunikat o kontrolerze.

Konsola musi być sparowana z Maciem. Brak parowania powoduje odmowę przed
rozpoczęciem próby Steam. Hasło i kody TOTP nie są wpisywane na PS5.

## Implementacja i protokół

Przypięty steam-session **1.9.4**, `LoginSession(EAuthTokenPlatformType.SteamClient)`
z nazwą PS5Steam i machineId generowanym przez bibliotekę. Domyślny transport
tej platformy to WebSocket CM. Wstępna rzeczywista próba z Maca uzyskała wyzwanie
HTTPS s.team; format tej ścieżki potwierdzono bez zapisywania adresu wyzwania.

Chronione trasy, po istniejącej bramce parowania i przez sprawdzony TLS:

| Trasa | Metoda | Parametry |
| --- | --- | --- |
| /v1/auth/qr | POST | request_id i attempt_id, oba 32 małe znaki hex |
| /v1/auth | GET | request_id i attempt_id |
| /v1/auth/cancel | POST | request_id i attempt_id |

Wszystkie odpowiedzi są kopertą auth/error kontraktu API 1. Początkowe POST
odpowiada connecting bez czekania na połączenie Steam. Późniejszy odczyt zwraca
waiting_for_confirmation z challenge_uri, expires_at i poll_after_ms=1000.
Klient generuje lokalny attempt_id i wiąże każde HTTP z niezależnym request_id.
Ponowienie startu dla tej samej próby jest idempotentne. Niewłaściwy attempt_id
lub inny właściciel daje STALE_ATTEMPT; brak parowania daje PAIRING_REQUIRED.

W prototypie działa jedna próba/konto. Próba należy do skrótu klucza sparowanego
urządzenia. Inne urządzenie nie odczyta jej QR ani nie zastąpi aktywnego logowania.
Najwyżej trzy nowe próby na minutę; limity HTTP i parowania z zadania 09 nadal
obowiązują. Stary, anulowany lub wygasły callback nie może uwierzytelnić nowszej
próby. Cofnięcie parowania anuluje próbę właściciela, a revoke-all zamyka moduł.

Biblioteka zgłasza remoteInteraction po rozpoznaniu QR na telefonie i authenticated
po zatwierdzeniu. Po późniejszym loggedOn publiczne DTO zawiera tekstowy SteamID i stan,
bez materiału uwierzytelniającego. W zadaniu 12 refresh token jest przekazywany
wyłącznie w pamięci do SteamUser; stan authenticated wymaga loggedOn z tym samym
indywidualnym SteamID. Od zadania 16 token trafia po potwierdzeniu konta do
[Pęku kluczy](STEAM_SESSION_STORAGE.md); restart serwisu może odtworzyć sesję bez QR.
Bibliotekę i czas odebrano w zadaniach 13–15. [Sesja klienta](STEAM_CLIENT.md). Pełny cykl życia został odebrany w zadaniu 11;
[opis zachowania](STEAM_QR_LIFECYCLE.md) i dowody.

## Generowanie QR i poufność

Nayuki QR-Code-generator, wersja źródeł przypięta do rewizji zapisanej w
third_party/qrcodegen/UPSTREAM.json (SHA-256 obu plików sprawdzany przed buildem).
Generator **C działa na PS5**, bez sieci, plików obrazu ani zewnętrznej usługi QR.
Przyjmuje wyłącznie aktualny format `https://s.team/q/1/<niezerowe cyfry>`
z identyfikatorem długości do 20 cyfr. Inne domeny, query, fragmenty, HTTP,
userinfo i dodatkowe ścieżki są odrzucane także na kliencie.

Kod ma korekcję co najmniej M, maksymalną wersję 10 (57×57 modułów), margines
czterech modułów i całkowitą skalę pikseli w panelu 600×600. QR jest generowany
przez pracownika sieci, a renderer rysuje ograniczoną macierz. Kierunki i powrót
pozostają obsługiwane. Wygasły, anulowany i zatwierdzony kod nie jest rysowany.
Natywny adapter zastępuje niedostępne FreeBSD __assert wewnętrznym trapem;
nie wyłącza asercji i nie zmienia przypiętych plików upstream.

Nie zapisujemy challenge_uri, macierzy aktywnego QR, tokenów, kodów Steam Guard,
SteamID ani surowych odpowiedzi Steam w logach. Domyślny listener debug biblioteki
steam-session jest usuwany, ponieważ mógłby ujawniać odpowiedzi uwierzytelniania
przy DEBUG=*. Pozostają wyłącznie ustalone zdarzenia i liczby: steam.qr_started,
steam.qr_ready, steam.qr_scanned, steam.qr_authenticated, steam.qr_state oraz
natywne auth.state i auth.qr_ready (rozmiar macierzy). Podgląd na Macu używa jawnie
syntetycznego wyzwania i nie przedstawia aktywnego logowania.

## Sprawdzenie

```sh
make test
make service-check
make preview
PS5_LOG_HOST=$LOG_HOST make native
```

Raport odbioru, [parowanie](PAIRING.md),
[kontrakt](CONTRACT.md).

Źródła: [steam-session](https://github.com/DoctorMcKay/node-steam-session),
[generator Nayuki](https://github.com/nayuki/QR-Code-generator).
