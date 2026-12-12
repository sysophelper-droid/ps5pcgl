# GOG — konto, logowanie i biblioteka (część A)

[English version](en/GOG.md)

Stan: 2026-10-29, **zaimplementowane i przetestowane na hoście** (kopia drzewa `tree-gog-a`). Na konsoli nieuruchamiane —
odbiór w `docs/GOG_VERIFICATION.md` (próby G0–G4, G9). Projekt i źródła protokołu: `docs/research/GOG_DESIGN.md`.
Instalacja, uruchamianie, GOG Cloud i czas gry to **część B** ([GOG_INSTALL.md](GOG_INSTALL.md), [GOG_LAUNCH.md](GOG_LAUNCH.md),
[GOG_CLOUD.md](GOG_CLOUD.md)); obie części połączone 2026-10-29 (sekcja „Integracja A + B”).

## Co widzi gracz

- **Ustawienia → Konto GOG** (wiersz pod „Konto Epic Games”) i **Konta → Konto GOG** (trzeci wiersz z logo GOG).
  Wiersz pokazuje stan: „Nie połączono”, „Logowanie…”, nazwę konta GOG, „Ponowne łączenie…”, „Wylogowywanie…”.
  Kompilacja bez konta GOG nie pokazuje wiersza wcale.
- **Ekran „Konto GOG”** (`NAV_GOG`):
  - **„Zaloguj przez telefon”** (domyślne): konsola uruchamia jednorazową stronę w sieci domowej i pokazuje dwa kody QR —
    duży „Strona konsoli” (adres `http://<IP konsoli>:9030/g/<token>`, także jako tekst pod kodem) i mniejszy
    „Logowanie GOG” (strona `auth.gog.com`). Telefon otwiera stronę konsoli, wybiera „Zaloguj w GOG”, loguje się, kopiuje
    adres z paska przeglądarki (`https://embed.gog.com/on_login_success?…code=…`), wraca do karty konsoli, wkleja go
    i wybiera „Wyślij do konsoli”. Odliczanie „Strona działa jeszcze m:ss” (10 min) i licznik „nieudane próby: n/5”.
  - **„Zaloguj kodem…”** (zapas, gdy telefon jest w innej sieci): QR do logowania GOG i „Wpisz kod…” — klawiatura przyjmuje
    cały adres albo samą wartość po `code=` (do 511 B, licznik znaków). Zły tekst zostaje w polu z powodem
    („To nie jest adres z logowania GOG…”), odrzucony przez GOG kod daje „Kod odrzucony albo wygasł…”.
  - Zalogowany: „Konto: <nazwa>”, „Gry · DLC · bez wersji Windows”, data synchronizacji, „Synchronizuj bibliotekę”,
    „Wyloguj z GOG” (pytanie: sesja i dane biblioteki GOG zostaną usunięte; okładki i zainstalowane gry zostają).
  - Kody QR są ukryte, gdy kontroler jest odłączony (jak w Epic).
- **Biblioteka**: gry GOG dołączają do biblioteki zbiorczej z logo GOG; zakładka „GOG” z licznikiem pojawia się przy co
  najmniej dwóch platformach (jak Steam/Epic). DLC trafiają do „DLC i inne”. Gra bez wersji dla Windows jest widoczna
  z dopiskiem „Nieobsługiwane: brak wersji dla Windows.” i nie da się jej zainstalować.
- **Instalacja**: „Zainstaluj…”, „Sprawdź pliki”, aktualizacje, przenoszenie i odinstalowanie przez wspólną kolejkę
  (część B). Do integracji (część A osobno) było tu „wkrótce” — przełącznik `UI_GOG_INSTALL_READY` ma dziś wartość `1`.
  „Odinstaluj…” pyta jak dla Steam i Epic: „Nie” / „Usuń grę” / „Usuń grę i dane” — ostatnie usuwa też prefiks Wine
  (`prefixes/gog-<n>`), profile i stan Chmury GOG (`cloud/gog-<n>`) z konsoli; kopie w Chmurze GOG zostają
  (docs/GAME_DATA_CLEANUP.md).
- Pasek górny: plakietka GOG (Online / Offline / Łączenie… / Wylogowywanie… / Błąd) jak Steam i Epic.
- Aplikacja działa z **samym kontem GOG** (bez Steam i Epic): Konta → Konto GOG → logowanie → biblioteka, odświeżanie,
  restart bez sieci z biblioteką i okładkami z pamięci (`tests/test_gog_only_stack.py`).

## Decyzje

| Temat | Decyzja |
| --- | --- |
| Domyślne logowanie (§13.1 projektu) | Strona w sieci lokalnej (`lan_paste`) — decyzja koordynatora. Klawiatura („Zaloguj kodem…”, `UI_PTEXT_GOG_CODE = 66`) jest zapasem. |
| `User-Agent` (§13.2) | Bez zmian po etapie 1: `GOG_USER_AGENT` = `GOGGalaxyClient/2.0.75.1 (Windows_32bit)` (**UNVERIFIED** wersja) w jednym miejscu (`gog_auth.h`). |
| Wymiana kodu ze strony LAN | Na wątku strony (instancja nie jest dotykana): `gog_auth_code_extract` + `gog_auth_exchange_code` z terminem 18 s; token przechodzi do wątku konta pod blokadą (`provider_gog.c`, „handoff”). Telefon dostaje odpowiedź po wymianie (≤ ~20 s), konsola pokazuje „Sprawdzanie kodu z telefonu…” (`CONNECTING`). |
| Nieudane próby | Strona liczy złe POST (zły kształt, inny host, kod odrzucony przez GOG); 5 → strona zamknięta, konto `DENIED`, błąd „Za dużo nieudanych prób”. Brak odpowiedzi GOG na czas (sieć) nie jest liczony („Sprawdź ekran konsoli”). |
| Bind i podsieć | Strona słucha tylko na adresie IPv4 konsoli (`np_local_ipv4`: trasa domyślna, bez wysyłania pakietu); adres musi być prywatny (RFC 1918 albo link-local), telefon — w tej samej sieci /24. Inaczej: brak strony („Strona w sieci lokalnej nie wystartowała. Wybierz »Zaloguj kodem…«”). |
| Porty | 9030, przy zajętym kolejne do 9039 (`LAN_PASTE_PORT`/`LAN_PASTE_PORTS`). |
| Sesja | `GOGS1` w `session_store(PROVIDER_GOG)` (etap 1). Access token tylko w RAM; po starcie odświeżenie (`RECONNECTING` → `SIGNED_IN`), co 30 s kontrola i odnowienie 5 min przed wygaśnięciem, ponowienia 5/10/20/40/60 s, odrzucony refresh → `INVALID` (dane logowania usunięte, część GOG znika z biblioteki, pliki cache zostają dla tego konta). |
| Restart | Jak Epic: biblioteka z pamięci (`metadata-gog.bin`) od razu, bez synchronizacji przy starcie (chyba że „Synchronizuj biblioteki przy starcie”). |
| Synchronizacja | `userData.json` (nazwa + `checksum.games`) → ta sama suma i `gog-catalog.bin` młodszy niż 24 h = brak dalszych żądań (**UNVERIFIED**, czy suma zmienia się przy każdym zakupie — doba ogranicza nieaktualność). Inaczej: `getFilteredProducts` (strony) → `user/data/games` (posiadane id; brakujące dopisywane jako kandydaci DLC) → metadane z `gog-catalog.bin` (≤ 30 dni) → `products?ids=` tylko dla reszty (partie po 50) → posiadane spoza listy, które nie są DLC (filmy, pakiety, dodatki), odpadają → klasyfikacja. |
| Mapowanie | `ContractApp`: `appid = GAME_ID(PROVIDER_GOG, n)` z rejestru `gog-ids.bin`; `app_type` 0 gra / 1 DLC; `source_type` `game` / `dlc` / `no_windows`; czas gry: brak danych (`has_playtime 0`). |
| Okładki | Tabela adresów grafik w procesie, związana z `user_id`, odtwarzana po restarcie z `gog-catalog.bin` + `gog-ids.bin` (bez osobnego pliku jak `epic-art.bin`). Miniatura: `images.logo2x` (poziome), a gdy go brak — `image` z listy + **`GOG_COVER_SUFFIX` = `_196.jpg`** (**UNVERIFIED**, jedna stała w `provider_gog.h`). Szczegóły: `logo`, potem `tile`; tło: `background`. Tylko hosty `images-1..4.gog.com`, `images.gog.com`, `images.gog-statics.com`, bez tokenu. |
| Wylogowanie | GOG nie ma unieważnienia tokenu używanego przez klientów — sesja jest zapominana lokalnie: bariera `begin_logout` → usunięcie danych logowania → `metadata-gog.bin` i `gog-catalog.bin` usunięte → `finish_logout`. Zostają: rejestr `gog-ids.bin` (numery zainstalowanych gier), okładki, wybory okładek, `titles.bin`. |
| „Wyczyść cache” | Usuwa też `gog-catalog.bin` i `metadata-gog.bin` (biblioteka w RAM zostaje). |
| „Galaxy” | Pole `UiGameDetail.galaxy` i tekst w szczegółach: „Gra korzysta z GOG Galaxy — osiągnięcia i gra sieciowa przez GOG są niedostępne.” (§4.3). Flagę ustawi część B z PE zainstalowanej gry (`PE_IMPORT_GOG_GALAXY`). |

## Granica części A i B (kontrakt)

Część B (instalacja, start, Cloud, czas gry) korzysta z konta przez `gog_account.h` (każdy wątek, bez blokowania):

```c
int gog_account_ready(GogAccount *);                    /* 1: zalogowane, access token ważny jeszcze >= 60 s */
int gog_account_session(GogAccount *, GogToken *out);   /* 0 kopia (access, refresh, user_id, username) / -1 ENOTCONN; wywołujący czyści gog_token_wipe */
const char *gog_account_facts_dir(GogAccount *);        /* katalog prywatny (= store_dir z gog_account_create) */
```

- Rejestr `gog-ids.bin` (`GOG_REGISTRY_FILE`, blokada `gog-ids.lock`) leży w `gog_account_facts_dir()` =
  `app_paths_private_root()`. `GAME_ID` → id produktu: `gog_registry_load(dir,&reg)` + `gog_registry_key(reg,id)` (tekst)
  albo `gog_registry_product(reg,id)`; numery nigdy nie wracają, plik przeżywa wylogowanie. Format `GGID` v1 — bez zmian.
- `gog-catalog.bin` (ten sam katalog) zawiera fakty synchronizacji (flagi, DLC → gra, grafiki) i jest związany z kontem
  (SHA-256 `gog-catalog:` + `user_id`); `gog_catalog_load(dir, user_id, …)`.
- Jeden przełącznik w UI: **`UI_GOG_INSTALL_READY`** (`src/ui_model.h`, po integracji `1`). `1` włącza „Zainstaluj…” dla gier GOG
  w `app_shell.c` i zdejmuje blokadę `UI_INTENT_INSTALL` w `ui_bridge.c`; reszta (kolejka, start) to `download_manager.c`
  i `game_launch.c` części B. `download_manager.c` i `game_launch.c` nie były zmieniane w części A.
- `video_ps5.c` tworzy `GogAccount *gog` zaraz po Epic i niszczy go po Epic, przed klientami sieci — tam koordynator
  podłącza `DownloadGogOps` / `GameLaunchOps.gog_*` części B.

## Moduły

| Plik | Rola |
| --- | --- |
| `src/net_platform.c/.h` | `np_listen_tcp` (bind tylko na podany adres, nigdy `0.0.0.0`), `np_accept_timeout`, `np_local_ipv4`; na PS5 `sceNetBind/Listen/Accept/Getsockname` (są w `libSceNet.so` SDK v0.44), na hoście POSIX |
| `src/lan_paste.c/.h` | jednorazowa strona LAN (wspólna dla przyszłych platform) |
| `src/provider_gog.c/.h` | `ProviderOps` GOG, logowanie stroną LAN i kodem, biblioteka → `ContractApp`, okładki |
| `src/gog_account.c/.h` | wątek konta, stan dla UI, kopia sesji, diagnostyka `gog.*` |
| `src/gog_library.c/.h` | + `gog_parse_owned`, `gog_library_owned`, `gog_library_sync`, `gog_library_progress`, `gog_catalog_save/load/clear` |
| `src/qr_code.c/.h` | + `qr_generate_lan` (ściśle `http://IPv4:port/g/<26 znaków base32>`) |
| UI | `ui_model.h` (`UiGog`, `UI_GOG_*`, `UI_INTENT_GOG`, `UI_PTEXT_GOG_CODE`, `UI_NOTICE_SIGN_IN_GOG`/`GOG_SOON`), `navigation` (`NAV_GOG`), `app_shell` (wiersze, klawiatura, potwierdzenie, odświeżanie, synchronizacja przy starcie, bramka „Zaloguj się do GOG”), `ui_bridge(_net)`, `ui_screens(_system)` |
| `src/diagnostics.*`, `scripts/diagnostics.py` | `gog.state`, `gog.auth`, `gog.library`, `gog.lan` |
| `scripts/ps5.py` | `gog_account.c`, `provider_gog.c`, `lan_paste.c` poza payloadem nieinteraktywnym |

**Okładki SteamGridDB (2026-10-29):** poziome logo GOG można zastąpić pionową siatką SteamGridDB — ręcznie w „Okładka…”
(wyszukanie po tytule, „Szukaj inną nazwą…”) albo automatycznie ustawieniem „Okładki SteamGridDB dla GOG i Epic” (tylko
jednoznaczne tytuły). Szczegóły i próby S1–S5: `docs/GAME_COVERS.md`, sekcja „SteamGridDB dla gier spoza Steam”.

## Strona w sieci lokalnej — bezpieczeństwo

- Adres `/g/<token>`: 128 bitów z `np_random`, base32 (26 znaków), porównanie w stałym czasie, czyszczony przy zamknięciu;
  każde logowanie ma nowy token. Inna ścieżka: `404` bez treści (bez różnicy „prawie dobry”).
- Działa tylko, gdy ekran pokazuje QR: koniec po przyjęciu kodu, po 10 min, po 5 złych POST, po 30 połączeniach, po
  „Anuluj logowanie”, „Zaloguj kodem…”, wylogowaniu i zamknięciu aplikacji. Gniazdo zamykane, port zwalniany.
- Limity: nagłówki 4 KiB (`431`), ciało 2 KiB (`413`), `chunked` (`411`), `Expect` (`417`), 5 s na żądanie (`408`),
  jedno połączenie naraz, `Connection: close`.
- Nagłówki: `Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'`,
  `Referrer-Policy: no-referrer`, `Cache-Control: no-store`, `X-Frame-Options: DENY`, `X-Content-Type-Options: nosniff`;
  link do GOG z `rel="noreferrer noopener"`.
- Strony są stałe (po polsku, bez JS); wklejony tekst nigdy nie wraca w odpowiedzi ani w logach. Diagnostyka `gog.lan`
  ma tylko liczniki i kody.
- Świadome ryzyko (§1.4 pkt 7): HTTP w sieci domowej można podsłuchać; kod jest jednorazowy i wymieniany od razu.
  Ekran ostrzega przed siecią publiczną.

## Diagnostyka (stałe kody, bez sekretów)

| Zdarzenie | `result` | `error` |
| --- | --- | --- |
| `gog.state` | stan `PROVIDER_AUTH_*` 0–9 | stan zapisu `PROVIDER_STORE_*` 0–4 |
| `gog.auth` | etap `GOG_AUTH_STAGE_*` 1–5, 10 (start strony LAN) | kod `GOG_AUTH_E_*`/`STEAM_IO_*`/errno; `100+etap` z kodem HTTP |
| `gog.library` | 1 start, 2 ok, 3 błąd, 4 cache wczytany, 5 brak cache, 6 dołączono, 7 błąd dołączenia, 8 —, 9 pominięte, 10 wylogowanie, 11 zapis cache, 12 bez metadanych, 13 skrót `checksum.games`, 14 „Wyczyść cache”, 20–23 ślady dostawcy (biblioteka, rejestr, token, katalog), 51 gry, 52 DLC, 53 bez Windows | liczba / errno / kod |
| `gog.lan` | 1 start (`error` = port − 9000), 2 odrzucone połączenia, 3 zły token, 4 złe POST, 5 kody odrzucone przez GOG, 6 przyjęty, 7 wygasła, 8 błąd gniazda, 9 zablokowana, 10 przekroczone limity | licznik / errno |

Nigdy: tokeny, kody, `user_id`, nazwa, e-mail, id produktów, tytuły, adres strony, adres IP telefonu.

## Integracja A + B (2026-10-29, tylko host)

Części A (konto, biblioteka, UI) i B (instalacja, start, Cloud, czas gry) powstały równolegle w kopiach drzewa i zostały
połączone trzema drogami razem z etapem 2 gier lokalnych ([LOCAL_GAMES.md](LOCAL_GAMES.md) §11). Podłączenie:

- `video_ps5.c`: `DownloadGogOps {gog, gog_account_ready, gog_account_session, gog_account_facts_dir(gog)}` w
  `DownloadConfig.gog`; menedżer pobierania niszczony przed kontem GOG (jak Epic).
- `ui_bridge_net.c`: `GameLaunchOps.gog_session` (tylko Cloud i czas gry — start nie wymaga konta),
  `gog_playtime_set_transport(gog_cloud_http)` + `download_set_gog_playtime_hook(gog_playtime_after_session)` przy
  `ui_bridge_net_set_gog`; gotowość konta dla wysyłki po sesji: `provider_ready` z menedżera, w zapasie model konta.
- `UI_GOG_INSTALL_READY 1`.
- **„Galaxy”**: instalacja zapisuje `GOG_INFO_GALAXY` w `gog-game.bin`, gdy gra zawiera `Galaxy.dll`/`Galaxy64.dll`
  (dowolna wielkość liter); skan zainstalowanych przenosi flagę w polu `DownloadAppState.epic_eos`, a szczegóły gry
  pokazują „Gra korzysta z GOG Galaxy — osiągnięcia i gra sieciowa przez GOG są niedostępne.”.
- Numery w enumach po połączeniu: `NAV_META` 28, `NAV_GOG` 29; `UI_PTEXT_LOCAL_NAME` 66, `UI_PTEXT_LOCAL_QUERY` 67,
  `UI_PTEXT_GOG_CODE` 68 (projekt zakładał 66 — wartość nie jest nigdzie zapisywana).
