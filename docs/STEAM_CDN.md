# Klient CDN Steam i przetwarzanie fragmentów — zadanie 42 (WP-C)

[English version](en/STEAM_CDN.md)

Stan 2026-10-25: **zaimplementowane i sprawdzone na hoście** (testy ASan/UBSan, próba na
prawdziwym CDN Steam z Maca). Na PS5 jeszcze nieuruchomione — lista prób w
STEAM_CDN_VERIFICATION.md. Podstawa protokołu:
STEAM_DEPOT_PROTOCOL.md §3, §5, §7, §8, §10.

## Zakres

| Plik | Rola |
| --- | --- |
| `src/steam_cdn.c` | klient HTTP/1.1 keep-alive nad `steam_transport` (TLS 1.2, publiczny pakiet CA), ścieżki CDN, `steam_chunk_process` |
| `src/steam_cdn.h` | kontrakt wspólny + rozszerzenia WP-C zgodne wstecz (sekcja „API”) |
| `src/steam_lzma.{c,h}` | jedyna jednostka kompilująca LZMA SDK 25.01 (`LzmaDec`), dekoder surowego LZMA1 dla „VZa” |
| `src/steam_zstd.{c,h}` | jedyna jednostka kompilująca dekompresor zstd v1.5.7 dla „VSZa” |
| `third_party/lzma/`, `third_party/zstd/` | dokładne pliki upstream + `UPSTREAM.json` (SHA-256 każdego pliku) |
| `scripts/network_deps.py` | `verify_vendor()` — kontrola sum miniz, LZMA i zstd przy każdym budowaniu TLS/natywnym |

Moduł nie wysyła sieciowo niczego poza żądaniami `GET` do hosta CDN, nie zapisuje na dysk
i nie emituje diagnostyki (robi to wywołujący — menedżer pobierania WP-D, tabela niżej).
Wszystkie pliki mają prefiks `steam_`, więc nieinteraktywny payload je pomija; wariant
interaktywny i natywny kompilują je automatycznie. Brak wywołań `sce*`.

## API

```c
SteamCdn *steam_cdn_create(const SteamCdnServer *server,atomic_int *cancelled); /* bez łączenia */
void steam_cdn_destroy(SteamCdn *cdn);
int steam_cdn_get(SteamCdn *cdn,const char *path,size_t limit,unsigned char **body,size_t *size,int *status);
int steam_cdn_get_into(SteamCdn *cdn,const char *path,unsigned char *buffer,size_t capacity,size_t *size,int *status); /* rozszerzenie */
unsigned steam_cdn_retry_after(const SteamCdn *cdn);                              /* rozszerzenie */
void steam_cdn_stats(const SteamCdn *cdn,SteamCdnStats *out);                     /* rozszerzenie */
int steam_cdn_manifest_path(uint32_t depot,uint64_t gid,uint64_t code,char *out,size_t capacity);
int steam_cdn_chunk_path(uint32_t depot,const unsigned char sha[20],char *out,size_t capacity);
int steam_chunk_process(const unsigned char *data,size_t size,const unsigned char key[32],
                        const SteamChunkRef *ref,unsigned char *scratch,unsigned char *out);
int steam_chunk_process_inplace(unsigned char *data,size_t size,const unsigned char key[32],
                                const SteamChunkRef *ref,unsigned char *out);          /* rozszerzenie 2026-10-25 */
#define STEAM_CHUNK_MAX_SIZE (16u*1024u*1024u)                                     /* rozszerzenie */
```

Jeden `SteamCdn` = jedno trwałe połączenie; jeden obiekt na wątek pobierania (obiekt nie jest
współdzielony między wątkami). `cancelled` jest sprawdzane w każdej pętli IO.

### Zachowanie `steam_cdn_get` / `steam_cdn_get_into`

- Ścieżka musi zaczynać się od `/depot/`, mieć 8–2048 znaków ASCII `0x21..0x7e` (bez spacji,
  CR/LF). Token CDN (`?token`) można dopisać do ścieżki. Złe argumenty: `STEAM_IO_PROTOCOL`
  bez łączenia; `limit`/`capacity` 0 też.
- Połączenie powstaje leniwie przy pierwszym żądaniu. Przed ponownym użyciem sprawdzane jest,
  czy serwer go nie zamknął i nie przysłał niezamówionych bajtów (`steam_tls_pending`); jeśli
  tak — nowe połączenie (bez liczenia jako ponowienie).
- **Jedno ponowienie:** gdy ponownie użyte połączenie zostanie zamknięte, zanim przyjdzie
  pierwszy bajt odpowiedzi (wyścig z zamknięciem bezczynnego połączenia), żądanie jest wysyłane
  jeszcze raz na nowym połączeniu (`stats.reconnects`). Świeże połączenie, przerwanie w trakcie
  nagłówków lub ciała, przekroczenie czasu i anulowanie nie są ponawiane — decyduje WP-D
  (rotacja serwerów, research §7).
- Żądanie (minimalne nagłówki): `GET <ścieżka> HTTP/1.1`, `Host: <vhost>`,
  `User-Agent: PS5Steam/1`, `Accept: */*`, `Accept-Encoding: identity`, `Connection: keep-alive`.
- Host DNS/SNI/`Host:` = `vhost` (gdy pusty — `host`), zamieniony na małe litery, tylko
  `[a-z0-9.-]`, < 128 znaków. **Zawsze HTTPS:443**, także dla `https_support` „optional”
  (pole `https` jest ignorowane). Przegląd fali 4: `steam_native_cdn_servers` odrzuca serwery
  „unavailable”, serwery bez pola trafiają na koniec listy (`https` 0), a menedżer pobierania
  używa ich tylko, gdy żaden serwer HTTPS nie jest dostępny.
- Czasy: połączenie+TLS 10 s, nagłówki 10 s od wysłania, ciało 60 s od nagłówków (SteamKit).
- Odpowiedź: status `HTTP/1.0|1.1 NNN`, nagłówki ≤ 8 KiB i ≤ 64 linie, bez NUL/znaków
  sterujących, bez zawijania linii. Odrzucane (`STEAM_IO_PROTOCOL`): `Content-Length` razem z
  `Transfer-Encoding`, sprzeczne powtórzone `Content-Length`, kodowanie transferu inne niż
  `chunked`, `Content-Encoding` ≠ `identity` dla 2xx, statusy 1xx, ciało 2xx bez
  `Content-Length` i bez `chunked` (**nigdy nie czytamy „do zamknięcia”**). Przekroczenie
  nagłówków: `STEAM_IO_LIMIT`.
- **2xx:** `Content-Length` > `limit` → `STEAM_IO_LIMIT` przed czytaniem ciała (połączenie
  zamykane). `steam_cdn_get` przydziela dokładnie tyle bajtów, ile podał serwer (pamięć
  zarządzana; dla pustego ciała 1 bajt, `*size=0`); `limit` jest dodatkowo ograniczony do
  64 MiB. `chunked` jest akceptowane (z rozszerzeniami i ≤ 32 trailerami), z tym samym limitem.
  Decyzja: dokument projektu wymaga `Content-Length`; przyjmujemy też `chunked`, bo daje
  równie jednoznaczną granicę wiadomości (zakaz dotyczy ciał czytanych do zamknięcia). Prawdziwe
  CDN Steam w próbie hosta wysyłało `Content-Length`.
- **Inne statusy** (3xx/4xx/5xx): wynik 0, `*status` ustawiony, `*body=NULL`, `*size=0`.
  Ciało do 64 KiB jest odczytywane i odrzucane, aby połączenie zostało użyte ponownie;
  większe lub bez ramek — połączenie jest zamykane. `Retry-After` (sekundy, maks. 3600)
  dostępne przez `steam_cdn_retry_after()` (data HTTP → 0).
- `Connection: close` lub HTTP/1.0 bez `keep-alive` → zamknięcie po odpowiedzi.
- Kody: 0, `STEAM_IO_CANCELLED` (-2), `STEAM_IO_CERTIFICATE` (-3), `STEAM_IO_DNS` (-4),
  `STEAM_IO_TIMEOUT` (-5), `STEAM_IO_PROTOCOL` (-6), `STEAM_IO_LIMIT` (-7, także brak pamięci),
  `STEAM_IO_ERROR` (-1, zerwane połączenie). Po każdym błędzie połączenie jest zamykane, a
  `*status` = 0.

### Ścieżki

- `steam_cdn_manifest_path`: `/depot/<depot>/manifest/<gid>/5/<code>`; dla `code==0`
  `/depot/<depot>/manifest/<gid>/5` (zachowanie SteamKit; DepotDownloader traktuje kod 0 jako
  błąd — o tym decyduje wywołujący). `depot==0` lub `gid==0` → -1/`EINVAL`; za mały bufor →
  -1/`ENAMETOOLONG` i pusty wynik. Liczby dziesiętne bez znaku.
- `steam_cdn_chunk_path`: `/depot/<depot>/chunk/<40 znaków hex, małe litery>`.

### `steam_chunk_process`

Kolejność: kontrola rozmiarów → AES-256 (IV zaszyfrowany ECB w pierwszych 16 bajtach, reszta
CBC + PKCS#7, `steam_symm_decrypt`) → rozpoznanie formatu → dekompresja dokładnie do
`size_original` → Adler-32 z ziarnem 0 == `ref->checksum` → SHA-1 == `ref->sha`.

| Warunek | Wynik |
| --- | --- |
| `size_original` 0 lub > `STEAM_CHUNK_MAX_SIZE` | `STEAM_IO_PROTOCOL`, `out` nietknięty (rozmiar bufora nieznany) |
| `size` ≠ `size_compressed`, `size` < 32, nie wielokrotność 16, > 16 MiB | `STEAM_IO_PROTOCOL` |
| zły klucz / PKCS#7 / tekst jawny < 16 B / nieznany magic | `STEAM_IO_PROTOCOL` |
| „VSZa” | `VSZa` + CRC-32 + ramka(i) zstd + CRC-32 + u32 rozmiar (== `size_original`) + u32 nieznane (ignorowane) + `zsv`; suma rozmiarów treści zadeklarowanych we wszystkich ramkach (`ZSTD_findDecompressedSize`, ramki pomijalne = 0) różna od `size_original` → odrzucenie przed dekodowaniem; całe wejście musi być ciągiem pełnych ramek (dozwolone ramki pomijalne na początku i na końcu oraz kilka ramek z danymi) |
| „VZa” | `VZa` + 4 B (CRC/znacznik czasu, ignorowane) + 5 B właściwości LZMA + surowy strumień + CRC-32 + i32 rozmiar (== `size_original`) + `zv`; `lc+lp ≤ 8`; rozmiar słownika z właściwości nie jest przydzielany (bufor wyjścia = słownik); dopasowanie przecinające koniec wyjścia jest obcinane jak w SteamKit; nadmiar wejścia po wypełnieniu wyjścia tolerowany (integralność zapewnia Adler+SHA-1) |
| „PK\3\4” | ZIP z dokładnie jednym wpisem (EOCD, katalog centralny, nagłówek lokalny), metoda 0 lub 8, bez szyfrowania i ZIP64, rozmiar = `size_original`, deflate musi zużyć dokładnie `comp_size` (miniz `tinfl` z `steam_inflate.c`) |
| brak pamięci budżetu na kontekst dekodera | `STEAM_IO_LIMIT` |
| każdy inny błąd | `STEAM_IO_PROTOCOL`, `out` wyzerowany (`size_original` bajtów) |

Kopia żądania HTTP (ścieżka może zawierać kod żądania manifestu lub token CDN `?token`) jest
czyszczona (`mbedtls_platform_zeroize`) zaraz po wysłaniu; moduł niczego nie loguje.

CRC-32 z kontenerów VZa/VSZa nie jest liczone (jak w SteamKit, `verifyChecksum:false`);
Adler-32 i SHA-1 z manifestu są silniejszą kontrolą. Bufory: `data` = `size_compressed`,
`scratch` = `size_compressed` (odszyfrowany kontener), `out` = `size_original`; nie mogą się
nakładać. Zawartość gry nie jest sekretem, więc `scratch` nie jest czyszczony; klucz nie jest
kopiowany (kopie IV/kontekstu AES czyści `steam_crypto.c`).

## Pamięć i wydajność

- `SteamCdn` ≈ 8,6 KiB pamięci zarządzanej (bufor nagłówków 8 KiB). Kontekst TLS i parsowanie
  145 certyfikatów CA przy każdym nowym połączeniu są poza budżetem (mbedTLS, libc) — keep-alive
  ogranicza to do jednego razu na połączenie.
- Dekoder LZMA: tablica prawdopodobieństw ≈ 28 KiB (lc+lp=4), maks. ≈ 400 KiB (lc+lp=8).
  zstd: kontekst ≈ 95–160 KiB tworzony i zwalniany na każdy fragment (kontrakt nie ma kontekstu
  wątku; koszt mały wobec dekompresji ~1 MiB). PK: `tinfl_decompressor` ≈ 11 KiB z budżetu.
  Wszystko zwalniane przed powrotem — licznik `memory_budget` wraca do 0 (testy).
- Na wątek pobierania: `SteamCdn` + 2 × `size_compressed` + `size_original` (typowo ~3 MiB dla
  fragmentów 1 MiB) + kontekst dekodera chwilowo. 4–8 wątków mieści się w zapasie z
  CODEBASE_MAP §5 tylko po zmniejszeniu cache okładek (WP-D).
- `steam_chunk_process_inplace` (potok menedżera pobierania): to samo, ale odszyfrowuje w miejscu
  (`steam_symm_decrypt_inplace`: IV z ECB, potem CBC z wejściem = wyjściem, co Mbed TLS dopuszcza;
  tekst jawny od bajtu 16) — bez bufora `scratch`, zawartość `data` jest niszczona. Test
  `test_steam_chunk` porównuje oba warianty na każdym przypadku (wynik i wyjście identyczne).
- Przepustowość hosta (M-seria, `-O2`, 1 MiB, jeden wątek): VZa ≈ 43 MiB/s, VSZa (bloki surowe,
  czyli głównie AES+SHA-1+Adler) ≈ 255 MiB/s (wcześniej 133 MiB/s z programowym AES).
  Sprzętowe AES (2026-10-25, `tls_config.h`): na PS5 `MBEDTLS_AESNI_C` + `MBEDTLS_AES_USE_HARDWARE_ONLY`
  (cel `x86_64-sie-ps5` = Zen 2 predefiniuje `__AES__`/`__PCLMUL__`; brak CPUID i programowego AES;
  GCM przez PCLMUL), na hoście Apple arm64 `MBEDTLS_AESCE_C`, inne hosty bez zmian. Ścieżka AES-NI
  jest sprawdzana testem na hoście: ta sama konfiguracja zbudowana dla x86-64 (`-maes -mpclmul`)
  uruchamiana pod Rosettą 2 (wektory SteamKit). Biblioteki TLS są w `.toolchain/tls/<cel>` z kluczem
  sumy `tls_config.h`: `python3 scripts/network_deps.py build host ps5` przebudowuje obie.

## Diagnostyka (dla wywołującego, WP-D)

Moduł nie emituje zdarzeń. Proponowane kody dla istniejących zdarzeń `depot.failed` i
`download.state` (bez ścieżek, hostów, SHA, kluczy):

| Zdarzenie | `result` (etap) | `error` |
| --- | --- | --- |
| `depot.failed` | 4201 połączenie z CDN | `STEAM_IO_*` (-1…-8) |
| `depot.failed` | 4202 odpowiedź HTTP (ramki, limity, czas) | `STEAM_IO_*` |
| `depot.failed` | 4203 status HTTP ≠ 2xx | status (100…599) |
| `depot.failed` | 4204 przetwarzanie fragmentu | `STEAM_IO_PROTOCOL` / `STEAM_IO_LIMIT` |
| `depot.failed` | 4205 pobieranie manifestu | `STEAM_IO_*` lub status |
| `download.state` | 4210 ponowienie keep-alive | `stats.reconnects` |

## Biblioteki zewnętrzne

| Biblioteka | Wersja | Licencja | Pliki | Archiwum (SHA-256) |
| --- | --- | --- | --- | --- |
| LZMA SDK (7-Zip) | 25.01, commit `5e96a8279489832924056b1fa82f29d5837c9469` | public domain (nagłówki plików) | `LzmaDec.c/.h`, `7zTypes.h`, `Precomp.h`, `Compiler.h`, `License.txt` | `723adfb79067f4f6611a12228017f8528a617b23ec5e1b55273732f534015069` (archiwum GitHub commitu) |
| zstd | v1.5.7, commit `f8745da6ff1ad1e7bab384bd1f9d742439278e99` | BSD-3-Clause (wybrana z BSD/GPL-2.0) | `lib/zstd.h`, `lib/zstd_errors.h`, 21 plików `lib/common`, 7 plików `lib/decompress`, `LICENSE` | `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3` (`zstd-1.5.7.tar.gz`, zgodne z oficjalnym `.sha256`) |

Sumy każdego pliku: `third_party/{lzma,zstd}/UPSTREAM.json`; `scripts/network_deps.py`
odrzuca zmieniony plik (`Changed pinned <lib> source`). zstd kompilowany z
`ZSTD_DISABLE_ASM` (bez `huf_decompress_amd64.S`), `ZSTD_LEGACY_SUPPORT=0`, `ZSTD_TRACE=0`
(bez słabych symboli), `ZSTD_STRIP_ERROR_STRINGS`, `DEBUGLEVEL=0` (asercje wyłączone, więc brak
importu `__assert` w wariancie natywnym; `lib/common/debug.c` jest vendorowany, ale nie jest
kompilowany — eksportowałby tylko globalny `g_debuglevel`). `ZSTD_malloc/calloc/free` (hook
`zstd_deps.h`) prowadzą do `memory_alloc/memory_calloc/memory_free`, a `XXH_NO_STDLIB` wyłącza
`malloc` w nieużywanych `XXH*_createState` — jednostka nie importuje `malloc`/`calloc`/`free`
z libc, a wszystkie jej symbole globalne mają prefiks `ZSTD_`/`HUF_`/`FSE_`/`ERR_` (test). Ostrzeżenia upstream wyciszone wyłącznie w
jednostkach `steam_lzma.c`/`steam_zstd.c` (`#pragma clang diagnostic`). Upstream nie wykonano
żadnych skryptów budowania. Odrzucone: xz/liblzma, `ZstdDec.c` z 7-Zip (research §8).

## Znane ograniczenia

- Brak obsługi przekierowań 3xx i `GetCDNAuthToken` — status trafia do wywołującego (WP-D:
  403 → token CM → ścieżka z `?token`, research §2.3).
- Brak HTTP/2, potokowania i kompresji transferu (niepotrzebne dla CDN Steam).
- Brak ponownego użycia sesji TLS między połączeniami (każde nowe połączenie = pełny handshake).
- Łatki binarne Steam (VZip „d”, `ContentDeltaChunks`) — poza zakresem (research §6.3).
