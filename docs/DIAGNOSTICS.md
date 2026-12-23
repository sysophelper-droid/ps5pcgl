# Diagnostyka aplikacji PS5 PC Game Launcher (dawniej PS5Steam)

[English version](en/DIAGNOSTICS.md)

## Zakres

Logger rejestruje wejście do aplikacji, wynik wyświetlenia powiadomienia i kontrolowane
zakończenie. Ma poziomy INFO, WARN i ERROR. Nie przechwytuje awarii loadera ani kernela;
etapy wysyłania zapisuje osobno program na Macu. Brak końcowego wpisu może oznaczać
przerwanie aplikacji albo utratę datagramu, więc nie jest samodzielnym dowodem crasha.

Kod aplikacji loguje tylko zdarzenia z zamkniętej listy oraz liczby. Nie ma interfejsu
przyjmującego dowolny tekst żądania, hasło, token, cookies czy dane konta Steam.
Nie zbieramy numeru seryjnego konsoli. Nie zapisujemy logów na PS5.

Zdarzenie `navigation.focus` (od zadania 20) ma `result` = numer widoku
0–10 oraz `error` = indeks zaznaczenia 0–11. W tym zdarzeniu pole `error`
nie oznacza błędu wykonania; poziom pozostaje INFO. Zdarzenie nie zawiera
nazw ani identyfikatorów gier. [Mapa ekranów](APP_NAVIGATION.md).

## Automatyczny test na konsoli

Uruchom loader ELF, a następnie na Macu:

```sh
PS5_HOST=$PS5_HOST make diagnose
```

Odbiornik zostaje uruchomiony **przed** wysłaniem payloadu. Adres Maca jest dobierany
na podstawie trasy do wskazanej konsoli i wbudowywany w ELF. Zmiana adresu, portu,
trybu self-test lub źródeł zmienia build ID. Konsola wysyła logi tylko do tego adresu;
nie stosujemy broadcastu ani skanowania sieci.

Domyślne porty: loader TCP 9021, logi UDP 9022. Można je jawnie zmienić:

```sh
PS5_HOST=$PS5_HOST PS5_PORT=9021 PS5_LOG_PORT=9022 make diagnose
```

Odbiór trwa najwyżej 20 sekund po zakończeniu próby transferu i kończy się wcześniej,
jeśli dotrze pełna sekwencja od `app.start` do `app.exit`. Inny limit, maksymalnie
60 sekund, można podać wprost: `python3 scripts/ps5.py diagnose --host $PS5_HOST --timeout 30`.
Udany transfer TCP nie stanowi wyniku działania aplikacji.

## Test WARN i ERROR

```sh
PS5_HOST=$PS5_HOST PS5_DIAG_SELFTEST=1 make diagnose
```

Ten wariant emituje dodatkowe `selftest.warning` i `selftest.error`. Oba mają
`simulated: true`; nie oznaczają błędu konsoli ani nie zmieniają poprawnego kodu
wyjścia. Rzeczywisty błąd powiadomienia dostaje zdarzenie `notification.failed`,
`simulated: false` i niezerowy kod wyjścia aplikacji. Po testach wracamy do zwykłego
`make diagnose` bez zmiennej self-test.

## Ręczne wysyłanie przez pldmgr

### API pldmgr 0.6.3

Na konsoli użytkownika pldmgr udostępnia port HTTP 8084, a port TCP 9021
nie jest dostępny z Maca. Dla takiej konfiguracji:

```sh
PS5_HOST=$PS5_HOST PS5_TRANSPORT=pldmgr make diagnose
```

Skrypt sprawdza wersję menedżera, przesyła własny plik z nazwą zawierającą build ID
i uruchamia odpowiadający mu slot. Nie modyfikuje autostartu ani innych payloadów.
Przy powtórzeniu tego samego builda wykorzystuje istniejący slot. Dodane przez tę
operację pliki pozostają na liście lokalnych payloadów w pldmgr.

Pldmgr dla lokalnych importów nie udostępnił pola checksum. Logujemy wtedy sumę
lokalnego pliku i potwierdzenie uploadu, jawnie z `remote_checksum_verified: false`.
Potwierdzeniem wykonania kodu jest dopiero odebrany log zawierający oczekiwany build,
a nie samo HTTP 200. Jeśli menedżer udostępnia checksum i jest ona inna, plik nie jest uruchamiany.

W tym trybie zapisujemy dodatkowo etapy `pldmgr.upload.start`,
`pldmgr.upload.accepted`, `pldmgr.launch.requested` i `pldmgr.launch.accepted`.
Pldmgr sam łączy się z lokalnym loaderem. Jeśli zwróci HTTP 500 z powodu jego
niedostępności, raport nie zalicza tego jako błędu naszej aplikacji.

Kontrakt API sprawdzono w źródłach odpowiadających buildowi konsoli:
[pldmgr 3f881e8 — HTTP Access Contract](https://github.com/itsPLK/ps5-payload-manager/blob/3f881e8/DEVELOPMENT.md#http-access-contract).
Wymagana metoda POST i nagłówek `X-PLDMGR-Request: 1` są zgodne z tym kontraktem.

### Ręczne wskazanie pliku

Jeśli loader TCP jest wyłączony, możesz uruchomić ELF za pomocą menedżera payloadów.
Najpierw zbuduj go z aktualnym adresem Maca (poniżej adres użyty podczas przygotowania):

```sh
PS5_LOG_HOST=$LOG_HOST make
PS5_HOST=$PS5_HOST make capture
```

Podczas nasłuchu uruchom bieżący `dist/ps5pcgl-hello.elf` (przed pozycją 67: `ps5steam-hello.elf`) na PS5 przez pldmgr.
`make capture` nasłuchuje UDP 9022 i oczekuje numeru builda z bieżącego manifestu.
Nie wysyła pliku i nie włącza jailbreaka. Bez `PS5_HOST` może odbierać datagramy
z dowolnego adresu, nadal filtrując schemat i build; zalecane jest podanie konsoli.
Mac i PS5 muszą móc komunikować się w LAN; zapora Maca musi dopuszczać odbiór UDP
przez proces Pythona.

## Format i pliki

Każdy wpis aplikacji jest pojedynczym obiektem JSON. Pola:

| Pole | Znaczenie |
| --- | --- |
| `app`, `schema` | Stała nazwa (`ps5pcgamelauncher`; logi sprzed pozycji 67: `ps5steam`, walidator przyjmuje obie) i wersja protokołu |
| `build`, `sdk` | Identyfikator kodu / konfiguracji i wersja SDK |
| `run` | Identyfikator pojedynczego uruchomienia, oparty na PID i zegarze; nie jest sekretem ani identyfikatorem konta |
| `seq` | Kolejny numer zdarzenia w danym uruchomieniu, od 1 |
| `elapsed_ms` | Milisekundy od inicjalizacji loggera; -1 oznacza niedostępny zegar monotoniczny |
| `level`, `event` | Poziom i nazwa zdarzenia |
| `result`, `error` | Jawny wynik operacji i numer błędu; wynik API Sony nie jest automatycznie traktowany jako POSIX errno |
| `simulated` | Czy zdarzenie pochodzi z kontrolowanego self-testu |
| `udp_enabled` | Czy utworzono transport UDP; nie dowodzi dostarczenia pakietów |
| `stdout_failures`, `udp_failures` | Liczniki poprzednich nieudanych zapisów; nie obejmują jeszcze zapisu bieżącego zdarzenia |

Logi UDP i stdout zawierają te same bajty. UDP jest nieblokujące i przesyła datagramy
krótsze niż 768 bajtów. Brak połączenia z odbiornikiem nie wstrzymuje zakończenia
programu. To transport diagnostyczny typu best effort; nie zapewnia dostarczenia.

Na Macu każdy wpis w pliku JSONL zawiera `source: host` albo `source: ps5` i czas
odbioru w UTC. Wpis PS5 jest opakowany w `payload`. Daty w nazwach plików również
są w UTC; konsola nie musi mieć idealnie zsynchronizowanego zegara.

Zdarzenia hosta `capture.ready`, `build.ready`, `transfer.start`, `transfer.connected`,
`transfer.sent`, `transfer.failed`, `capture.summary` pozwalają odróżnić błąd
połączenia z loaderem od obserwowanego błędu naszego kodu. Odbiornik odrzuca pakiety
innego builda, innego adresu konsoli, nieznane pola, błędne typy i zbyt duże dane.
Nie zapisuje surowej treści odrzuconych pakietów. Dla danej sesji przyjmuje jeden
identyfikator `run`, wykrywa duplikaty, porządkuje sekwencję do podsumowania i wykazuje luki.

| Wynik podsumowania | Interpretacja |
| --- | --- |
| `success` | Pełna sekwencja, działające powiadomienie, exit 0 i brak rzeczywistych ERROR |
| `application_error` | Pełna sekwencja z błędem aplikacji lub bez potwierdzenia powiadomienia |
| `partial_app_logs` | Dotarła część zdarzeń; nie można potwierdzić pełnego zakończenia |
| `no_app_logs` | Brak zaakceptowanych logów aplikacji; sprawdź etapy transferu, loader i kanał UDP |

Surowe sesje znajdują się w `logs/*.jsonl`, podsumowania w `logs/*.summary.json`,
a manifest kompilacji danej próby w `logs/*.build.json`. Kopia manifestu zachowuje
sumę ELF, konfigurację i odciski źródeł również po zbudowaniu następnej wersji.
Folder jest lokalny i ignorowany przez Gita. `make clean` go nie usuwa.
`dist/build-info.json` pozostaje manifestem kompilacji, a nie bazą wyników testów.
Ponowny build nie dziedziczy automatycznie potwierdzenia wykonania wcześniejszej wersji.

## Testy lokalne

`make test` kompiluje właściwy logger C oraz `src/main.c` dla Maca. Wyłącznie
wywołanie API powiadomienia PS5 jest zastąpione stubem w teście hosta.
Sprawdzane są wyniki sukcesu i błędu, poziomy, identyfikatory uruchomień, sekwencja,
zachowanie errno, zgodność UDP ze stdout, niepełne sekwencje, filtrowanie pakietów,
przestawiona kolejność, duplikaty oraz niewypisywanie odrzuconych pól z sekretami.
Testy hosta nie zastępują odebrania prawdziwych logów z PS5.

## Rebranding (pozycja 67)

Zdarzenie `rebrand.stage` (INFO): kody etapów migracji `ps5steam` → `ps5pcgamelauncher` (3 migracja, 4 dokończenie,
10–12 runtime, 20/21 liczby profili/rejestrów, 30 USB, 90 konflikt, 91 zmiana nazwy nieudana, 92 błąd po zmianie
nazwy, 93 pominięte pliki). Bez ścieżek i nazw. Tabela: `docs/REBRAND.md`.

## Dane gier poza folderem gry

Zdarzenie `game.data` (INFO): kody 1–4 usuwania danych jednej gry („Usuń grę i dane”: 1 MiB zwolnione, 2 errno, 3 pominięte —
gra nadal zainstalowana, 4 odmowa ścieżki), 10–15 skanu „Wyczyść dane odinstalowanych gier…” (liczba kandydatów, MiB, limit,
errno, pominięte nazwy, nieczytelny rejestr lokalny), 20–23 czyszczenia (gry, MiB, nieudane, zachowane). Bez nazw, AppID
i ścieżek. Tabela: `docs/GAME_DATA_CLEANUP.md` §4.

## Gry lokalne

Zdarzenie `local.scan` (INFO): kody 1–13 skanu gier lokalnych (1 start skanu z przyczyną, 2 koniec z liczbą gier,
3 korzeń pominięty z errno, 4–11 limity i pominięte foldery jako liczby, 12 dołączenie do biblioteki nieudane, 13 skan
anulowany) oraz `runtime.stage 861` (gra lokalna przygotowana: 0 `/data`, 1 USB). Bez nazw folderów, gier i ścieżek.
Tabela: `docs/LOCAL_GAMES.md` §6.

## Dźwięki interfejsu

Zdarzenie `ui.sound` (INFO): `result` = kod 1–5 (1 port otwarty, 2 `sceAudioOutInit` nie powiodło się — tylko informacja,
3 otwarcie portu nie powiodło się, 4 `sceAudioOutOutput` nie powiodło się, 5 brak wątku), `error` = 0 albo ujemny kod SCE.
Szczegóły: [UI_SOUNDS.md](UI_SOUNDS.md) §4.

## Podświetlenie pada

Zdarzenie `ui.lightbar` (INFO, 1.4.5): `result` = kod 1–5 (1 wywołanie paska świetlnego nie powiodło się — `error` = ujemny kod SCE,
pierwszy z serii; 2 wrócił kolor systemu — `error` 1 start gry, 2 aplikacja w tle, 3 wyjście; 3 zmiana stanu tła — `error` 0/1;
4 `sceSystemServiceGetStatus` nie działa — `error` = kod SCE, raz, bez wykrywania tła; 5 przy wyjściu liczba zapisów koloru,
najwyżej 1 000 000). Nigdy kolory ani AppID. Szczegóły: [LIGHT_BAR.md](LIGHT_BAR.md) §4.

## Liczba gier Steam

Zdarzenie `catalog.breakdown` (INFO): seria wpisów po każdym udanym zbudowaniu katalogu Steam. `result` = stały kod
pola, `error` = liczba 0–20 000. Kody:
- 1–6 — typy PICS;
- 10–12 — aplikacje wyłącznie z pakietu 0;
- 20–24 — `billingtype` pakietów;
- 30–33 — licencje pominięte i zachowane z flagami;
- 40–42 — `oslist` gier;
- 50 — wynik wariantu A;
- 60–68 — klasyfikacja wariantu B: źródło (lista Steam / z pamięci / wariant A), wynik `Player.GetOwnedGames#1`, rozmiar
  listy, gry zachowane i przeniesione do „DLC i inne”, wpisy spoza katalogu, gry po klasyfikacji, gry spoza listy
  zachowane z licencji spoza pakietu 0 (68, od 2026-10-30).

Bez AppID, PackageID, SteamID i nazw. Tabela i interpretacja: `docs/research/STEAM_GAME_COUNT.md` §6–7.

## Pobieranie runtime'u i aktualizacja aplikacji

Zdarzenia `runtime.stage` (INFO) i `runtime.failed` (ERROR), kody 1000+ (2026-12-13, NIGHT_PLAN_2026-12-13.md).
Bez ścieżek, nazw plików, adresów URL i treści notatek wydania — tylko stałe kody, liczby i numery błędów.

| Kod | Zdarzenie | Znaczenie (`error`) |
| --- | --- | --- |
| 1001–1008 | `runtime.stage` | etap pobierania runtime'u (`src/runtime_fetch.c`): 1 sprawdzenie, 2 miejsce, 3 pobieranie, 4 rozpakowanie, 5 weryfikacja plików, 6 podmiana, 7 sprzątanie, 8 gotowe |
| 1010–1013 | `runtime.stage` | stan przypiętego runtime'u: 0 w porządku, 1 brak, 2 uszkodzony, 3 inna kompilacja (`error` = liczba złych plików) |
| 1001–1008 | `runtime.failed` | etap, na którym pobieranie runtime'u się nie powiodło (`error` = −kod `RELEASE_FETCH_E_*` / `RUNTIME_FETCH_E_*`) |
| 1030–1032 | `runtime.stage` | usunięte katalogi, starsze i młodsze 32 bity zwolnionych bajtów logicznych ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §13) |
| 1033 | `runtime.failed` | liczba błędów sprzątania |
| 1101–1110 | `runtime.stage` | start zadania Ustawień (`src/system_update.c`): 1100 + `UI_SYS_CMD_*` (1 start aplikacji, 2 „Sprawdź teraz”, 3 instalacja, 4 przywrócenie, 5 pobranie runtime'u, 6 naprawa, 8 ponowne uruchomienie, 9 stan runtime'u, 10 automatyczne pobieranie runtime'u; `error` = kanał 0/1) |
| 1120 / 1121 | `runtime.stage` | sprawdzenie: jest nowsza wersja (`error` = 1 wersja testowa) / aplikacja aktualna |
| 1122 / 1123 | `runtime.stage` | aktualizacja zainstalowana / przywrócona kopia |
| 1125 | `runtime.stage` | potrzebne ponowne uruchomienie (`error` = bity `UI_RESTART_*`: 1 runtime, 2 aplikacja, 4 nieudane dokończenie podmiany); gry czekają |
| 1126 | `runtime.stage` | zamknięcie aplikacji nie doczekało się wolnego sprawdzenia aktualizacji: wątek odłączony po 10 s i od tej chwili milczy (zadania zapisujące i odzyskiwanie runtime'u nigdy nie są odłączane) |
| 1127 | `runtime.stage` | 1.4.3: przyjęte „Zakończ” w trakcie zadania zapisującego (`system_update_exit`): `error` = 1 przerwane przed instalacją, −1 instalacja już trwa (zamknięcie na nią czeka) |
| 1134 | `runtime.stage` | start aplikacji: po podmianie zostały tylko resztki (`APP_UPDATE_RESUME_CLEANUP`); gry nie są blokowane |
| 1136 | `runtime.stage` | start aplikacji: wersja na dysku (param.json) inna niż uruchomiony program bez podmiany przy tym starcie (np. wgranie z komputera): pokazana w wierszu, gry nie są blokowane |
| 1135 | `runtime.stage` | start aplikacji: ten sam błąd dokończenia podmiany drugi raz z rzędu — gry już nie są blokowane (`error` = liczba startów) |
| 1108 | `runtime.stage` | ponowne uruchomienie: `error` 0 przyjęte, 1 LoadExec po zamknięciu wszystkich wątków |
| 1131–1133 | `runtime.stage` | start aplikacji: przerwana podmiana dokończona / porzucona / cofnięta z kopii (`APP_UPDATE_RESUME_*`) |
| 1130 | `runtime.failed` | start aplikacji: dziennik podmiany nie dał się dokończyć (`error` = −`APP_UPDATE_E_*`; ponowna próba przy następnym starcie) |
| 1141–1149 | `runtime.failed` | zadanie aktualizacji nieudane: 1140 + `UI_SYS_CMD_*` (`error` = −`APP_UPDATE_E_*`; 1148 = ponowne uruchomienie nieudane) |
| 1150 / 1151 | `runtime.failed` | szczegół ostatniego błędu aktualizacji: status HTTP / errno |
