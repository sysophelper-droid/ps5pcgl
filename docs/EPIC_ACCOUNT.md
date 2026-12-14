# Epic A — konto Epic Games, biblioteka i okładki

[English version](en/EPIC_ACCOUNT.md)

Projekt: `docs/research/DESIGN_H.md` §3 (decyzje §0a są ostateczne), rozpoznanie API: `docs/research/EPIC_RESEARCH.md`.
Implementacja: 2026-10-26, noc (`docs/NIGHT_PLAN_2026-10-26.md`, krok 7). Odbiór: `docs/EPIC_ACCOUNT_VERIFICATION.md`.
Instalacja, uruchamianie i Cloud Epic to krok 8 (Epic B): `docs/EPIC_INSTALL.md`, `EPIC_LAUNCH.md`, `EPIC_CLOUD.md`
(od Epic B synchronizacja zapisuje też `epic-games.bin`, a wątek konta udostępnia kopię sesji innym wątkom).

## Cel

Epic Games jest drugą platformą. W **Konta → Konto Epic Games** (do 1.4.2 także w Ustawieniach) gracz loguje się kodem QR (kod urządzenia) albo,
zapasowo, kodem autoryzacyjnym przepisanym z telefonu. Gry Epic dołączają do zbiorczej biblioteki (logo Epic, zakładka
„Epic”), mają okładki, grafikę szczegółów i tło. Sesja wraca po ponownym uruchomieniu aplikacji bez nowego logowania.

## Moduły

| Plik | Rola |
| --- | --- |
| `src/provider_epic.c/.h` | `ProviderOps` Epic: logowanie QR (klient Fortnite Switch → kod wymiany → `launcherAppClient2`), kod autoryzacyjny (`provider_epic_code_login`), przywrócenie i odświeżenie sesji, wylogowanie, `library()` (biblioteka → `ContractApp` otagowane `PROVIDER_EPIC`), okładki bez instancji (tabela grafik powiązana z kontem) |
| `src/epic_account.c/.h` | Wątek konta Epic: polecenia z UI (`EPIC_CMD_LOGIN/CANCEL/CODE/LOGOUT/SYNC`), odświeżenie przy starcie, odpytywanie kodu urządzenia, odnawianie tokenu, synchronizacja biblioteki, dołączanie części Epic do biblioteki `NetworkClient`, diagnostyka `epic.*` |
| `src/epic_auth.c`, `src/epic_library.c` | Protokół (krok 2 planu nocy), bez zmian zachowania poza limitem tokenu biblioteki (niżej) |
| `src/network_client.c`, `steam_backend.h` | Klient okładek wybiera właściciela cache per dostawca (`job_owner_locked`), dekoduje grafiki innych dostawców „w całości” (`cover_image_decode_any`), wybór okładki dla gier innych dostawców pokazuje ich grafiki; `NetworkStatus.library_parts` (maska dołączonych części) |
| `src/ui_screens_system.c`, `app_shell.c`, `ui_bridge*.c`, `navigation.c` | Wiersz „Konto Epic Games” w Ustawieniach, ekran `NAV_EPIC`, klawiatura kodu, pytanie o wylogowanie, oznaczenie „Nieobsługiwane” |
| `src/qr_code.c` | `qr_generate_https` — QR dla stron logowania innych platform (https, ≤ 200 znaków, wersja ≤ 10) |
| `src/steam_transport.c` | Dodatkowe nagłówki do 4 096 B (tokeny eg1 to JWT 1–3 KB); linia `User-Agent:` w nagłówkach zastępuje domyślną |

## Przepływy

### Start aplikacji
1. `epic_account_create(prywatny root, network)` w `video_ps5.c` (tylko build interaktywny z UI 2.0), rejestracja
   dostawcy Epic.
2. `restore`: zaszyfrowany `epic-session.bin` (refresh token, konto, nazwa). Brak → „Nie połączono”. Wylogowanie
   przerwane wcześniej (`epic-logout.pending`) → najpierw jego dokończenie.
3. Jest sesja: `metadata-epic.bin` (cache biblioteki konta) dołącza do biblioteki **przed** odpowiedzią sieci, a tabela
   grafik dostaje identyfikatory gier bez adresów (okładki z cache dyskowego działają offline).
4. `reconnect` = grant `refresh_token` (Epic rotuje refresh token — nowy zapisany od razu). Sukces → synchronizacja
   biblioteki. Błąd sieci → „Ponowne łączenie…”, ponowienie po 5, 10, 20, 40, 60 s; biblioteka z pamięci zostaje.
   Odrzucony token → stan „Sesja wygasła”: dane logowania usunięte, część Epic znika z biblioteki (pliki cache
   zostają dla ponownego logowania tego samego konta; wylogowanie je usuwa).

### Logowanie kodem QR (domyślne)
`client_credentials` (Switch) → `deviceAuthorization` → QR z `verification_uri_complete` + kod użytkownika dużą czcionką
i odliczanie → odpytywanie co `interval` (`authorization_pending`, `slow_down`, do 3 przejściowych błędów) → token Switch
→ `GET oauth/exchange` → grant `exchange_code` dla klienta launchera → zamknięcie sesji Switch → zapis sesji →
synchronizacja. Wygaśnięcie, odmowa i anulowanie są osobnymi stanami. Kod QR jest ukryty, gdy kontroler jest odłączony.

### Logowanie kodem autoryzacyjnym (zapas)
„Zaloguj kodem autoryzacyjnym…” pokazuje QR strony logowania (`epic_auth_code_url`, przekierowanie na JSON
z `authorizationCode`) i instrukcję. „Wpisz kod…” otwiera klawiaturę (`UI_PTEXT_EPIC_CODE`, limit 40 B). Kod jest
sprawdzany przed wysłaniem (32 znaki 0–9/a–f, spacje i cudzysłowy na brzegach dozwolone), trafia od razu do wątku
konta i nigdzie nie zostaje (bufory czyszczone). Odrzucony kod → „Kod odrzucony. Pobierz nowy kod…”.

### Synchronizacja biblioteki
`epic_library_refresh` (lista posiadanych z kursorem, assets Windows/Live, katalog per namespace; `country=PL`,
`locale=pl-PL`; nagłówek `User-Agent: UELauncher/…` jak Legendary) → rejestr `appName` ↔ numer (`epic-ids.bin`,
numery nigdy nie wracają) → `ContractApp`:
- `appid` = `GAME_ID(PROVIDER_EPIC, numer)`, `name` = tytuł z katalogu (znaki sterujące → spacja; brak katalogu = bez
  nazwy, nie wymyślamy), `app_type` 0 gra / 1 DLC (`mainGameItem`), czas gry: **brak danych** (`has_playtime 0`; endpoint
  czasu gry niepotwierdzony [Z]).
- `source_type`: `game`, `dlc` albo `third_party` — gra zarządzana przez launcher wydawcy (Ubisoft Connect, EA app):
  widoczna z oznaczeniem **„Nieobsługiwane: wymaga launchera wydawcy”** w szczegółach i wyłączonym „Zainstaluj…”
  (wartość „nieobsługiwane”), decyzja §0a.3.
- Pomijane (liczone w `dropped`): pozycje bez buildu Windows, które nie są DLC (gry tylko na Maca, pakiety, karty),
  pozycje bez numeru (pełny rejestr). Nieczytelny lub niezapisany rejestr przerywa synchronizację (`epic.library 21`)
  zamiast numerować gry inaczej niż pliki z poprzednich sesji.
- Wynik → `metadata-epic.bin` (właściciel: konto Epic), część Epic biblioteki (`network_catalog_attach`, ≤ 5 000).

### Dołączanie do biblioteki zbiorczej
Wątek konta trzyma pełną część Epic i dołącza **kopię**, gdy części Epic w bibliotece nie ma
(`NetworkStatus.library_parts`) albo część się zmieniła — z kontem Steam albo bez niego (pozycja 15, 2026-10-27: bez
katalogu Steam część Epic sama jest biblioteką; wylogowanie Steam jej nie usuwa). `EAGAIN` (tylko gdy w katalogu jest
część Steam konta, które przestało być znane — przejściowo) jest ponawiany co tik (100 ms); inne błędy po 5 s.

### Okładki
- Tabela grafik (`provider_epic.c`) — proces, mutex, powiązana z kontem: identyfikator gry → URL `keyImages`
  (pionowa `DieselGameBoxTall` > `OfferImageTall` > `DieselStoreFrontTall` > poziome zapasy; tło `DieselGameBox` >
  `OfferImageWide` > `DieselStoreFrontWide`). Hosty przypięte (`cdn1.epicgames.com`, `cdn2/cdn1.unrealengine.com`),
  bez tokenu, tylko JPEG/PNG (APNG odrzucany), 404/410 → kolejny kandydat.
- Rozmiar przez parametry CDN sklepu Epic: miniatura `?h=480&quality=medium&resize=1&w=360`, okładka szczegółów
  `?h=900&quality=high&resize=1&w=675`, tło `?h=540&quality=high&resize=1&w=960` [Z: forma ze sklepu Epic; CDN, który ich
  nie zna, wyśle oryginał — mieści się w limicie 2–4 MiB, a dekoder przyjmuje do 1920×1920].
- Nowa opcjonalna operacja `ProviderOps.artwork_owner`: klient okładek (`network_client.c`) bierze właściciela cache
  gry Epic z konta Epic (32 hex), Steam bez zmian. Cache okładek Epic = osobny komplet `epic-cover-*` (pozycja 66).
- Adresy z ostatniej synchronizacji zapisuje `epic-art.bin` (pozycja 3 nocy 2026-10-27; plik prywatny, powiązany z kontem
  hashem SHA-256(„epic-art:” + accountId), CRC-32, adresy sprawdzane ponownie przy odczycie). Odtworzona sesja (bez
  synchronizacji przy starcie) wczytuje je razem z biblioteką z cache, więc okładki spoza cache dysku są pobierane bez
  synchronizacji. Cache miniatur: 1024 na dostawcę (wcześniej 256).
- Grafiki Epic są dopasowywane w całości (letterbox, `cover_image_decode_any`); tło 16:9 ma pasy po bokach.
- „Okładka…” dla gry Epic: okładka i tło Epic (bez SteamGridDB, które indeksuje AppID Steam). Wybory okładek zostają po
  wylogowaniu (decyzja użytkownika).

### Wylogowanie
„Wyloguj z Epic Games” → pytanie („Sesja Epic i dane biblioteki Epic zostaną usunięte z PS5. Wybrane okładki
zostaną.”) → trwały znacznik wylogowania → zamknięcie sesji na serwerze (najlepsza próba) → usunięcie danych logowania →
odłączenie części Epic → `metadata-epic.bin`, `epic-art.bin` i `epic-cover-*` usunięte → znacznik zdjęty. Rejestr numerów (`epic-ids.bin`)
i wybory okładek zostają (numery gier muszą być stałe dla profili i instalacji).

## UI

- Ustawienia: nowy wiersz **„Konto Epic Games”** (przed „Diagnostyka zapisu”); wartość: nazwa konta / „Nie połączono” /
  „Logowanie…” / „Ponowne łączenie…” / „Wylogowywanie…”. Osiem wierszy ma rozstaw 76 px (kończą się nad paskiem podpowiedzi).
- `NAV_EPIC` „Konto Epic Games”: panel QR (kod urządzenia albo strona kodu autoryzacyjnego; po zalogowaniu logo Epic),
  stan, błąd (stałe polskie zdania, nigdy tekst serwera), trzy wiersze instrukcji / podsumowania (konto, gry, DLC,
  nieobsługiwane, data synchronizacji), kod użytkownika i ważność, przyciski zależne od stanu:
  - niezalogowany: „Zaloguj kodem QR”, „Zaloguj kodem autoryzacyjnym…”;
  - QR w toku: „Anuluj logowanie”, „Zaloguj kodem autoryzacyjnym…” (anuluje QR);
  - strona kodu: „Wpisz kod…”, „Zaloguj kodem QR”;
  - zalogowany: „Synchronizuj bibliotekę”, „Wyloguj z Epic Games”.
  Podczas pracy wątku konta wiersze są wyłączone (powiadomienie „zajęte”).
- Klawiatura kodu i pytanie o wylogowanie należą do Ustawień: nie zamykają się, gdy nie ma sesji Steam (Epic działa
  niezależnie od logowania Steam; biblioteka Epic pojawia się w siatce, gdy jest katalog konta Steam).
- Goldeny: `settings` i `settings-sgdb` (zamierzona zmiana: nowy wiersz), nowe `settings-epic`, `epic-qr`, `epic-code`,
  `epic-signed-in`, `text-epic-code`, `confirm-epic-logout`, `details-unsupported`.

## Diagnostyka (stałe kody; nigdy tokeny, kody, identyfikatory kont, nazwy ani tytuły)

| Zdarzenie | `result` | `error` |
| --- | --- | --- |
| `epic.state` | stan konta 0–9 (jak `auth.state`) | stan magazynu sesji 0–4 (`PROVIDER_STORE_*`) |
| `epic.auth` | etap 1–9 (`EPIC_AUTH_STAGE_*`: 1 klient, 2 urządzenie, 3 odpytywanie, 4 wymiana, 5 launcher, 6 odświeżenie, 7 weryfikacja, 8 wylogowanie, 9 kod autoryzacyjny) | kod zwrotu (`EPIC_AUTH_*`, `STEAM_IO_*`, −100..2) |
| `epic.auth` | 101–109 = 100 + etap | status HTTP odpowiedzi błędu |
| `epic.library` | 1 start synchronizacji, 2 sukces (wpisy), 3 błąd (kod), 4 cache wczytany (wpisy), 5 brak cache (1 brak / 2 inne konto / errno), 6 dołączono (wpisy), 7 dołączenie nieudane (errno), 8 nieobsługiwane (liczba), 9 pominięte (liczba), 10 wylogowanie (0 / errno), 11 zapis cache nieudany (errno), 12 bez metadanych katalogu (liczba), 20 błąd biblioteki (`EPIC_E_*`), 21 rejestr (errno, `ENOSPC` = pełny), 22 token za długi | jak obok |

Walidator `scripts/diagnostics.py` zna te zdarzenia i ich zakresy.

## Decyzje nocy (do przeglądu rano)

1. **Osobny wątek konta Epic** zamiast drugiego dostawcy w `NetworkClient`: tryby 8–18 klienta zostają dla Steam
   bez zmian; Epic dołącza bibliotekę przez `network_catalog_attach` (punkt wpięcia z pozycji 66).
2. **Biblioteka Epic wymaga katalogu konta Steam** (siatka powstaje z katalogu zalogowanego konta). Logowanie Epic
   działa bez Steam, ale gry Epic pojawiają się po zalogowaniu Steam. Samodzielna biblioteka Epic — później.
3. **Odświeżenie przy starcie** z biblioteką z cache przed siecią; odrzucony refresh token usuwa tylko dane logowania.
4. **Kod autoryzacyjny gotowy od razu** (decyzja §0a.5), także gdy QR działa — gdyby przejście Switch → launcher nie
   zostało przyjęte przez Epic.
5. **Pozycje bez buildu Windows** (poza DLC) pomijane i liczone; **gry wydawców** pokazywane z oznaczeniem.
6. **Grafiki**: parametry zmniejszania CDN, dopasowanie w całości, wybór okładki Epic bez SteamGridDB.
7. **Transport**: limit nagłówków 4 096 B i własny `User-Agent` dla hostów biblioteki Epic; limit tokenu biblioteki
   990 → 3 900 znaków (testy granic `test_epic_library` przesunięte, nie osłabione).
8. Czas gry Epic: brak danych (bez zgadywania endpointu).
9. **Kolejka poleceń wątku konta** (przegląd 2026-10-26): nowsze polecenie zastępuje czekające, ale potwierdzone
   wylogowanie nigdy nie ginie — późniejsza synchronizacja/anulowanie są pomijane, późniejsze logowanie wykonuje się po
   wylogowaniu. Faza obiecana UI („Wylogowywanie…”) nie cofa się do bezczynności, dopóki polecenie czeka. Flaga
   przerwania żądania jest zdejmowana pod blokadą razem z pobraniem polecenia (polecenie dodane w tym momencie nadal
   przerywa kolejne żądanie).
10. **Anulowanie to nie błąd**: przerwane przez gracza logowanie (start QR, wymiana Switch → launcher, kod
   autoryzacyjny) kończy się stanem „anulowano” bez komunikatu błędu; przerwana synchronizacja (np. przez wylogowanie)
   też nie pokazuje błędu usługi.

## Ryzyka

- Przejście Switch → `launcherAppClient2` kodem wymiany i akceptacja `User-Agent`/parametrów zmniejszania są
  niepotwierdzone na prawdziwym koncie [Z] — pierwsza próba rano; zapasem jest kod autoryzacyjny.
- Katalog jest pobierany partiami po namespace sekwencyjnie: biblioteka kilkuset gier może synchronizować się
  kilkadziesiąt sekund (biblioteka z cache jest widoczna od razu).
- Hosty `cdn2.unrealengine.com` mogą ignorować parametry zmniejszania; tło większe niż 1920×1920 jest wtedy
  niedostępne (zostaje widok bez tła).
- Nic nie było jeszcze uruchomione na PS5.


## Cache biblioteki i katalogu (2026-10-26)

Odtworzona sesja nie synchronizuje biblioteki (tylko gdy brak cache); nowe logowanie QR/kodem synchronizuje.
Katalog przyrostowy w `epic-catalog.bin` (`EPIC_CATALOG_FILE`, maks. 12 MiB — 8 MiB przed opisami, wiek ≤ 30 dni), czyszczony przy wylogowaniu.
Format 2 (`PS5ECAT2`, 2026-10-30) dodaje opisy gier ([GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md) §2); plik formatu 1 nie jest używany — następna synchronizacja pobiera katalog ponownie.
Szczegóły: [LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md) „Biblioteki z cache i gra offline”.
