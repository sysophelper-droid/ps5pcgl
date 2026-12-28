# Synchronizacja biblioteki Steam w oknie konta (2026-10-30)

Wersja angielska: [en/STEAM_LIBRARY_SYNC.md](en/STEAM_LIBRARY_SYNC.md).

## Zgłoszenie

Próba na PS5 2026-10-30: „Synchronizowanie/odświeżanie Steama jest dziwne i nie pokazuje statusu. Trzeba to przenieść do okna
konta Steam, tak samo jak jest z GOG i Epic — tam przynajmniej widać status w trakcie pracy.”

Do tej pory Steam synchronizował się tylko z pozycji „Odśwież bibliotekę” menu □ biblioteki (razem z Epic, GOG i grami
lokalnymi) albo sam przy starcie. W trakcie nic nie było widać: ekran „Konto Steam” znał tylko stan sesji, a etapy
`steam.stage` 10–13 trafiały wyłącznie do diagnostyki.

## Działanie

**Konto Steam** (`NAV_LOGIN`, z „Konta” albo z Ustawień), gdy konto jest zalogowane (stan 3):

- Pod przyciskami 2×2 (Zaloguj ponownie, Sprawdź stan, Biblioteka, Wyloguj z PS5) jest wiersz na całą szerokość
  **„Synchronizuj bibliotekę”** (fokus 4; ↓ z dolnego rzędu, ↑ z górnego z zawinięciem; ←/→ na nim nic nie robią).
  ✕ uruchamia synchronizację Steam (`network_mode` 14) i zostaje na ekranie. Gdy synchronizacja już trwa albo czeka
  automatyczne ponowienie — komunikat „zajęte”; offline (stan 7) wiersza nie ma.
- Wartość wiersza: „Trwa…” (wiersz wyłączony), „Ponowienie za N s”, „Ponów” po błędzie, pusta, gdy gotowe.
- Pierwszy wiersz opisu pokazuje stan synchronizacji:
  - w trakcie (spinner obok „Sesja Steam aktywna.”):
    1. „Synchronizacja 1/6: łączenie ze Steam…” (oczekiwanie na listę licencji CM),
    2. „Synchronizacja 2/6: licencje x/y” (pakiety PICS, partie po 64; pasek postępu),
    3. „Synchronizacja 3/6: dane aplikacji x/y” (aplikacje PICS, partie po 64; pasek postępu),
    4. „Synchronizacja 4/6: czas gry…”,
    5. „Synchronizacja 5/6: lista posiadanych gier…” (`Player.GetOwnedGames`),
    6. „Synchronizacja 6/6: zapisywanie biblioteki…” (indeks, `metadata.bin`);
  - automatyczne ponowienie po błędzie sieci: „Ponowna próba synchronizacji za N s…” i błąd (kolor ostrzeżenia) nad nim;
  - wynik: „Zsynchronizowano: 523 gry · 2026-10-29 12:00 UTC”, po starcie z dysku „Z pamięci konsoli · 523 gry ·
    synchronizacja: …”;
  - błąd: „Synchronizacja nie powiodła się — biblioteka z pamięci.” (albo bez dopisku, gdy biblioteki nie ma) i powód
    z `licenses_failure` (`LIBERR_*`): brak połączenia, przekroczony czas, certyfikat, niepoprawna/niepełna odpowiedź,
    limit zapytań, wygasła sesja, zapis na konsoli, pamięć. „Ponów” = ten sam wiersz.
- Stan widać niezależnie od tego, co uruchomiło synchronizację: wiersz, menu □, pierwsze wczytanie po zalogowaniu,
  „Synchronizuj biblioteki przy starcie”.

Między krokami 5 i 6 można już przeglądać własną bibliotekę, gdy Steam sprawdza [gry rodziny](STEAM_FAMILY.md). Jeśli sprawdzenie się nie uda, okno konta informuje, że lista może być nieaktualna. Przy dostępie do sieci zapisane gry rodziny wymagają potwierdzenia.

**Konta** (`NAV_ACCOUNTS`): wartość wiersza każdego konta w trakcie pokazuje „Synchronizacja 3/6…” (Steam) albo
„Synchronizacja…” (Epic, GOG), po błędzie „Błąd synchronizacji”; poza tym nazwę konta jak dotąd. Te same wartości mają
wiersze kont w Ustawieniach.

**Menu □ biblioteki / karuzeli Start**: „Odśwież bibliotekę” → **„Synchronizuj biblioteki…”**.

### Decyzja: menu □

Wpis został, ale już nie działa „po cichu”. Uruchamia to samo co wcześniej (synchronizację każdego zalogowanego konta —
Steam, Epic, GOG — i ponowny skan gier lokalnych, jedno polecenie dla wszystkich platform, `docs/LOCAL_GAMES.md` §10),
a potem otwiera „Konta”, gdzie każde konto pokazuje swój stan, a jego okno — etap, wynik i błąd. Bez żadnego konta
(same gry lokalne) zostaje w bibliotece. Uzasadnienie:

- GOG i Epic mają „Synchronizuj bibliotekę” w swoich oknach i tak samo są synchronizowane z menu □ — Steam ma teraz to
  samo; usunięcie wpisu zabrałoby jedyne miejsce ponownego skanu gier lokalnych i skrót dla kilku kont naraz;
- przejście tylko do Konta Steam byłoby niespójne dla konta Epic/GOG bez Steam.

## Implementacja

| Plik | Zmiana |
|---|---|
| `src/steam_native.h`, `src/steam_native_internal.h`, `src/steam_native.c` | `STEAM_SYNC_*`, `SteamSyncProgress`, `steam_native_set_progress`; pola `progress`, `progress_context` w `SteamNative`, `steam_native_progress` (inline) |
| `src/steam_catalog.c` | wywołania postępu w `steam_native_catalog` obok `steam.stage` 10–13 (bez zmian w `steam_catalog_classify`) |
| `src/provider.h`, `src/provider_steam.c` | opcjonalne `ProviderOps.library_progress` |
| `src/network_client.h`, `src/network_client.c`, `src/steam_backend.h` | `NET_SYNC_*`, `NetworkStatus.sync_step` (`sync_fetched`/`sync_total` = licencje/aplikacje), `steam_synced_at`, `steam_from_disk` (tylko część Steam katalogu); `sync_progress` pod blokadą, tylko dla bieżącej synchronizacji (pokolenie logowania), krok 6 przed zapisem |
| `src/ui_model.h`, `src/ui_bridge.c` | `UiSteamSync` (`UI_STEAM_SYNC_*`, `UI_STEAM_STEP_*`), `model_steam_sync` |
| `src/app_shell.h`, `src/app_shell.c` | `APP_LOGIN_SYNC`/`APP_LOGIN_BUTTONS`, `app_shell_steam_sync_row/_ready/_label`, ✕ na wierszu, liczba przycisków `NAV_LOGIN` dla `nav_list`, „Synchronizuj biblioteki…” → „Konta”, wartości wierszy kont |
| `src/navigation.c` | `login_move` (5 przycisków), fokus 4 wraca na 2, gdy wiersz znika |
| `src/ui_screens_system.c` | `steam_sync_error`, `steam_sync_line` (wszystkie teksty), układ ekranu z wierszem i paskiem |
| `src/ui_screens.c` | pusta biblioteka po błędzie: „Wybierz Synchronizuj biblioteki… w menu opcji” |

Prywatność: do modelu i diagnostyki trafiają tylko numer kroku i liczby (licencje, aplikacje, gry), daty — nigdy AppID,
PackageID, nazwy ani SteamID. Nowych zdarzeń diagnostyki nie ma (etapy nadal `steam.stage` 10–13).

Usługa legacy (Mac): strony `/v1/playtime` ustawiają krok 3 z liczbą pobranych pozycji.

## Testy (host)

| Moduł | Wynik | Co sprawdza |
|---|---|---|
| `tests.test_steam_catalog` (nowy przypadek) | `test_progress_steps_and_counts_for_the_steam_account_screen` | kolejność kroków i liczniki dla 65 pakietów / 65 aplikacji |
| `tests.test_native_adapter` | 3/3 | krok i liczniki w `NetworkStatus` w trakcie (wolny katalog), krok 6 i `steam_synced_at` po końcu, `steam_from_disk` po restarcie |
| `tests.test_ui_bridge` (nowy) | `test_steam_account_sync_step_counts_result_failure_and_retry` | model: krok, liczniki, ponowienie, błąd, wynik, offline, wylogowanie |
| `tests.test_app_shell` (scenariusz 88) | nawigacja 5 przycisków, ✕ → tryb 14, zajęte, „Ponów”, wartości wiersza i „Konta”, offline bez wiersza; scenariusze 53/76/78: menu □ → „Konta” |
| `tests.test_ui_screens` | nowe wzorce `login-sync-running`, `login-sync-retry`, `login-sync-failed`, `login-sync-done`, `accounts-syncing`; zmienione (PNG przejrzane) `login-signed-in`, `logout`, `context`, `transition-context` |

## Próby PS5

1. Konto Steam (zalogowane) → „Synchronizuj bibliotekę”: czy widać kolejno etapy 1/6…6/6, przy licencjach i danych
   aplikacji liczniki x/y z paskiem, a na końcu „Zsynchronizowano: N gier · data” (N = zakładka Steam w bibliotece)?
2. W trakcie synchronizacji ✕ na wierszu jeszcze raz (komunikat „zajęte”), ○ do „Konta”: czy wiersz Konto Steam pokazuje
   „Synchronizacja x/6…”, a po powrocie do Konta Steam etap dalej się zmienia (synchronizacja nie została przerwana)?
3. Włączone „Synchronizuj biblioteki przy starcie”, restart aplikacji, od razu Konta → Konto Steam: czy widać trwającą
   synchronizację (etap i licznik), choć nie została uruchomiona ręcznie?
4. Biblioteka → □ → „Synchronizuj biblioteki…” przy Steam + Epic (+ GOG): czy otwiera się „Konta” ze stanem każdego konta
   i czy wszystkie kończą się nazwą konta (bez „Błąd synchronizacji”)?
5. Wyłączona sieć (kabel/Wi-Fi) w trakcie synchronizacji Steam: czy pojawia się „Ponowna próba synchronizacji za N s…”
   z powodem, potem „Synchronizacja nie powiodła się — biblioteka z pamięci.” i „Ponów”; po włączeniu sieci „Ponów” kończy
   się „Zsynchronizowano…”?

## Czas synchronizacji (O13, 1.4.6)

W logu z pierwszej synchronizacji odczytaj pole `error` zdarzeń `steam.result` w milisekundach.
Kody `result` oznaczają oczekiwanie na licencje (370), pakiety PICS (371), sumę zapytań o dostęp do aplikacji (372),
sumę pobrań danych aplikacji PICS (373), czas gry (374), klasyfikację z listą posiadanych gier (375) i cały przebieg do
przekazania gotowego katalogu (376). Wynik 376 obejmuje także przygotowanie danych. Brak 376 oznacza brak pomiaru całości.
Limit wynosi 8 388 608 ms. Porównaj z ręczną synchronizacją na tym samym koncie.
