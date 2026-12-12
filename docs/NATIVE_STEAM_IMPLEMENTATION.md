# Natywny backend Steam — sekcja D

[English version](en/NATIVE_STEAM_IMPLEMENTATION.md)

Stan: **sekcja D, zadania 32–38 odebrane**, build **6a349431b634**. PS5
obsługuje uwierzytelnianie, prywatny katalog, czas gry, okładki i wznawianie zaszyfrowanej sesji
bez pośrednika na Macu. Użytkownik potwierdził dwie wcześniej brakujące okładki,
szybsze odświeżanie, poprawne szczegóły i własne wcześniejsze próby wylogowania/ponownego logowania. Końcowy
raport odbioru rozróżnia zapisaną telemetrię, testy automatyczne i obserwacje
użytkownika: odbiór. Historyczne próby
opisane niżej pozostają zapisane, w tym niepowodzenia i częściowe zapisy logów.

## Architektura

Zwykły interaktywny build wybiera `PS5PCGL_BACKEND_NATIVE=1`. Istniejący
adapter `NetworkClient`, indeks biblioteki, nawigacja, wyszukiwanie, sortowanie, szczegóły i
pamięć podręczna obrazów pozostają granicą UI. Praca sieciowa należy do jego wątków roboczych.
Poprzednia implementacja serwisu na Macu pozostaje dostępna w fixture'ach regresji na hoście,
kompilowanych bez tej flagi; natywny wątek roboczy się z nią nie łączy.

Natywna implementacja używa weryfikowanego publicznego TLS, transportu WebSocket CM Steam
i ograniczonych wiadomości protobuf. `steam_native.c` odpowiada za uwierzytelnianie QR,
tożsamość CM, heartbeaty, ponowne połączenia i poświadczenia. `steam_catalog.c` pobiera
własne aktywne licencje, zawartość pakietów, tokeny dostępu aplikacji i metadane aplikacji PICS,
a następnie wywołuje `Player.ClientGetLastPlayedTimes#1`. `steam_vdf.c` parsuje tekstowe app info
i binarne package info bez alokowania pełnego drzewa metadanych.

Wyniki katalogu są gromadzone etapami, dopóki wszystkie żądane ID nie zostaną rozliczone. Zduplikowane,
nieoczekiwane, brakujące lub zniekształcone odpowiedzi oraz zmienione licencje odrzucają
transakcję. Błąd metadanych zachowuje poprzednią zweryfikowaną migawkę. Czas gry
jest opcjonalny: błędy czyszczą wszystkie zgromadzone minuty i zgłaszają niedostępny czas;
jawne zero minut pozostaje czymś innym niż brak wartości. Adapter buduje
indeks poza wątkiem UI, zapisuje metadane i publikuje tylko bieżącą
generację żądania. Anulowanie częściowo odczytanego transportu zamyka go przed
ponownym połączeniem; nigdy nie jest on ponownie używany jako prawidłowy strumień WebSocket.

Żądania okładek używają wyłącznie zweryfikowanej mapy aplikacji uwierzytelnionego konta, stałego
publicznego CDN Steam i sprawdzonych ścieżek zasobów. Żaden token nie trafia do CDN. Pamięć
podręczna metadanych nie zawiera ścieżek okładek PICS: przywrócone rekordy mogą używać kanonicznego
`library_600x900.jpg`, dopóki świeża synchronizacja nie dostarczy własnych ścieżek zasobów.
Brakujący/niedostępny obraz zachowuje dotychczasowe zachowanie z obrazem zastępczym.

Limity: 20 000 aplikacji/licencji, 8 MiB na wiadomość CM / rozwinięte Multi, cztery zagnieżdżone
koperty Multi, 2 MiB na bufor tekstowy/binarny PICS, 64 produkty na partię i 64
tokeny aplikacji na żądanie. Istniejące limity 64 MiB zarządzanych buforów i okładek nadal
obowiązują; wewnętrzne alokacje Mbed TLS nie są wliczane do tego zarządzanego licznika.

## Zasady sesji

Wcześniejszy build 3b9373ce3423 trzymał poświadczenia w RAM i w efekcie
wymagał kolejnego QR po zakończeniu procesu. Użytkownik wyraźnie wybrał automatyczne
wznawianie dla następnego buildu i zaakceptował klucz programowy w tym samym prywatnym
katalogu aplikacji na PS5 co zaszyfrowany rekord. To **nie jest magazyn kluczy oparty
na sprzęcie**: uprzywilejowany payload jailbreaka może odczytać oba pliki. PIN nie jest wymagany.
Aplikacja nie czyta Pęku kluczy Maca ani nie przenosi starego klucza parowania pośrednika.

Natywny klient używa losowego klucza instalacji i AES-256-GCM, nowego
losowego nonce przy każdym zapisie, uwierzytelnionych wersjonowanych nagłówków, atomowej podmiany,
fsync i odczytu kontrolnego. Klucz i szyfrogram to osobne pliki 0600 w prywatnym
katalogu aplikacji 0700. Sekrety i tymczasowe bufory kryptograficzne są czyszczone.
Nie jest zapisywany żaden zapasowy jawny zapis poświadczeń. Błąd zapisu zachowuje aktywną
sesję w RAM i widocznie informuje, że po restarcie potrzebny będzie kolejny QR.

Po restarcie odszyfrowane oświadczenia (claims) muszą być ważne dla indywidualnego klienta Steam;
następnie Steam musi uwierzytelnić oczekiwane konto, zanim zostanie udostępniona jego tożsamość lub zapisana
biblioteka. Inna tożsamość CM albo końcowe odrzucenie uwierzytelnienia
usuwa lokalne poświadczenie. Błędy sieci je zachowują na potrzeby ograniczonego ponownego łączenia.
Trzy ograniczone ponowienia zatrzymują automatyczne ponowne łączenie. Codzienne odnawianie przyjmuje zamiennik
tylko dla tego samego właściciela i po walidacji zapisuje go atomowo.

Wylogowanie wysyła ClientLogOff, gdy to możliwe, i czyści prywatny RAM nawet bez
sieci. Trwały znacznik `steam-logout.pending` blokuje przywracanie, dopóki usuwane są pliki
tokena, klucza instalacji, metadanych i miniatur. Start dokańcza
przerwane czyszczenie, zanim cokolwiek uwierzytelni. Znacznik jest usuwany dopiero
po udanym czyszczeniu; błędy pozostają do ponowienia. Nie deklarujemy zdalnego unieważnienia
rodziny urządzeń Steam ani wylogowania innych urządzeń.

Diagnostyka operacyjna zawiera wyłącznie stałe stany, numery błędów i zagregowane
liczniki. Adresy URL QR, request ID, tokeny, SteamID i tytuły z konta nigdy
do niej nie trafiają. SteamID jest wyświetlany lokalnie w UI konta, jak dotąd.

## Odebrane dowody według zadań

| Zadanie | Dowód obecnie | Nadal wymagane |
| --- | --- | --- |
| 32 | Natywne na PS5 publiczne TLS/WebSocket/tworzenie QR przez CM, build a2d88802ba06; raport wykonalności | Ukończone |
| 33 | Rzeczywiste anonimowe natywne tworzenie QR na PS5 i hoście; testy maszyny stanów QR | Ukończone: zatwierdzenie w oficjalnym Steam Guard i oczekiwana tożsamość CM, build 0a63e0c4ad47; błąd biblioteki śledzony osobno |
| 34 | Użytkownik potwierdził odzyskanie po krótkiej przerwie sieci PS5 bez QR i pełne odświeżenie; rzeczywisty produkcyjny C na hoście: wymuszone ponowne połączenie CM i końcowe odrzucenie | Ukończone. Przerwa na PS5 sama nie pokazała nowego logowania CM; dowód z hosta jest oznaczony osobno |
| 35 | Build PS5 3b9373ce3423: 337 aplikacji / 84 pakiety i zatwierdzone metadane; użytkownik potwierdził nazwy oraz 51 gier / 337 aplikacji. Typy z C na hoście zgodne z odebranym prototypem | Ukończone; odbiór sesji śledzony osobno w 34 |
| 36 | Poprawka mapowanych buforów na PS5: 41 nowych okładek, bez błędów dekodera/alokacji; użytkownik potwierdza Dota 2/DiRT oraz szybsze odświeżanie/szczegóły | Ukończone; nie deklarujemy dokładnego końcowego czasu odświeżania |
| 37 | Wznowienie na PS5 bez QR, użytkownik potwierdza własną próbę wylogowania/ponownego logowania; automatyczne testy czyszczenia/rotacji i audyt prywatności logów | Ukończone; nie deklarujemy nowego pełnego śladu wylogowania |
| 38 | Samodzielna ścieżka odebrana bez pośrednika; regresja 326 Python/C i 81 Node | Ukończone |

Powtarzalne lokalne kontrole:

```sh
python3 -m unittest tests.test_steam_wire tests.test_steam_catalog tests.test_steam_session tests.test_native_adapter tests.test_steam_transport -v
python3 scripts/native_app.py build --log-host $LOG_HOST
```

Testowe wstrzykiwanie zaufania TLS jest kompilowane tylko z `STEAM_TRANSPORT_TEST`; produkcja
używa przypiętego pakietu Mozilli. Build sprawdza sumy źródeł miniz oraz to, że
osadzony nagłówek CA dokładnie odpowiada przypiętemu publicznemu PEM. Odniesienia protokołu
są zapisane w `steam-protocol.lock.json`.

Dowody: `logs/section-d-native-unit.txt`, `logs/section-d-transport-test.txt`,
`logs/section-d-public-endpoints.json`, `logs/section-d-native-build.txt` oraz
punkt kontrolny sekcji D. Testy syntetyczne sprawdzają rzeczywiste produkcyjne parsery i
maszyny stanów na kontrolowanej granicy; nie są dowodem zgodności z rzeczywistymi
posiadanymi grami. Gry, Wine/Proton i pobieranie są poza sekcją D.

## Pierwsze uruchomienie na rzeczywistym koncie, 2026-10-24

Build 0a63e0c4ad47 osiągnął stan uwierzytelnionego CM po zatwierdzeniu w oficjalnym Steam Guard.
Następna operacja biblioteki zakończyła się błędem protokołu i zamknęła
swój transport; ponowne połączenie następnie się nie powiodło. Wyjście było czyste. Udane
podsumowanie zapisu opisuje dostarczenie logów i wyjście, **nie** odbiór biblioteki.

Dekoder CM błędnie wymagał, aby każde ciało wiadomości było protobufem. Protokół Steam
używa niezależnego kodowania nagłówka i może dostarczać starsze binarne powiadomienia
wewnątrz nagłówka protobuf albo koperty Multi. Poprawka waliduje nagłówki,
pomija nieistotne binarne powiadomienia i zachowuje ścisłe parsowanie wymaganych
wiadomości. Test skompresowanej mieszanej koperty odtwarza ten przypadek. Flaga logowania
refresh tokenem odpowiada teraz przypiętej referencji klienta; ta flaga po stronie serwera
nie zapisuje żadnego lokalnego poświadczenia. Późniejsze uruchomienia na PS5 uwierzytelniały się i odzyskiwały
połączenie CM, ale zatrzymywały się przy parsowaniu danych pakietów. Samo pierwsze uruchomienie
nie pozwala ustalić dokładnego pakietu transportu, który zawiódł.

## Poprawka pakietów PICS i wstępna próba na hoście z rzeczywistym kontem

Buildy 4d660f184c30 i 28c87c91e5b8 nadal nie odczytywały biblioteki. Ten drugi
zgłosił ograniczony etap parsera pakietów 16/kod 5. Jego zapis otrzymał czyste
wyjście, ale pominął początkowe pakiety, więc nie jest dowodem kompletnego dostarczenia logów.

Dane pakietu PICS zaczynają się od czterobajtowego znacznika wersji little-endian przed
BinaryKV. Nasz syntetyczny fixture pakietu pomijał ten znacznik. Produkcyjny
parser odczytuje teraz wersję 1 i odrzuca nieznane/ucięte wersje.
[Callback pakietu w SteamKit](https://github.com/SteamRE/SteamKit/blob/master/SteamKit2/SteamKit2/Steam/Handlers/SteamApps/Callbacks.cs)
jawnie czyta początkowy uint32 przed parsowaniem BinaryKV. Testy różnicowe
porównują 100 wersjonowanych fixture'ów z niezależnie zainstalowanym parserem Node.
Testy wieloczęściowe obejmują też odpowiedź bez `response_pending`; zakończenie
wymaga każdego żądanego produktu, a nie samej tej flagi.

`scripts/native_account_preflight.py` kompiluje rzeczywiste produkcyjne moduły C
z AddressSanitizer/UndefinedBehaviorSanitizer i używa istniejącego poświadczenia z Pęku kluczy
Maca przez prywatny potok stdin. Czyta je przez pomocnika sejfu ze zweryfikowaną sumą,
z wyłączonym UI Pęku kluczy. Poświadczenia pozostają na Macu w RAM;
skrypt ani nie uruchamia pośrednika, ani nie zapisuje/przesyła poświadczenia na PS5.
Jego wynik zawiera wyłącznie stałe pola zagregowane.

Przed poprawką test na hoście z rzeczywistym kontem odtwarzał etap 16/kod 5.
Po niej test odczytał 337 aplikacji z 84 pakietów, z typami
51 gier / 100 DLC / 175 narzędzi / 6 dem / 3 inne / 2 nieznane, 14 dostępnymi
czasami gry i 323 brakującymi. Dwie z trzech próbnych okładek się zdekodowały; niedostępna
okładka może zachować obraz zastępczy. Rozszerzone uruchomienie zamknęło swój rzeczywisty
transport CM, połączyło się ponownie automatycznie bez QR, otrzymało identyczny drugi
katalog i potwierdziło usunięcie RAM/sesji/okładek przy wylogowaniu. Sanitizery były
czyste, a licznik zarządzanych alokacji wrócił do zera.

Osobne uruchomienie na hoście wysłało do Steam jeden zmieniony podpis dla tego samego konta.
Steam zwrócił wynik uwierzytelnienia 121; produkcyjny C sklasyfikował go jako końcowy,
wyczyścił poświadczenie/tożsamość i nie łączył się ponownie. Zapisane poświadczenie w Pęku kluczy
było tylko odczytane i nie zostało zastąpione. Zob.
`logs/section-d-host-account-rejection.json`. Wynik wygaśnięcia 27 jest dodatkowo
objęty testami natywnej maszyny stanów; to rzeczywiste odrzucenie nie jest przedstawiane
jako dowód naturalnego wygaśnięcia tokena na PS5.

Dowody: `logs/section-d-host-account-before-kv-fix.json`,
`logs/section-d-host-account-after-kv-fix.json`,
`logs/section-d-host-account-lifecycle.json` oraz
`logs/section-d-pics-format-{red,green}.txt`. Były to wyniki z hosta poprzedzające udane uruchomienie biblioteki na PS5; same nie
zamykają sprzętowych kryteriów odbioru. Ustanawiają bramkę na rzeczywistym protokole przed
następną próbą na konsoli, zamiast polegać na kolejnym buildzie sprawdzonym tylko na fixture'ach.

Następna próba na PS5 buildu 3b9373ce3423 przeszła te same etapy katalogu,
zatwierdziła 337 rekordów z 84 pakietów i zdekodowała okładki z publicznego CDN. Użytkownik
potwierdził liczbę gier w bibliotece, nazwy, czas gry i zgodne okładki. Te nowsze
wyniki sprzętowe odbierają 35; zadanie 36 zostało następnie ponownie otwarte po uwagach
dotyczących okładek i odświeżania. Restart/wylogowanie i końcowa ścieżka pozostają śledzone osobno. Zapis i zagregowane dowody:
`logs/section-d-pics-fixed/session-20261024T173705Z-aac81f41.jsonl` oraz
`logs/section-d-ps5-library-evidence.json`.

Wdrażanie na konsolę zachowuje co najwyżej dwa wpisy payloadów PS5Steam, ze
wspólnym limitem dla instalatorów, aktualizacji i sond. Kopie do odtworzenia pozostają na
Macu. Zob. [zasady wdrażania](DEPLOYMENT.md).

## Poprawki lokalnej trwałości, okładek i odświeżania, 2026-10-24

Odświeżanie w dostarczonym natywnym buildzie trwało na PS5 15,31–15,36 sekundy; same metadane
aplikacji zajmowały 12,30 sekundy w sekwencyjnych partiach po osiem. Zaktualizowany ograniczony
rozmiar partii 64 skrócił rzeczywisty pomiar produkcyjnego C na hoście z
16,30–16,51 sekundy do 4,24–4,30 sekundy, z identycznym katalogiem, typami i czasem gry.
To porównanie na hoście, a nie obiecany czas na PS5. Test granicy wieloczęściowej
z 65 produktami obejmuje zarówno pełne, jak i częściowe partie.

Natywne okładki zachowują teraz **64 zdekodowane miniatury w RAM** (bez TTL dla udanych)
i **256 miniatur przypisanych do właściciela na dysku**, z 30-dniowym limitem świeżości na dysku.
Zapisywane są tylko stałe wymiary 180×270 pikseli; ograniczenie dysku to około 47,5 MiB plus
indeks. Wersja, właściciel, AppID, wymiary i SHA-256 muszą się zgadzać przed wczytaniem.
Atomowa podmiana obrazu/indeksu sprawia, że przerwany zapis jest chybieniem, a nie
złym obrazem. Wylogowanie czyści oba pliki i pliki tymczasowe po awarii. Wątek roboczy ponownie sprawdza
autoryzację pod blokadą pamięci podręcznej na dysku, aby spóźnione pobranie nie odtworzyło
cache po wylogowaniu. Niezmieniony fixture starego pośrednika nadal używa 12 miejsc w RAM.

Pierwszy kandydat używał trzysekundowego okresu dla błędów przejściowych i pięciominutowego dla HTTP 404
w negatywnej pamięci podręcznej. Uwagi użytkownika zastąpiły te zasady: e58f71bc337e natychmiast
ponawia każdy brakujący obraz przy ponownym zaznaczeniu, w tym HTTP 404 i błędy
dekodowania. Pozostawienie zaznaczonego tego samego wiersza nie uruchamia automatycznej pętli ponowień. Żądania CDN jawnie akceptują JPEG/PNG.
Test produkcyjnego wątku roboczego wypełnia wszystkie 64 wpisy w RAM, odtwarza wątek przy
wyłączonym CDN, przywraca wszystkie 64 z dysku bez HTTP, ponawia błąd przejściowy
i sprawdza czyszczenie przy wylogowaniu pod ASan/UBSan.

Dla zgłoszonego przez użytkownika przypadku Euro Truck Simulator 2 uwierzytelniony audyt
produkcyjnego C na hoście pobrał i zdekodował publiczną okładkę posiadanej gry **18/18 razy**,
w tym przy dwóch pełnych odświeżeniach katalogu, z identycznymi bajtami obrazu i bez
błędów sanitizerów. Przerywanego błędu nie odtworzono na hoście; nie ustala to
jego pierwotnej przyczyny na PS5. Trwała pamięć podręczna sprawia, że nie trzeba polegać na
nowym pobraniu, gdy wcześniej oglądana miniatura wypadnie z mniejszej pamięci podręcznej w RAM.
Zachowane są tylko zagregowane wyniki audytu, bez tytułów, ID, URL ani skrótów treści.
Diagnostyka okładek rozróżnia błędy autoryzacji (21), alokacji (22), pobierania (23)
i dekodowania (24) za pomocą stałych kodów etapów/błędów. Etap 20 zgłasza tylko trafienie/chybienie
pamięci podręcznej na dysku; ścieżki zasobów ani identyfikatory konta nie trafiają do diagnostyki.

Dowody: `logs/section-d-host-catalog-performance-{before,after}.json`,
`logs/section-d-host-ets2-cover-audit.json`,
`logs/section-d-cover-disk-tests.txt`,
`logs/section-d-session-store-final.txt`,
`logs/section-d-native-worker-persistence-final.txt` oraz
`logs/section-d-production-persistent-adapter-render.txt`.

Końcowa bramka przed wdrożeniem: **321 testów regresji Python/C przeszło**. Jedyna
późniejsza zmiana produkcyjna dodaje stałe kody etapów diagnostyki okładek; **23 ukierunkowane
testy adaptera/diagnostyki** i osobna asercja wątku roboczego przeszły po niej.
Wcześniejsze pięć modułów rdzenia/magazynu przeszło analizę statyczną Clang bez diagnostyk;
późniejszy alokator mapowany również nie ma ostrzeżeń analizatora. Rozszerzona analiza
dekodera zgłasza dwa istniejące martwe zapisy wewnątrz przypiętej implementacji stb.
Podpisany natywny pakiet zachował przypiętą sumę shimu i zgadza się z zarchiwizowanym
manifestem źródeł/pakietu. Payload aktualizacji e0aae7179e7e zakończył wszystkie cztery zweryfikowane
pliki pakietu z kompletnymi logami i kodem 0. Pozostają dokładnie dwa własne wpisy
payloadów. Dowody: `logs/session-20261024T183305Z-fb36c203.summary.json` oraz
`dist/candidates/e4cc6033a8ad/candidate-status.json`. Potwierdzają one wdrożenie,
a nie oczekujący odbiór restartu/okładek na konsoli.

## Historyczny punkt kontrolny: zaszyfrowany restart odebrany, okładki otwarte

Użytkownik potwierdził, że konto i prywatna biblioteka wróciły bez QR po
zamknięciu e4cc6033a8ad. Drugi zapis pokazuje uwierzytelniony stan 3 bez stanu
QR, wczytane metadane 337, 11 trafień miniatur z dysku, zero nowych udanych dekodowań i
23 błędy dekodowania. Oba procesy zakończyły się kodem 0 i zwolniły zarządzane bufory do zera.
Wynik `application_error` zapisu wynika z tego, że opcjonalne błędy okładek
były emitowane z poziomem ERROR; same błędy obrazów są rzeczywiste i
pozostają otwarte. Oryginalne zapisy zachowano. Kandydat e58f71bc337e zgłasza
opcjonalne błędy za pomocą ograniczonych kodów informacyjnych i dodaje
klasyfikację dekodera bez tokenów, ścieżek i skrótów obrazów. Etap 25 = przyczyna,
26 = JPEG/PNG/nieznany, 27 = 23-bitowy identyfikator FNV stałego tekstu błędu stb.

Kandydat e58f71bc337e implementuje też żądane przez użytkownika natychmiastowe ponowienie przy
powrocie do brakującego obrazu. 30-testowa bramka ukierunkowana obejmuje restart natywnych 64 RAM/dysku,
natychmiastowe odzyskanie po błędzie transportu/404/dekodowania, brak pętli przy najechaniu,
odzyskanie po uszkodzeniu JPEG baseline/progresywnego i jawny błąd pamięci.
Niezależny dekoder produkcyjnego C na hoście akceptuje kanoniczne publiczne okładki
ETS2, DiRT Rally i Dota 2; wszystkie trzy to JPEG baseline 300×450. Nie dowodzi to
natywnego dekodowania na PS5. Zaszyfrowane wylogowanie i końcowy samodzielny odbiór pozostają otwarte.
Dowody: `logs/section-d-encrypted-restart-evidence.json`,
`logs/section-d-encrypted-log-privacy-audit.json`,
`logs/section-d-public-canonical-C-decoder.json`,
`logs/section-d-cover-reentry-final-gate.txt` oraz
`logs/session-20261024T184849Z-5411a053.summary.json`.

## Historyczne dochodzenie: błąd alokacji dekodera i kandydat z mapowaniem

Build e58f71bc337e precyzyjnie zidentyfikował błąd na konsoli: wejście JPEG,
`COVER_IMAGE_MEMORY`, stały komunikat stb `outofmem` (identyfikator 5629503), przy śledzonym
szczycie zarządzanym 13 697 323 bajty. Sterta libc/TLS/runtime procesu jest odrębna
od zarządzanego budżetu 64 MiB; dokładnej pojemności natywnej sterty nie zmierzono. (2026-10-25: budżet jest teraz wybierany
przy starcie na podstawie `sceKernelAvailableFlexibleMemorySize`, 64–512 MiB, logowany jako `ui.renderer` 20/21/22 — zob.
docs/research/CODEBASE_MAP.md, sekcja 5.)
53 zaobserwowane błędy wyjaśniają, dlaczego zdekodowane miniatury z dysku działały, a nowe
JPEG nie. Zapis wygasł przed wyjściem, więc jest częściowy i nie jest dowodem
kompletnego zamknięcia. Zob. `logs/section-d-native-image-OOM-evidence.json`.

Kandydat 6a349431b634 kieruje bufory od 64 KiB w górę do prywatnych anonimowych
mapowań `mmap` do odczytu i zapisu. Wlicza zaokrąglenie do stron 16 KiB w ten sam budżet 64 MiB,
nie używa stron wykonywalnych i usuwa mapowanie przy zwolnieniu. Małe alokacje zachowują
zachowanie libc. Błąd mapowania przechodzi na wcześniejszą ścieżkę sterty i jest zliczany;
nie może się po cichu podszyć pod udany backend mapowany. Realokacja
zachowuje stary bufor, jeśli ograniczony zamiennik się nie powiedzie. Kopiowanie rosnącego
mapowania wymaga chwilowo miejsca na oba mapowania; odrzucenie zachowuje dane.
Przypięty shim libc jest bez zmian. SDK eksportuje `mmap`/`munmap` z libkernel,
a importy natywnego pliku wykonywalnego odpowiadają temu modułowi.

Deterministyczny test integracyjny z ograniczoną stertą odtwarza klasę błędu:
przy symulowanej stercie 16 MiB i rezerwie runtime 4 MiB ścieżka sterty dekoduje
15/64 progresywnych miniatur JPEG 300×450; ścieżka mapowana dekoduje 64/64 przy zerze
błędów pamięci. Obie zwalniają wszystkie zarządzane bufory. Symulowany limit to warunek
testu, a nie pomiar sterty PS5. Testy sprawdzają też rozliczanie stron,
wyrównanie, zachowanie danych przy realloc, odrzucenie 64 MiB, jawny zapas przy mapowaniu i
czasy życia natywnego wątku roboczego/pamięci podręcznej na dysku pod ASan/UBSan. Odbiór
nowego backendu na konsoli pozostaje oczekujący. Stałe etapy diagnostyki 28/29 zliczają błędy sterty/mapowania;
30/31 zgłaszają bieżące/szczytowe KiB mapowań.

Dowody: `logs/section-d-mapped-memory-final.txt`,
`logs/section-d-mapped-native-adapter-gate.txt`,
`logs/section-d-mapped-import-audit.json`,
`logs/section-d-mapped-native-build.txt` oraz pełny log regresji
`logs/section-d-regression-mapped-final.txt`: **326 testów przeszło**.
Kandydat z mapowaniem jest wdrożony ze zgodnymi sumami archiwum; jego aktualizacja
czterech plików zakończyła się kodem 0 i kompletną diagnostyką. Pozostają dokładnie dwa własne
payloady. Odbiór mapowania/dekodowania w działaniu jest oczekujący. Potwierdzenie aktualizacji:
`logs/session-20261024T190805Z-fbd89324.summary.json`.

## Końcowy odbiór, 2026-10-24

Build 6a349431b634 jest odebrany. Jego kompletny zapis ma 699 zdarzeń, bez brakujących
numerów sekwencji, kod wyjścia 0, bez zdarzeń ERROR i zero zarządzanych bajtów po sprzątnięciu. Zapisuje
41 udanych nowych zadań okładek, 6 trafień z dysku i brak błędów dekodera, sterty czy
mapowania. Dwanaście braków okładek HTTP 404/410 to nadal prawidłowo niedostępne
obrazy; nie jest to twierdzenie, że każda aplikacja Steam ma okładkę u źródła. Szczyt
mapowań to 18 960 KiB; szczyt zarządzany to 19 501 182 bajty, a nie całkowity RSS procesu.

Użytkownik potwierdził zgodne okładki Dota 2/DiRT, pełny katalog 51/337 i czas gry,
szybsze odświeżanie i poprawne szczegóły. Dokładnych milisekund końcowego odświeżania na PS5
nie zapisano. Użytkownik potwierdził wcześniejsze własne próby wylogowania/ponownego logowania i trwałość
sesji między uruchomieniami; dodatkowy powtórzony test na konsoli nie był wymagany.
Produkcyjne testy wątku roboczego/magazynu sesji obejmują czyszczenie poświadczeń/klucza/cache, trwałe
wylogowanie, rotację i odrzucenie. Późniejszy zapis z połowy działania jest częściowy i nie jest
dowodem świeżego wylogowania/startu. Zasady klucza lokalnego pozostają jawnie
zaakceptowaną ochroną wyłącznie programową. Zob. NATIVE_STEAM_VERIFICATION.md.
