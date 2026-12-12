# Pozycja 65 — dostawcy gier (interfejs platform)

[English version](en/PROVIDERS.md)

Projekt: `docs/research/DESIGN_H.md` §1 (decyzje §0a są ostateczne). Implementacja: 2026-10-26, noc
(`docs/NIGHT_PLAN_2026-10-26.md`, krok 5). Odbiór: `docs/PROVIDERS_VERIFICATION.md`.

## Cel

Steam przestaje być jedyną, wpisaną na sztywno platformą. Konto, biblioteka i okładki działają przez jedną tablicę
operacji `ProviderOps` (`src/provider.h`). Steam jest pierwszym dostawcą, Epic Games dołącza w krokach 7–8 planu nocy.
Zachowanie dla użytkownika Steam się nie zmienia: te same pliki, te same żądania CM, te same ścieżki.

## Tożsamość gry — `src/game_id.h`

- Identyfikator gry to nadal `uint32_t`. **4 górne bity wskazują dostawcę**, 28 dolnych bitów to numer lokalny:
  `PROVIDER_STEAM=0`, `PROVIDER_EPIC=1`, `PROVIDER_GOG=2`, `PROVIDER_LOCAL=3`.
- Steam ma numer 0, więc **AppID jest identyfikatorem gry bez żadnej migracji**. Wszystkie pliki, cache, profile,
  prefiksy prospero-win i kafelki pozostają ważne.
- Steam AppID ≥ 2^28 jest jawnie odrzucany. `steam_catalog.c` pomija taki AppID w bibliotece, a
  `steam_native_asset` i `sgdb_grids` zwracają `STEAM_IO_PROTOCOL`. Dziś najwyższe AppID są poniżej 4·10^6.
- Rdzeń nazwy (`game_id_stem`) ma postać `<klucz>-<numer>`: `steam-440`, `epic-7`, `gog-3`. Parser
  `game_id_parse_stem` przyjmuje tylko znane klucze, numery bez zera wiodącego i numery z zakresu 1..2^28−1.
- Rdzenia używają `app_paths_build` (`APP_PATH_GAME_PROFILE`, `APP_PATH_GAME`, `APP_PATH_PW_PROFILE`,
  `APP_PATH_PW_PREFIX`), `game_profile` (rekord `profiles/<rdzeń>.bin`), `install_store` (`<gry>/<rdzeń>`,
  skan katalogów wszystkich dostawców) i `runtime_profile_id`. Dla Steam wynik jest bajt w bajt taki jak wcześniej.
  Test: `GameIdTests` w `tests/test_provider_contract.py`.

## Interfejs — `src/provider.h`, `src/provider.c`

- `ProviderOps` obejmuje:
  - konto: `create`, `destroy`, `login_begin`, `login_poll`, `login_cancel`, `restore`, `reconnect`,
    `interrupt`, `logout`, `finish_logout`, `status`;
  - bibliotekę: `library`, opcjonalnie `probe`;
  - okładki: `artwork_known`, `cover`, `artwork_refs`, `asset`.

  Wywołania są synchroniczne i wykonuje je wątek roboczy klienta sieci, tak jak dawniej `steam_native_*`.
- Względem szkicu z DESIGN_H §1.3 jest kilka zmian:
  - `ProviderLogin` i `ProviderAccount` połączono w jeden `ProviderStatus` (stan, wynik, nośnik sesji, QR,
    kod użytkownika, właściciel). Stany to kody `auth_states` z kontraktu (0–9), wspólne dla wszystkich platform.
  - Steam potrzebuje operacji `reconnect`, `interrupt` i `finish_logout`. Dzisiejszy cykl klienta (tryby 8–18)
    ich używa.
  - Operacje okładek **nie wymagają instancji** dostawcy, bo klient „images” nie ma sesji. Wybór dostawcy
    następuje po bitach identyfikatora gry (`provider_for_game`).
  - Kandydaci dużych okładek (`artwork_refs`) przeszli ze `steam_backend.h` do dostawcy. Steam zwraca kolejno:
    2x, 1x, kapsułę z PICS i jej wariant `_2x`; dla tła: `library_hero.jpg`.
  - Funkcja `playtime` nie powstała. Czas gry przychodzi razem z biblioteką (`MetadataSnapshot`), a brak danych
    jest jawny (`has_playtime=0`).
- Rejestr `provider_register` / `provider_ops` / `provider_for_game` jest bez blokad (atomowe wskaźniki).
  Ponowna rejestracja tej samej tablicy jest dozwolona. Inna tablica z tym samym numerem dostaje `EEXIST`, a
  niezgodny klucz albo brak wymaganej operacji — `EINVAL`. Klient sieci rejestruje Steam przy tworzeniu.
- Kody zwrotu: `0` albo wspólne kody transportu `STEAM_IO_*`. Moduły Epic już mapują na nie swoje błędy.

## Steam za interfejsem — `src/provider_steam.c`

- To cienki adapter. Instancją jest sam `SteamNative`, a każda operacja woła istniejącą funkcję `steam_native_*`.
  Strażnik `game_id_steam_appid` blokuje identyfikatory innych dostawców, zanim padnie jakiekolwiek żądanie.
- `network_client.c` + `steam_backend.h` używają pól `provider_ops` i `provider` w miejsce `SteamNative *native`.
  Tryby 8–18, kolejność wywołań, diagnostyka i pliki pozostały bez zmian. Okładki (tryby 19–23) wybierają
  dostawcę po identyfikatorze gry.
- Wywołania natywne (`network_native_call`: menedżer pobierania, Steam Cloud) nadal przyjmują `SteamNative *`
  (`provider_steam_native`). Klient wykonuje je tylko wtedy, gdy jego dostawcą jest Steam.

## Sesja per dostawca — `src/session_store.c`

- Każdy dostawca ma jedną kopertę AES-256-GCM z własnym, losowym kluczem instalacji. Pliki prywatne (0600):
  `<klucz>-session.bin`, `<klucz>-session.key`, blokada `<klucz>-session.lock`, a podczas wylogowania
  `<klucz>-logout.pending`.
- Treść jest dla magazynu nieprzezroczysta (≤ 8192 B):
  - Steam przechowuje token jako tekst. Plik ma ten sam format co wcześniej (`PS5SESS1`, `PS5LOGOUT1`),
    a `steam_session_store.c` jest teraz nakładką.
  - Epic przechowuje rekord refresh tokena (`PS5EPIC1`). `epic_auth_store_*` też jest nakładką, a format
    pozostał zgodny z testami `test_epic_auth`.
  - GOG ma przygotowany format `PS5GOG01`. Dostawca `local` nie ma sesji (−1).
- Rekord przeniesiony pod nazwę innego dostawcy nie przechodzi uwierzytelnienia, bo każdy dostawca ma własny klucz.
  Wylogowanie jednego dostawcy nie rusza pozostałych.

## Kroki 5–7 (instalacja, Cloud, uruchamianie) — decyzja nocy

Kroki 5–7 z DESIGN_H §1.4 wymagają wydzielenia `ProviderInstaller` z `download_manager.c` (2085 wierszy), `cloud_sync.c`
ze `steam_cloud.c` i `launch_prepare` z `game_launch.c`. Dziś istnieje tylko jedna implementacja (Steam), a moduły Epic
(`epic_manifest/chunk/cloud/launch`) jeszcze nie są wpięte. W tym kroku powstały więc **typy-punkty zaczepienia**
(`ProviderInstaller`, `ProviderCloud`, `ProviderLaunch`) i **strażniki**:

- `download_enqueue_*` dla gry innego dostawcy zwraca `-1` z `ENOTSUP`. Kolejka i dziennik zostają nietknięte.
- `game_launch_prepare/start` zwraca `GAME_LAUNCH_E_UNAVAILABLE` z powodem „Uruchamianie gier tej platformy nie jest
  jeszcze obsługiwane.”, zanim powstanie jakikolwiek plik.
- `psfwd_forwarder_json` (kafelek `steam:<id>`) przyjmuje wyłącznie identyfikatory Steam.
- Przegląd (2026-10-26): `install_scan` widzi foldery `<klucz>-<numer>` każdego dostawcy (wspólny format rekordu,
  odzyskiwanie po przerwaniu działa dla wszystkich). Dlatego wszystkie wejścia menedżera pobierania, które pytają
  Steam o grę, też odrzucają cudze identyfikatory (`ENOTSUP`, bez żądania do CM): `download_check_updates`
  (a sprawdzanie wszystkich gier pomija gry innych dostawców), `download_query_size`, `download_app_dlc`,
  `download_app_info`, `download_cloud_sync` i `download_cloud_pending_add`. Wcześniej folder `epic-<n>`
  z poprawnym rekordem trafiał do sprawdzania aktualizacji i wysyłał do Steam PICS identyfikator, który nie jest
  AppID (test `test_scanned_games_of_other_providers_never_reach_steam_pics_or_cloud`).

Wydzielenie robimy razem z drugą implementacją (krok 8 planu nocy, Epic B), żeby interfejs instalatora powstał
pod dwa rzeczywiste przypadki, a nie na zapas. Testy `test_download_manager` i `test_game_launch` przechodzą bez zmian
asercji, doszły tylko testy strażników.

**Epic B (2026-10-26, noc):** gry Epic przechodzą przez strażniki, gdy aplikacja ma konto Epic
(`DownloadConfig.epic`, `GameLaunchOps.epic_*`): kolejka, sprawdzanie aktualizacji, Cloud i start rozgałęziają się po
`GAME_ID_PROVIDER` (`docs/EPIC_INSTALL.md`, `EPIC_LAUNCH.md`, `EPIC_CLOUD.md`). Bez tych haków (np. testy Steam,
build bez konta Epic) strażniki działają jak wyżej. Wspólny interfejs `ProviderInstaller/Cloud/Launch` nadal nie
powstał — decyzja nocy w `DESIGN_H.md` §3.2. Kafelek Home i zapytanie o rozmiar pozostają tylko dla Steam.

## Testy kontraktowe — `tests/test_provider_contract.py`

Ten sam zestaw (`ProviderContract`) uruchamiamy dla dwóch dostawców:

- **Steam**: prawdziwe `provider_steam.c` + `steam_native.c` + `steam_catalog.c` na skryptowanym CM
  (`tests/provider_contract_fake.c`: żądania, strumienie PICS, wiadomości, publiczny CDN okładek);
- **fałszywy dostawca** (`tests/provider_fake.c`): identyfikatory GOG, logowanie kodem urządzenia, sesja
  w `gog-session.bin`.

Zestaw sprawdza:

- tożsamość i rejestr;
- stan początkowy bez sekretów;
- QR i anulowanie, które go czyści;
- logowanie z właścicielem;
- odmowę i wygaśnięcie jako różne stany końcowe;
- przerwanie i ponowne połączenie jako ten sam właściciel;
- sesję wyłącznie we własnych plikach (0600, zaszyfrowaną) i jej przywrócenie;
- blokadę przywracania do zakończenia wylogowania;
- bibliotekę z otagowanymi, unikalnymi identyfikatorami i limitem 20 000;
- okładki tylko dla gier właściciela;
- odrzucanie identyfikatorów innych dostawców bez żadnego żądania sieciowego.

W każdym teście licznik `memory_budget` wraca do zera, a CM zużywa każdy zaplanowany krok.

## Epic Games — `src/provider_epic.c` (Epic A, `docs/EPIC_ACCOUNT.md`)

- Drugi zarejestrowany dostawca. Instancją steruje wątek konta Epic (`epic_account.c`), nie `NetworkClient`.
- Nowa **opcjonalna** operacja `artwork_owner(out, capacity)`: klucz konta, którego grafiki zna dostawca (Epic: 32 hex).
  Klient okładek (`steam_backend.h`, `job_owner_locked`) bierze z niej właściciela cache dla gier tego dostawcy; dla
  Steam właścicielem pozostaje konto ze statusu (`cover_owner`). Rejestr nie wymaga tej operacji (Steam i fałszywy
  dostawca jej nie mają).
- `library()` zwraca `ContractApp` z `source_type` `game` / `dlc` / `third_party` (gra launchera wydawcy).

## Ryzyka i dalsze kroki

- Kroki 5–7 (instalator, Cloud, start) nie są wydzielone jako tablice dostawcy; Epic B wpiął Epic bezpośrednio
  (rozgałęzienie po dostawcy). Trzecia platforma (GOG) to dobry moment na wspólny interfejs.
- `metadata_cache` i `cover_cache` mają jednego właściciela (konto Steam). Zbiorcza biblioteka (pozycja 66) musi
  rozdzielić je per dostawca albo scalić migawki (klucz właściciela `<klucz>:<owner>`).
- Wybór okładek (`cover_choice`) i SteamGridDB działają tylko dla Steam: `sgdb_grids` odrzuca inne identyfikatory.
- Na konsoli niczego jeszcze nie sprawdzono. Zmiana jest refaktorem bez zmian protokołu, ale wymaga próby
  logowania, przywrócenia sesji, biblioteki i okładek na PS5 (K-lista w pliku odbioru).

## Niezależność od dostawcy (pozycja 15, 2026-10-27)

Żaden dostawca nie jest wymagany: katalog może składać się wyłącznie z części innych dostawców
(`docs/LIBRARY_PROVIDERS.md` „Bez konta Steam”). `ProviderOps.artwork_owner` jest jedynym warunkiem okładek innego
dostawcy (wcześniej także właściciel katalogu Steam). Wylogowanie dostawcy usuwa tylko jego część biblioteki i jego
pliki cache (`*_clear_provider`).

Ustawienia (pozycja 4, noc 2026-10-27): każde konto ma tam wiersz w tej samej formie — **Konto Steam** i **Konto Epic
Games** (stan; ekran konta: logowanie kodem QR, wylogowanie). Ustawienie „Synchronizuj biblioteki przy starcie” (pozycja 7)
synchronizuje każdego zalogowanego dostawcę osobno, gdy jest online.
