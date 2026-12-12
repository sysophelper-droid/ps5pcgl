# GOG Cloud i czas gry

[English version](en/GOG_CLOUD.md)

Stan: etap 2 (2026-10-29), **tylko host**. Projekt: `docs/research/GOG_DESIGN.md` §5–6. Kod: `src/gog_cloud.c`,
wątek GOG Cloud w `src/download_manager.c` (`gog_cloud_run`), `src/gog_playtime.c`.

## Przebieg synchronizacji

Ten sam przepływ UI co Steam i Epic Cloud (`download_cloud_sync/resolve/dismiss/status`, przed startem i po sesji, lista
oczekujących wysyłek `cloud-pending.bin`). Wątek dostawcy (ten sam co Epic Cloud, jedna synchronizacja naraz):

1. `gog-game.bin` → `clientId` i produkt. Brak `clientId` = „Ta gra nie zapisuje stanu w chmurze GOG.”
2. Kopia sesji konta (`DownloadGogOps.session`) → `clientSecret` z meta zainstalowanego buildu (builds + meta; **nigdy na
   dysku**, czyszczony zaraz po użyciu) → token klienta gry (`gog_auth_game_token`: refresh token konta,
   `without_new_session=1`; token gry i `user_id` tylko w RAM).
3. `remote-config.gog.com/components/galaxy_client/clients/{clientId}?component_version=2.0.45` →
   `content.Windows.cloudStorage`: `enabled: false` = brak chmury; brak `locations` = `__default`
   (`%LocalAppData%/GOG.com/Galaxy/Applications/<clientId>/Storage/Shared/Files`); ≤ 16 lokalizacji.
4. Lokalizacje w prefiksie gry (`prefixes/gog-<n>/drive_c/users/prospero/…`): `<?INSTALL?>` (folder gry),
   `<?SAVED_GAMES?>` (`Saved Games`), `<?APPLICATION_DATA_LOCAL?>`/`%LocalAppData%` (`AppData/Local`),
   `<?APPLICATION_DATA_LOCAL_LOW?>`, `<?APPLICATION_DATA_ROAMING?>`/`%AppData%`, `<?DOCUMENTS?>` (`Documents`),
   `%USERPROFILE%`. Istniejące foldery dopasowujemy bez względu na wielkość liter; nieznana zmienna, `..`, `:` → błąd
   mapowania.
5. Lista `cloudstorage.gog.com/v1/{user_id}/{clientId}` (404 = pusta; wpis z hashem `aadd8693…` pomijany; tylko nazwy
   `<lokalizacja>/<ścieżka względna>` znanych lokalizacji), skan lokalny (MD5 treści), linia bazowa.
6. Decyzja dla całej gry:
   - bez linii bazowej: tylko konsola → wysłanie, tylko chmura → pobranie, obie strony z zapisami → **konflikt**;
   - z linią bazową: zmiana tylko po jednej stronie → przesłanie tej strony, obie → **konflikt**, żadna → aktualne.
   Konflikt = `DL_CLOUD_DECISION` i ekran wyboru („Zachowaj konsolę” = wysłanie, „Zachowaj chmurę” = pobranie). Wybór
   uruchamia synchronizację ponownie z wymuszonym kierunkiem.
7. **Wysłanie**: `PUT …/{lokalizacja}/{ścieżka}` (ścieżka zakodowana `%XX`), treść gzip (deflate stałym Huffmanem,
   `mtime 0`), nagłówki `Content-Encoding: gzip`, `Etag` = MD5 treści gzip, `X-Object-Meta-LocalLastModified` (ISO UTC),
   `User-Agent` i `X-Object-Meta-User-Agent` Galaxy; tylko pliki zmienione od linii bazowej. `DELETE` plików usuniętych
   na konsoli.
8. **Pobranie**: `GET` (gzip rozpakowany, CRC-32 i rozmiar sprawdzone), staging w `cloud/gog-<n>/work`, kopia
   zastępowanych i usuwanych plików w `cloud/gog-<n>/backup`, dopiero potem przeniesienia; pliki konsoli, których nie ma
   w chmurze, trafiają do `backup/` i znikają; `mtime` z `X-Object-Meta-LocalLastModified`.
9. Po przesłaniu: ponowna lista (hashe chmury naszych plików) i skan → nowa linia bazowa.

## Linia bazowa `GCB1`

`cloud/gog-<n>/gog-baseline.bin`: `GCB1`, FNV-1a `user_id` (zapis innego konta = brak linii), liczba, wpisy {nazwa, MD5
treści lokalnej, `hash` chmury (MD5 gzip po stronie chmury), rozmiar}, CRC-32. Hash chmury i MD5 pliku są różne (gzip),
dlatego pamiętamy oba. **UNVERIFIED**: czy chmura zwraca w `hash` nasz `Etag` (próba G8) — algorytm tego nie zakłada.

## Limity

`GOG_CLOUD_MAX_FILES` 10 000, `GOG_CLOUD_MAX_BYTES` 512 MiB, `GOG_CLOUD_FILE_MAX` 256 MiB (bufor odpowiedzi rośnie wg
`Content-Length`/podwajania, nie jest rezerwowany z góry), lista 4 MiB, `remote-config` 256 KiB, ścieżka 1024 B,
głębokość 32.

## Diagnostyka

`cloud.failed 60 + etap` (1 token/sekret, 2 remote-config, 3 lista, 4 pobranie, 5 zapis lokalny, 6 skan/mapowanie,
7 wysłanie, 8 usunięcie, 9 linia bazowa) z wartością = status HTTP albo kod `GOG_CLOUD_E_*`; `cloud.stage 70 + werdykt`
(0 brak, 1 aktualne, 2 pobranie, 3 wysłanie, 4 konflikt) z liczbą przesłanych plików. Nigdy tokeny, `user_id`,
`clientId`/sekret, nazwy plików.

## Czas gry (`gog_playtime.c`)

- Start gry: wpis kolejki `gog-playtime-queue.bin` (prywatny katalog; produkt, sesja runtime); koniec sesji: czasy z
  dziennika sesji (jak Epic). Sesja < 60 s albo > 24 h — usuwana (bez zmyślonych danych).
- Po sesji (wątek GOG Cloud, `DL_CLOUD_AFTER_SESSION`) hook `download_set_gog_playtime_hook(gog_playtime_after_session)`
  wysyła zamknięte wpisy: `POST gameplay.gog.com/games/{produkt}/users/{user_id}/sessions`
  `{"session_date": <start>, "time": <minuty>}`. 2xx usuwa; 401/403 zatrzymuje (wpis zostaje); 429/5xx/transport
  zostawia (`attempts`, po 10 usuwany); inne 4xx usuwa. Kolejka ≤ 64, wiek ≤ 30 dni, otwarte wpisy ≤ 2 dni.
- Odczyt `time_sum` (`gog_playtime_read`, 404 = brak danych, nie zero) dla biblioteki zostaje dla integracji konta (część A).
- Transport: `gog_playtime_set_transport(gog_cloud_http)` (aplikacja); bez niego wysyłki czekają.
- **Ograniczenie**: przy Cloud wyłączonej w profilu gry hook nie biegnie (Epic ma `epic_account_playtime_after_session`
  w `ui_bridge_net.c`; dla GOG to zadanie części A / koordynatora).

## Testy hosta

- `tests/test_gog_cloud.py` (3 testy przez download manager i fałszywe `auth.gog.com`, `remote-config.gog.com`,
  `cloudstorage.gog.com`): pierwsza wysyłka (gzip, nagłówki), aktualne, pobranie z kopią i usunięciem, `DELETE`, konflikt +
  oba wybory, konflikt pierwszej synchronizacji, `enabled: false`, `__default`, brak konta.
- `tests/test_gog_playtime.py` (3 testy): kolejka, POST, odmowy, limity, odczyt i parser.

## Próby PS5

| Próba | Kroki | Kryterium |
| --- | --- | --- |
| **G8** Cloud | gra GOG z chmurą → zapis → wyjście → (PC z Galaxy, jeśli jest) | wysłanie po sesji; na PC widać zapis; zmiana na PC → pobranie przed startem; konflikt → ekran wyboru; sprawdzić, czy `hash` listy = nasz `Etag` |
| **G8b** Czas gry | sesja ≥ 2 min z kontem | po sesji `POST` 201 (w logach tylko kody), czas widoczny w Galaxy/GOG |
