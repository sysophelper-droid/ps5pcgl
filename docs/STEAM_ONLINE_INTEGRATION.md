# Steam online — instrukcja integracji

[English version](en/STEAM_ONLINE_INTEGRATION.md)

Moduł z gałęzi `codex/steam-online`, baza `c62440f`, implementacja `8304587`. Stan z 25 grudnia 2026 r. Kod znajduje się w [steam_online](../steam_online). Aplikacja i runtime z gałęzi głównej nadal działają po staremu. Nie ma podłączenia ekranów, kompilacji wydania, publikacji ani prób na konsoli. Testy na hoście opisuje §8.

## 1. Zakres i decyzje

| Wybór gracza | Zachowanie |
|---|---|
| Offline, domyślnie | Dotychczasowy `gbe_fork`. Brak przekazania sesji do gry. |
| Online | Oryginalna biblioteka Steam API gry rozmawia z klientem Valve w drugim procesie Wine. Zapisywanie osiągnięć, bilety serwerów i połączenia sieciowe obsługuje Valve. Pomocnik x64 obsługuje też gry x86. |
| Online z CEG | Osobny pomocnik x86 ładuje `steamclient.dll` i `bin/SteamService.dll`. Prosi usługę Valve o przygotowanie plików przypisanych do konta. Wymaga zgodnego Wine oraz zapisywalnego folderu gry. |
| Logowanie przy każdym uruchomieniu | Przekazanie do jednego startu. Dla gry z dodatkowym programem startowym można przekazać sesję jeszcze raz następnemu procesowi. |
| Zapamiętanie dla kafelka | Opcja po potwierdzeniu ryzyka. Token pozostaje w prefiksie tej gry. Zmiana konta, wyłączenie opcji i wylogowanie wymagają sprzątania z §5. |
| Workshop | Odczyt subskrypcji Steam, pobieranie, aktualizowanie, wyłączanie oraz usuwanie kopii na konsoli. Gracz zmienia subskrypcje w Steam. |

**Granice obsługi.** Tryb online jest eksperymentalny. Zapis osiągnięcia następuje w grze przez Steamworks. Nie ma importu osiągnięć offline ani nakładki Steam. Pomocnik x64 pokazuje powiadomienia i przekazuje zaproszenia. Pomocnik CEG realizuje logowanie i obsługę CEG, bez własnych powiadomień o osiągnięciach, ustawiania widoczności i zaproszeń. Przyjęcie zaproszenia zależy od obsługi po stronie gry. Nie zakładać zgodności z systemami antycheat. Zaczynać od prywatnych sesji bez nich.

## 2. Pochodzenie i ocena kodu

Punktem odniesienia był [Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) Leonarda Lobato. Zaletami są oddzielny rdzeń z testami, ponowne użycie klienta Valve i rozdzielenie logowania od żądań jednego startu. Słabym punktem są wywołania prywatnych interfejsów klienta według numerów metod. Wersje opisane przez autora to 1788652215 i 1792618285. Poprawna suma pobranego pliku nie dowodzi zgodności interfejsów.

- [Pomocniki](../steam_online/host) i [testy rdzenia](../steam_online/tests/steam_host_core_test.cpp) są adaptacją `tools/steam-host` oraz `tests/steam_host_core_test.cpp` z powyższej rewizji, GPL-3.0-or-later według nagłówków kodu, [licencja projektu](../LICENSE). Zachować wskazanie autora i zmian. Usunięto przełącznik testowy pomijający logowanie, trwały log pomocnika i modyfikacje funkcji sieciowych oraz katalogowych w pamięci Wine. Używamy tabel sieciowych naszego forka. Pierwsze uruchomienie CEG może trwać dłużej. Dodano polskie komunikaty, kontrolę czasu przekazania i potwierdzenie gotowości klienta x64.
- [Kod runtime’u](../steam_online/runtime) zawiera `pw_helper_channel.*`, `pw_helper_notify.*` i port łatek 1034 oraz 1059 z [prospero-win Playdena](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24), [LGPL-2.1-or-later](../steam_online/runtime/COPYING.LGPL). Pliki `pw_online.*` są własne. Przy publikacji uwzględnić te źródła i licencje w obu wersjach wykazu zależności oraz dołączyć odpowiadające źródła do dystrybucji.
- Kod launchera jest napisany w C11. Wykorzystuje istniejące CM, protobuf, VDF, transport HTTPS, czytnik PE, warstwę Steamworks i instalator ZIP. Wzorcami były `online_session.cpp`, `steam_client_install.cpp`, `steam_library.cpp`, `cm_client.cpp` oraz moduły Workshop Playdena. Opis usługi znajduje się w [dokumentacji Valve](https://partner.steamgames.com/doc/features/workshop/implementation).

## 3. Budowa i pliki

W katalogu głównym drzewa roboczego wskazać katalog narzędzi projektu i złożone źródła forka. Testy działają bez połączenia z kontem.

```sh
steam_online/build_hosts.sh
python3 steam_online/tests/run.py --toolchain "$TOOLS" --fork "$FORK"
python3 steam_online/tests/run.py --toolchain "$TOOLS" --fork "$FORK" --valve "$VDF" "$ZIP"
```

1. LLVM 18 z `llvm-dlltool`, `clang` i `lld-link` buduje `build/steam-online/steam.exe` i `build/steam-online/steam-ceg.exe`. Do aplikacji dołączyć wyłącznie oba własne programy w jednym zaufanym katalogu, np. `/app0/steam-online`. Suma każdego musi odpowiadać `host_sha` w `steam_online/client.c`. Po zmianie kodu przebudować dwa razy i sprawdzić wynik przed zmianą przypięć.
2. W pętli kompilacji `scripts/native_app.py` do źródeł aplikacji dopisać `steam_online/*.c` oraz `steam_online/host/core/shc.c`, z nagłówkami z `src` i `steam_online`. Nazwom obiektów dać wspólny prefiks, aby uniknąć kolizji. Pominąć procesy Windows, testy i źródła tytułu. Nie dodawać ich do `PRESENCE_SOURCES`.
3. Przygotować prywatny katalog `/data/ps5pcgamelauncher/steam-online` z prawami 0700 w wersji in-title. Parametr `parent` wskazuje ten katalog, `hosts` wskazuje zaufany katalog z punktu 1. Wymagane są prawdziwe katalogi, wspólny dostęp dla launchera i jego pomocnika oraz wyłączność zapisu. Nie udostępniać przez LAN, kopie profili, synchronizację w chmurze ani raporty.
4. Przed startem online, poza wątkiem UI, wywołać `so_client_install` z niepustym wskaźnikiem anulowania. Manifest `steam_client_win64` i `bins_win64` są pobierane z [CDN Valve](https://client-update.akamai.steamstatic.com/steam_client_win64). Pobieranie zakresami 4 MiB, SHA-256 przed zmianą separatorów ZIP, kontrola ścieżek, CRC, do 2048 pozycji i 512 MiB po rozpakowaniu. Instalacja usuwa raportery awarii, sprawdza pomocniki i zapisuje sumy obu bibliotek klienta oraz usługi. Przy zmianie wersji stary katalog pozostaje do podmiany. Nie dołączać paczki Valve do wydania. Nie aktualizować klienta, kiedy działa gra.
5. Fragmenty `steam_online/lang/pl.lang` oraz `steam_online/lang/en.lang` dodać do odpowiednich katalogów aplikacji. Wykonać `python3 scripts/i18n.py codegen` i `python3 scripts/i18n.py check`. Odświeżyć mapę modułów zgodnie z przyjętym położeniem plików. W modelu [menu.h](../steam_online/menu.h) klucze rozwiązuje UI. Wynik 1 z `so_menu_change` oznacza pytanie bez zmiany ustawienia. Tylko zgoda gracza ponawia tę samą operację z potwierdzeniem.

## 4. Konto, znajomi i zaproszenia

Interfejs [online.h](../steam_online/online.h) zakłada jednego zapisującego. Wszystkie operacje na `SteamNative` wykonać w wątku właściciela sesji. Między wątkami przekazywać kopię danych widocznych na ekranie. Nigdy nie przesyłać tokena, nazwy logowania ani całego obiektu sesji do UI.

1. W `src/steam_native.c`, w `steam_native_poll` po zaakceptowaniu tokena QR i ustaleniu SteamID, **przed** `logon`, wywołać `so_account_from_poll` na odpowiedzi `Authentication.PollAuthSessionStatus#1`. Potrzebne jest pole 6, czyli nazwa logowania. Pseudonim z komunikatu 768 nie jest właściwą wartością. Po udanym logowaniu zapisać powiązanie przez `so_account_store` w prywatnym katalogu obok magazynu konta. Przy odtworzeniu sesji użyć `so_account_load` z jej właścicielem. Dla starej sesji bez tego pola poprosić o ponowne logowanie QR przy pierwszym wyborze online.
2. Przed pompowaniem CM przy każdym logowaniu utworzyć `so_friends_create` dla tego SteamID. W `steam_native_notify` przekazać do `so_friends_event` komunikaty 767 i 766, również podczas zestawiania połączenia. Nie wykonywać rekurencyjnego żądania w odbiorniku. Po logowaniu i po obsłużeniu powiadomień wołać `so_friends_flush`. Wysyła widoczność 716 i grupy do 100 nowych znajomych w 815. Błąd transportu obsłużyć przez dotychczasowe ponowne łączenie. Po rozłączeniu zniszczyć stan przez `so_friends_destroy` i odtworzyć połączenie od pełnej listy.
3. `so_friends_list` zwraca pożyczoną tablicę do 4096 osób. NULL oznacza oczekiwanie na pełną listę. Widok pokazuje pseudonim, stan i grę. `so_menu_friend` wybiera znajomego do dołączenia lub do 16 osób do zaproszenia. W `SoLaunch.social` podać kopię wyboru. Przy starcie moduł ponownie sprawdza relację, grę i lobby. Wyczyścić wybór po próbie. Zaproszenia są wysyłane dopiero po wejściu do lobby.

## 5. Przygotowanie gry i zakończenie

Zmiany dotyczą wyłącznie Steam w `src/game_launch.c`. Nie zmieniać ścieżek Epic, GOG i gier lokalnych. Ustawienia `so_get_options` i `so_set_options` trzymać w oddzielnym prywatnym katalogu każdego konta. Brak pliku oznacza offline. Nie importować zgód z profilu społeczności.

1. Pod blokadą gry w `prepare_locked` ustalić wybór przed etapem 5. Przy instalacji lub zmianie buildu wykonać `so_ceg_scan` na oryginalnych plikach. Przeszukuje EXE i importowane biblioteki obok programu, do 128 programów, 2 GiB odczytu i 32 trafień. Wynik błędny oznacza brak rozstrzygnięcia. Przy trafieniu ustawić `SoMenu.ceg`, a po zgodzie na online przekazać `SoCeg` w `SoLaunch.ceg`. Zwykła architektura x86 sama nie oznacza CEG.
2. Dla online pozostać przy oryginalnym programie i licencji. Pominąć przygotowanie kopii SteamStub, instalowanie `gbe_fork`, zastępstwo Steam2 i rejestrację emulowanego klienta. Zachować przygotowanie prefiksu, foldery zapisów i krok 7b ustawiający identyfikatory Steam. Używać `runtime_spec_init` i `build_spec`. Od początku budować wariant z procesami pomocniczymi. Zarezerwować cztery spośród pięciu wierszy środowiska przed opcjonalnymi ustawieniami silnika. Nie usuwać po cichu ustawień gracza.
3. Po `build_spec`, przed `runtime_profile_install`, wywołać `so_prepare` w kontekście właściciela sesji. Wypełnić `SoLaunch` z właściwego prefiksu, katalogu klienta, nazwy folderu z appinfo, wybranego języka i gałęzi, wielkości instalacji, czasu aktualizacji, depotów z manifestami, konta, znajomych, opcji oraz możliwości runtime’u. `debug_registers` ustawiać tylko po potwierdzeniu pasującego runtime’u z §6. Zero oznacza powodzenie. Błąd przerywa start. Do UI przekazać `so_message`.
4. Moduł weryfikuje tożsamość tokena i własność aplikacji, przywraca oryginalne biblioteki, ustawia bibliotekę w prefiksie i zapisuje manifest aplikacji z `checkguid` dla CEG. Tworzy brakujące `steam_appid.txt` z oznaczeniem własności. Kolizja identyfikatorów zatrzymuje start. Przekazanie sesji jest ostatnim zapisem. Po błędzie zapisu profilu lub startu wywołać `so_cleanup` z zerem i `so_game_ids` z opcją usunięcia. Usuwane są wyłącznie niezmienione pliki ID oznaczone przez moduł.
5. W `game_launch_start` pominąć `o->presence` i dodatkowe zgłaszanie czasu gry dla online. Zakończyć poprzedni proces raportowania. Zachować dziennik i kontrolę sumy profilu. Sprawdzić współdziałanie Steam Cloud z istniejącą synchronizacją na kopii zapisów przed wydaniem.
6. Przy starcie z kafelka i świadomie włączonej opcji `keep` można użyć `so_prepare_tile` z właścicielem aktywnego konta i pustym wyborem społecznym. Aktualizacja klienta, wygaśnięcie tokena albo zmiana ustawień może wymagać pełnego startu z biblioteki. Kafelek nie niesie żadnego poświadczenia.
7. Przy powrocie, starcie po awarii i w `game_launch_finish` wywołać `so_cleanup(prefix,parent,preserve_owner)`. Tylko przy włączonym zapamiętaniu podać bieżący SteamID. W pozostałych przypadkach podać zero. Zawsze czyścić przekazania także przed zmianą konta, wyłączeniem zapamiętania, resetem prefiksu, odinstalowaniem i wylogowaniem, we wszystkich dotkniętych prefiksach. Przy wylogowaniu usunąć powiązanie przez `so_account_store(dir,NULL)` i wyzerować pamięć przez `so_account_clear`. Błąd sprzątania pozostawić do ponowienia.

**Poufność.** Plik `drive_c/ps5pcgl/online-session.txt` ma prawa 0600, katalog 0700. Przekazanie jednorazowe wygasa po 180 s. Żądania lobby wygasają po 120 s. Przy uruchomieniu przez dodatkowy program znacznik następnego procesu jest ważny 15 s. Wariant zapamiętany pozostawia jawny token w prefiksie. Uprawnienia pliku nie chronią przed kodem działającym z tymi samymi prawami ani przed uprzywilejowanym dostępem do konsoli. Nie zapisywać nazw, identyfikatorów, zawartości odpowiedzi ani pełnych ścieżek w diagnostyce.

## 6. Runtime i Wine

1. W osobnym wydaniu forka dodać [łatkę Wine](../steam_online/runtime/1307-ntdll-ps5-emulate-debug-registers.patch) po 1306. Gdy numer jest zajęty, zmienić numer i opis pochodzenia. To łatka do źródeł Wine, nie zewnętrzna łatka serii forka. Port zachowuje odczyty z 1108, układ pól SUD i naprawę FS, obsługuje do czterech stron jednej instrukcji. Sprawdzić obie kolejności nakładania i przebudować cały moduł ntdll zgodnie z [procedurą forka](FORK_TREE.md) i [budową runtime’u](RUNTIME_BUILD.md). Samo `child_processes` nie potwierdza emulacji Dr0–Dr7.
2. Do tytułu dodać trzy pliki C z `steam_online/runtime` oraz ich nagłówki. W `native/wine64_main.c` rozpoznać tylko własną ścieżkę gotowości. Dla tej gry wywołać `pw_online_begin` z prefiksem przed `pw_helper_start`. Zachować zwrócony status i dopuścić grę wyłącznie po `pw_online_ready` równym 1. Błąd startu procesu, brak serwera, timeout lub niepoprawne potwierdzenie kończą start kontrolowaną ścieżką błędu. Dotychczasowy `children_helper_start` ignoruje wynik. To konieczna zmiana przy integracji.
3. W wątku tytułu wywoływać `pw_online_poll` z czasem monotonicznym w ms, stanem jednocześnie wciśniętych L3 i R3 i funkcją `title_notify`. Moduł odpytuje pliki najwyżej co 200 ms, ogranicza komunikaty do czterech na 10 s i wymaga nowego wciśnięcia po pytaniu. Zamknąć przez `pw_online_end` także przy błędzie. Nie używać tej ścieżki dla innych pomocników.

```ini
[debug]
env = PW_CHILDREN=1
env = PW_HELPER=Z:/data/ps5pcgamelauncher/steam-online/client/steam.exe
env = PW_HELPER_READY=60:ps5pcgl/steam-host.ready
env = PW_REAL_NETTABLES=1
```

Dla CEG programem jest `steam-ceg.exe`, limit wynosi 120 s. Nie dodawać `PW_SMALL_SECTIONS=1`. Nie umieszczać tokena w profilu ani w argumentach.

## 7. Workshop

Interfejs [workshop.h](../steam_online/workshop.h). Wykonywać między sesjami, pod blokadą gry i w ramach jednego zadania. Nie uruchamiać równolegle z instalatorem, eksportem lub drugim rozpakowywaniem ZIP. Zlecenie zawiera prefiks, AppID, właściciela i wskaźnik anulowania.

1. `so_subscriptions` odczytuje z appinfo numer depotu i pyta `PublishedFile.GetUserFiles#1` o `mysubscriptions`. Limit to 10 stron po 100 pozycji. Pokazać ostrzeżenie przy `complete == 0`. Zawsze zwolnić wynik przez `so_subscriptions_free`.
2. Połączyć listę z `so_workshop_list` oraz `so_workshop_enabled` według ID. `so_workshop_enable` z zerem zapamiętuje wyłączenie i usuwa kopię. Włączenie zezwala na pobranie przy synchronizacji. `so_workshop_remove` usuwa samą lokalną kopię. Późniejsza synchronizacja może ją odtworzyć.
3. `so_workshop_sync` pobiera nową zawartość do osobnego katalogu, weryfikuje pliki i zachowuje poprzednią kopię do udanej podmiany. Obsługuje SteamPipe i starsze pliki HTTPS z domeny `steamusercontent.com` z SHA-1 w URL. Odrzuca linki i nazwy zastrzeżone. Limit pozycji wynosi 32 GiB, starszego pliku 2 GiB minus 1 bajt. Pokazać liczniki z `SoReport`. Pozycje znikające z listy można usunąć automatycznie tylko po kompletnym przebiegu bez błędów. Ręczne foldery i kopie innych kont pozostają nietknięte.
4. Po zmianach, także po częściowym sukcesie, wywołać `so_workshop_export`. NULL jako drugi argument aktualizuje tylko `appworkshop_<appid>.acf` pod `drive_c/Program Files (x86)/Steam/steamapps/workshop`. Dla offline po przygotowaniu warstwy podać kolejno każdy zaufany katalog `steam_settings`. Generowany `mods.json` uwzględnia ręczne mody. Zmiana ręczna chroni plik przed nadpisaniem. Ponowny eksport naprawia niepełną aktualizację widoków. Treść modów wymaga zaufania gracza.

## 8. Weryfikacja i wycofanie

- **Sprawdzone lokalnie.** LLVM 18 zbudował oba programy Windows. SDK v0.44 skompilował obiekty PS5. ASan i UBSan przeszły dla testów rdzenia i modułu z rzeczywistymi parserami profilu, pomocnika, PE, manifestu oraz fragmentów. Testy obejmują zmianę właściciela, odmowę licencji, tryb kafelka, zaproszenia, L3 + R3, wygasanie, anulowanie, uszkodzenia plików, oba sposoby dostarczania Workshop, niepełną listę, odzyskanie kopii oraz ręczne mody. Licznik pamięci zarządzanej wrócił do zera.
- **Paczka Valve.** Pobrano manifest i 72 768 158 bajtów wersji 1797911173. SHA-256 `ae4f05b1baf411d7f560621f664fcdf23946a7b5e984e316bf93b449bbde6f7c`. Serwer odpowiedział 206 na zakres 128 bajtów. Test instalacji odtwarzał odpowiedzi z lokalnych plików. Nie uruchamiano bibliotek Valve. CM, logowanie i serwery gry nie były testowane na żywo.
- **Wine.** Łatkę nałożono na kopię źródeł używaną przez projekt. Porównanie wyniku ze skompilowaną wersją było identyczne. Zbudowano `signal_x86_64.o`, `virtual.o`, `thread.o`. Ostrzeżenia o `fs32_sel` i formacie liczby w `thread.c` występują też w wersji bazowej. Pełny link i działanie na sprzęcie pozostają do sprawdzenia.
- **Odbiór po integracji.** Najpierw kopia zapisów, prefiksów i działającego runtime’u. Sprawdzić grę offline i powrót z online, x86 i x64, odmowę logowania, zanik sieci, aktualizację klienta, wylogowanie i zmianę konta. Na dwóch kontach sprawdzić widoczność, osiągnięcie zapisane na Steam, zaproszenie w obie strony i realną rozgrywkę P2P. Dla CEG sprawdzić pierwsze oraz ponowne uruchomienie Space Marine i Duke Nukem Forever. Dla Workshop sprawdzić obie ścieżki pobierania w grze, odpięcie subskrypcji, ręczny mod, brak miejsca i przerwę w zasilaniu. Nie oznaczać pozycji jako odebranej przed tymi próbami.
- **Wycofanie.** Zatrzymać grę i pomocnika, wykonać sprzątanie z §5 dla wszystkich prefiksów, wrócić do ustawień offline i ponownie wygenerować profile. Przywrócić razem poprzednią aplikację i zgodny runtime. Zachować zapisy i ręczne mody. W razie zmiany programu gry przez usługę CEG użyć standardowej weryfikacji plików Steam. W przypadku ujawnienia tokena unieważnić sesję na koncie.
