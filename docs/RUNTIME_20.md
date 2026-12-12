# Runtime `0.2.0-ps5steam.20` — teksty nakładki „gra nic nie pokazuje” w języku aplikacji (i kolejne pozycje)

[English version](en/RUNTIME_20.md)

Stan: 2026-11-15 (**tylko host**, pakiet zbudowany — §4, niewdrożony; aplikacja 1.1.5). Wcześniej: `0.2.0-ps5steam.19`
([RUNTIME_19.md](RUNTIME_19.md)); próby na konsoli: RUNTIME_20_VERIFICATION.md.

| Łatka | Co |
| --- | --- |
| fork **0058** (R1) | tytuł: nakładka z 0033 (zatrzymanie gry) pisze teksty z profilu (`[stall] text_<klucz>`) w języku aplikacji; wbudowany angielski zamiast polskiego; `{time}` wstawiane bez `printf`; czcionka 5×10 z polskimi wielkimi literami i znakami `" # % & ' * ; < = > [ \ ] _ { \| }`, składanie liter łacińskich do podstawowych, zawijanie wierszy |
| fork **0059** (R2) | Wine **1084**: start `winebrowser.exe` (ShellExecute adresu http/https) oddaje adres tytułowi przez sink zamiast błędu, gra widzi „uruchomioną przeglądarkę”; tytuł pokazuje adres jako kod QR (drugi kursor VideoOut przez nowy eksport `libvulkan.prx` `pw_videoout_overlay`), teksty na stronie menu HUD DXVK i pełny obraz, gdy swapchain stoi; Kółko / krótko Options + Create zamyka; koder QR Project Nayuki (MIT, rewizja aplikacji `3c6d0b3c`) |

Nowe możliwości w manifeście: **`stall_text`** (R1), **`url_open`** (R2). Wine: seria 194 łatek (R2 dodaje 1084); zmienione
moduły względem `.19`: `ntdll.prx` (sink, 1084) i `libvulkan.prx` (`pw_videoout_overlay`), reszta bajt w bajt jak w `.19`.

## 0. Kontrakt aplikacja ↔ runtime

Jak w `.19`: starszy runtime **odrzuca** nieznaną sekcję profilu, więc aplikacja zapisuje nowe wiersze **tylko przy
możliwości z manifestu**. Aplikacja bez obsługi `stall_text` ignoruje tę nazwę — runtime `.20` pokazuje wtedy angielski.

### 0.1 R1 — teksty nakładki zatrzymania (możliwość `stall_text`)

Sekcja profilu `[stall]` (opcjonalna, raz; każdy klucz raz; **tylko profil gry**, nie preset sterowania):

| Klucz | Angielski tytułu (wbudowany) | Kiedy | `{time}` |
| --- | --- | --- | --- |
| `text_first` | `Preparing the game… {time}` | gra jeszcze nic nie pokazała, 10 s od startu (na kółku ładowania) | najwyżej raz |
| `text_first_note` | `(the first start can take a few minutes)` | wiersz pod `text_first` | nie wolno |
| `text_frozen` | `The game has not responded for {time}` | łańcuch wymiany stanął na 10 s (czarny ekran) | najwyżej raz |
| `text_close` | `Options + Create (hold 1 s) — quit the game` | ostatni wiersz, gdy `[overlay] menu` wyłączone | nie wolno |
| `text_close_menu` | `Options + Create: hold 1 s — quit the game, short press — game menu (while the game draws)` | ostatni wiersz przy `[overlay] menu = on` | nie wolno |

- **Wartość**: 1–127 B poprawnego UTF-8 (bez form nadmiarowych, bez surogatów, ≤ U+10FFFF), bez znaków sterujących
  (C0, DEL, C1 U+0080–U+009F). `{time}` w kluczu, który go nie przyjmuje, `{time}` dwa razy, zła wartość, nieznany klucz,
  powtórzony klucz lub sekcja → **profil odrzucony** (jak każda literówka). Reguła jest w nagłówku `src/pw_stall_text.h`
  forka (`pw_stall_text_valid`), aplikacja ma tę samą (`runtime_stall_text_ok`).
- **`{time}`** (dokładnie ten napis, małe litery) → `M:SS` (minuty bez górnej granicy, np. `0:12`, `12:05`, `180:07`):
  w `text_first` czas od startu gry, w `text_frozen` od ostatniej klatki. Tytuł **nigdy nie podaje tekstu z profilu do
  `printf`** — `pw_stall_format` kopiuje go bajt po bajcie i wstawia czas w miejsce pierwszego `{time}`; inne nawiasy
  klamrowe i znaki `%` zostają dosłownie. Brak `{time}` → wiersz bez czasu.
- **Brak klucza / brak sekcji** → angielski tytułu dla tego klucza (każdy osobno). **Zmiana zachowania względem `.19`**:
  wbudowany tekst był polski, teraz jest angielski; aplikacja z obsługą `stall_text` wpisuje teksty w języku aplikacji.
- **Wiersz zamykania** zgadza się z nakładką `.19` (§0.5 [RUNTIME_19.md](RUNTIME_19.md)): przytrzymanie Options + Create
  przez 1 s zamyka grę zawsze; krótkie naciśnięcie otwiera menu tylko z `[overlay] menu = on` i tylko, gdy coś rysuje menu
  (HUD DXVK) — w trakcie zatrzymania gra nie rysuje klatek, więc menu otworzy się dopiero, gdy gra znów rysuje; stąd
  dopisek „(while the game draws)”. Bez `menu = on` tytuł pokazuje `text_close`.
- **Czcionka i znaki**: litery ASCII, cyfry, znaki `! ( ) + , - . / : ?` oraz (nowe) `" # % & ' * ; < = > [ \ ] _ { | }`,
  polskie `ąćęłńóśźż` i (nowe) `ĄĆĘŁŃÓŚŹŻ`, wielokropek `…`, pauza `—`. Inne litery łacińskie (U+00C0–U+017F) →
  litera podstawowa (`é` → `e`, `ß` → `s`), cudzysłowy typograficzne → proste, półpauza/minus → `-`, twarda spacja →
  spacja; reszta → `?` (znak 4-bajtowy to jeden `?`).
- **Długość na ekranie**: wiersz szerszy niż obraz zawija się na spacjach (najwyżej 3 wiersze na tekst; za długie słowo
  jest cięte). Obraz kółka 960×540: `text_first`/`text_frozen` ~52 znaki w wierszu, pozostałe ~79.
- **Log** (tylko liczby): `PW_WINE64 stall texts=<ile kluczy z profilu> menu=<0|1>` przy starcie gry, obok
  `PW_WINE64 stall watch …`. Teksty nie trafiają do logu.
- `[debug] env = PW_STALL_OVERLAY=0` dalej wyłącza nakładkę.

Przykład (aplikacja po polsku, gra DXVK z nakładką menu):

```ini
[overlay]
menu = on

[stall]
text_first = Przygotowywanie gry… {time}
text_first_note = (pierwsze uruchomienie może potrwać kilka minut)
text_frozen = Gra nie odpowiada od {time}
text_close = Options + Create (przytrzymaj 1 s) — zamknij grę
text_close_menu = Options + Create: przytrzymaj 1 s — zamknij grę, krótko — menu gry (gdy gra rysuje)
```

**Strona aplikacji (zrobione w tej pozycji):**

- `src/runtime_prospero.h/.c`: `RUNTIME_CAP_STALL_TEXT` (bit 25, nazwa `stall_text`), `RuntimeLaunchSpec.stall_text[5][128]`,
  `runtime_stall_text_keys`, `runtime_stall_text_ok`; spec sprawdzany niezależnie od możliwości (zły tekst =
  `RUNTIME_E_ARGUMENT`), `[stall]` zapisywane tylko przy `stall_text` i tylko z niepustymi tekstami.
- `src/game_launch.c` (`runtime19_spec`): przy `stall_text` pięć tekstów z katalogu i18n (`stall.first`, `stall.first_note`,
  `stall.frozen`, `stall.close`, `stall.close_menu` w `lang/pl.lang` i `lang/en.lang`, `@max = 127`) w języku aplikacji
  (`i18n_builtin_language`: polski albo angielski; katalog społeczności → angielski); tekst, którego tytuł by nie przyjął,
  zostaje pusty (angielski tytułu). `{time}` jest w katalogu parametrem i trafia do profilu dosłownie.

### 0.2 R2 — adres WWW otwarty przez grę jako kod QR (możliwość `url_open`)

Gra otwiera adres przez ShellExecute, a Wine uruchamia wtedy `winebrowser.exe` (`HKCR\http\shell\open\command`
szablonu). Tytuł PS5 nie ma przeglądarki ani drugiego procesu, więc start kończył się błędem; gra EOS, której logowanie
spadło do kodu urządzenia Epic (`https://www.epicgames.com/activate?userCode=…`), padała 60 ms później (UE4:
`EXCEPTION_ACCESS_VIOLATION` pod 0x10 — log z 2026-11-15, analiza logowania: [EPIC_LAUNCH.md §7](EPIC_LAUNCH.md#7-logowanie-eos-kodem-wymiany--analiza-r2-2026-11-15)).

Sekcja profilu `[url]` (opcjonalna, raz; każdy klucz raz; **tylko profil gry**):

| Klucz | Wartość | Angielski tytułu (wbudowany) |
| --- | --- | --- |
| `open` | `on`/`off` (też `true`/`false`, `1`/`0`); domyślnie `off` | — |
| `text_title` | nagłówek | `Continue on your phone` |
| `text_scan` | co zrobić (wiersz nad krótkim adresem) | `Scan the QR code with your phone, or open:` |
| `text_code` | kod logowania, `{code}` najwyżej raz | `Code: {code}` |
| `text_close` | jak zamknąć | `Circle — close (the game keeps waiting)` |

- **Wartość tekstu**: reguła `[stall]` (`pw_stall_text_valid`: 1–127 B UTF-8, bez znaków sterujących, bez `{time}`);
  `{code}` (dokładnie ten napis) najwyżej raz w `text_code`, w innych kluczach nie wolno. Zła wartość, nieznany klucz,
  powtórzenie → **profil odrzucony**. Nagłówek forka `src/pw_url_text.h` (`pw_url_text_valid`), aplikacja ma tę samą regułę
  (`runtime_url_text_ok`). Brak klucza → angielski tytułu (każdy osobno). Kod wstawiany bajt po bajcie, nigdy przez `printf`.
- **Wine 1084** (`dlls/ntdll/unix/process.c`): start obrazu o nazwie `winebrowser.exe` (bez względu na wielkość liter)
  oddaje ostatni argument wiersza poleceń (w cudzysłowie lub bez) do `pw_wine_open_url` w sinku. **Reguła adresu**
  (`wine/ps5/url/pw_url.h`, ta sama w sinku i tytule): `http://` lub `https://` (dowolna wielkość liter), host z liter, cyfr,
  `.` i `-` (1–127 B, bez części użytkownika, bez IP w nawiasach), opcjonalny `:port` 1–65535, potem nic albo ścieżka/
  zapytanie/fragment od `/`, `?`, `#`; całość 1–511 B drukowalnego ASCII (0x21–0x7e) bez znaków `"`, `\`, `<`, `>`, `^`, grawisu, `{`, `|`, `}`. Wynik 0 →
  gra dostaje „proces przeglądarki” (uchwyty procesu i wątku to ustawione zdarzenia: oczekiwanie kończy się od razu,
  identyfikator 0); `-1` (adres poza regułą) lub `-2` (tytuł nie przyjmuje adresów) → odmowa jak dotąd
  (`STATUS_NOT_SUPPORTED`). Inne drogi otwierania (`rundll32 url.dll,FileProtocolHandler`, `explorer.exe <adres>`,
  protokoły `mailto:`/`com.epicgames.launcher:`) **nie** są przechwytywane.
- **Sink** (`ntdll.prx`): jedno miejsce na adres (nowszy zastępuje nieodebrany), własna blokada; `pw_wine_set_url_open(1)`
  tytuł woła tylko przy `[url] open = on`. Nazwy w deskryptorze `ntdll.prx`: `pw_wine_set_url_open`, `pw_wine_open_url`,
  `pw_wine_take_url`, `pw_wine_url_stats`.
- **Tytuł** odbiera adres co tik i pokazuje go, gdy gra dalej działa i odpytuje EOS:
  1. **kod QR na drugim kursorze VideoOut** nad klatkami gry (nowy eksport `libvulkan.prx` `pw_videoout_overlay`: kursor 1,
     wolne obrazy 3 i 4 pamięci kursora; kursor 0 to mysz gry) — 64×64 powiększone sprzętowo 2× (128×128), prawy górny róg
     z marginesem 1/24 wysokości; moduł 2 px do wersji 3 (≤ 53 B — adres Epic `activate?userCode=` ma 52 B), 1 px do
     wersji 10; dłuższy adres → bez kodu QR (tylko teksty). Działa, gdy gra prezentuje przez Vulkan (DXVK/VKD3D/Zink) i RADV
     przejął wyjście; gra tylko GDI — bez kursora (ograniczenie);
  2. **teksty** (nagłówek, `text_scan`, krótki adres = host bez `www.` + ścieżka, wiersz kodu, pusty, `text_close`) jako
     strona menu HUD DXVK (gdy `[overlay] menu = on` i HUD czyta menu; ASCII jak w menu);
  3. **pełny obraz** 960×540 z dużym kodem QR i tekstami (czcionka nakładki zatrzymania, polskie litery), gdy żaden
     swapchain nie prezentował od 1 s; po zamknięciu — ciemny obraz (nie adres), aż gra znów narysuje.
- **Pad**: Kółko zamyka; krótkie Options + Create zamyka (przytrzymanie 1 s dalej zamyka grę); w czasie pokazu gra nie widzi
  Kółka ani Options/Create wciśniętych razem; menu nakładki się wtedy nie otwiera. Samo zamknięcie po 10 min (ważność kodu
  urządzenia Epic); nowy adres zastępuje poprzedni.
- **Log** (tylko host, nigdy cały adres ani kod): `PW_WINE64 url open=on texts=<n> menu=<0|1>`,
  `PW_WINE64 url show host=<host> code=<0|1> qr=<moduły> shown=<0|1> at_ms=<ms>`, `PW_WINE64 url cursor rc=<rc> scale=<1|2>`
  (rc 1 = brak wyjścia, ponawiane co 1 s; -3 = bez kodu QR), `PW_WINE64 url closed by=<circle|combo|time> after_ms=<ms>`,
  `PW_WINE64 url summary taken=… refused=… shows=… replaced=… qr_failed=… closed_circle=… closed_combo=… expired=… screens=…`;
  Wine: `wine-ps5: winebrowser: the web address on <host> went to the title, as a browser that started` / `… the title takes
  no web address` / `… not a web address the title shows`. **Uwaga**: `[debug] winedebug` z `+process` wypisuje własne
  śledzenie Wine (`CreateProcessInternalW … cmdline …`) z pełnym wierszem poleceń — takich logów nie udostępniać.

Przykład (aplikacja po polsku):

```ini
[url]
open = on
text_title = Dokończ na telefonie
text_scan = Zeskanuj kod QR telefonem albo otwórz:
text_code = Kod: {code}
text_close = Kółko — zamknij (gra dalej czeka)
```

**Strona aplikacji (R2):**

- `src/runtime_prospero.h/.c`: `RUNTIME_CAP_URL_OPEN` (bit 26, nazwa `url_open`), `RuntimeLaunchSpec.url_open`,
  `url_text[4][128]`, `runtime_url_text_keys`, `runtime_url_text_ok`; spec sprawdzany niezależnie od możliwości
  (`url_open > 1` lub zły tekst = `RUNTIME_E_ARGUMENT`); `[url]` zapisywane tylko przy `url_open` z manifestu **i** `url_open = 1`.
- `src/game_launch.c` (`runtime19_spec`): przy `url_open` każda gra dostaje `open = on` i cztery teksty z katalogu
  (`url.title`, `url.scan`, `url.code`, `url.close` w `lang/pl.lang` i `lang/en.lang`, `@max = 127`) w języku aplikacji;
  tekst, którego tytuł by nie przyjął, zostaje pusty (angielski tytułu).
- Logowanie EOS (część a): `-epicdeploymentid` z sidecara jak w Legendary i diagnostyka `runtime.stage/failed 887` —
  [EPIC_LAUNCH.md §7](EPIC_LAUNCH.md#7-logowanie-eos-kodem-wymiany--analiza-r2-2026-11-15).

## 1. Próby i wycofanie

Próby: RUNTIME_20_VERIFICATION.md. Wycofanie do `.19`:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.19/UPSTREAM-0.2.0-ps5steam.19.json
```

Aplikacja z `stall_text` na runtime `.19` nie pisze `[stall]` (brak możliwości w manifeście) — nakładka po polsku jak dotąd.
Tak samo `[url]` (brak `url_open`): Wine `.19` odmawia `winebrowser.exe` jak dotąd (gra EOS z kodem urządzenia pada jak w logu
z 2026-11-15). Zamek `.19` przywraca też `ntdll.prx` i `libvulkan.prx` `.19` (`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.19"]`).

## 2. Budowa (R1)

- `runtime_build.py title` (R1, zastąpiony w R2 — §3): `eboot.bin` `070f4f9ee7618f0567ffc3a412f8bb6cb21a18f5640a7ab8eea5c4c3bbfc3a48` (fork 0042–0058,
  PW_BUILD_ID `b0609fbb190d…`), dwie budowy identyczne; zastępuje eboot `.19` (`31aef331…`, przypięty w
  `fork.previous["0.2.0-ps5steam.19"]`). Testy forka w kontenerze: rozszerzone `test_pw_stall` (teksty z profilu, `{time}`,
  reguła wartości, zawijanie, glify, składanie, `?`) i `test_pw_game_profile` (`[stall]`). Brak nowych importów.
- `wine-ps5`: R1 bez zmian (0058 nie dotyka Wine); R2 — §3.
- Testy hosta: `tests/test_runtime20.py` (zamek, łatka, test `test_pw_stall` z serii łatek pod ASan/UBSan, glify tekstów
  katalogu, render `[stall]` i parser forka 0058 vs `.19`, profil gry z tekstami PL i EN); przypięcia w
  `tests/test_runtime_build.py`; `fork_parsers` (`tests/test_runtime_prospero.py`) bierze też `src/pw_stall_text.h`.
- Pakiet `.20` i szablon: zrobione przez agenta wydania — §4.

## 3. Budowa (R2)

- `runtime_build.py title`: `eboot.bin` `b1dfcea0bdebff54a2374117f2812965e234101817c3cce1774d7460631d0fb7` (fork 0042–0059,
  PW_BUILD_ID `b6cab70938e2…`), dwie budowy identyczne; zastępuje eboot R1 (`070f4f9e…`, niewdrożony). Testy forka w kontenerze
  (`docker/runtime/build-title.sh`): nowy `test_pw_url` (reguła adresu, host, krótka forma, kod, teksty i `{code}`, kod QR i obraz
  kursora, pełny obraz, pad), `test_pw_game_profile` (`[url]`), `test_pw_wine_sink` (miejsce na adres). Brak nowych importów
  tytułu (koder QR budowany bez `assert`, `native/pw_url_qr.c`).
- `runtime_build.py wine-ps5`: 194 łatki (seria `3b9d4e70ccacbed6fdd5e0a19a8c463b4742e229f90b669d11dc40afe7c5e941`); zmienione tylko
  `ntdll.prx` `81a41bed68474c9f2532dd1f4b55dbaa5e6ec414a040d23c170c6fb23d0cf027` (842 978 B) i `libvulkan.prx`
  `1eca8bf9786edd32fa941058a46d3742fddceb5832c7dad832c1ffbabe0651ee` (24 719 580 B), pozostałe moduły bajt w bajt jak przypięte w
  `.19`. Kontrole budowy (`build-wine-ps5.sh`): nazwy sinka w deskryptorze `ntdll.prx`, komunikat 1084, `pw_videoout_overlay` w
  `libvulkan.prx`. Przypięcia `.19`: `wine_series.previous`, `previous_modules_sha256`.
- Testy hosta: `tests/test_runtime20.py` (klasy `Runtime20Url*`, `Runtime20Sidecar`): zamek i łatki, 1084 loguje tylko host,
  `test_pw_url` z serii pod ASan/UBSan, **kod QR odczytany z powrotem przez niezależny dekoder macOS Vision**
  (`tests/qr_decode.swift`) — obraz kursora i pełny obraz dają dokładnie adres, render `[url]` i parser forka 0059 vs 0058,
  profil gry z tekstami PL/EN, `-epicdeploymentid` w starcie Epic, parsowanie sidecara; przypięcia w `tests/test_runtime_build.py`
  i `tests/test_runtime19.py`.
- Pakiet `.20` i szablon: zrobione przez agenta wydania — §4.

## 4. Pakiet wydania `.20` (agent wydania, 2026-11-15)

Kolejność: `title` (ponownie, `b1dfcea0…` = zamek) → `wine-ps5` (ponownie, seria 194 łatek, `ntdll.prx` `81a41bed…` i
`libvulkan.prx` `1eca8bf9…` = zamek, pozostałe moduły jak w `.19`) → `template-overlay` (dwa przebiegi, ten sam zip) →
`package` (dwa przebiegi, ten sam zip). RADV (`ddb399b`) i komponenty — bez zmian względem `.19`. Python:
`.toolchain/contract-python/bin/python` (3.14, `compression.zstd`).

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.20.zip` | `1830cfe030a94adae65953865c1264970999949b74179784033fe49d71b9b710` | 2409 plików w zipie (292 394 218 B); względem `.19` zmienione tylko `eboot.bin`, `ps5steam-runtime.json`, `ntdll.prx`, `libvulkan.prx` i doszły źródła łatek 0058, 0059; dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `e04d4fb9d86d9f3877387b3fdfe9b7326a029c754c75972325827aeb65bef7a2` | 24 możliwości (`.19` + `stall_text`, `url_open`) |
| `package.json` | `e01151ce52f97d4a21415bbf2c2cd246c7f9331133a66bc9e14c846765914623` | |
| `eboot.bin` (wydanie) | `b1dfcea0bdebff54a2374117f2812965e234101817c3cce1774d7460631d0fb7` | fork 0042–0059 (= R2) |
| szablon `ps5steam-template-0.2.0-ps5steam.20.zip` | `8e6f76dcd2fe4e813ce36a6023c59ea2dc12180fdbb87150d1726188ff1bf6ec` | 1932 pliki, bajt w bajt jak `.19` (`c11ebcda…`) poza wersją w `template.json`; zamek: `build.template.zip_sha256`, `.19` w `previous_zip_sha256` |
| zamek `UPSTREAM-0.2.0-ps5steam.20.json` | `ed7f2123920934e587ed322bbf5b485921284a8b151758a7231a6c9d9ef93862` | kopia `third_party/prospero-win/UPSTREAM.json` w `.toolchain/runtime/package/0.2.0-ps5steam.20/` |

`runtime_deploy.sources` (lokalnie, bez konsoli) znajduje pakiet i szablon `.20` z zamka domyślnego i `.19` (`25138959…`,
`c11ebcda…`) z zamka `.19`. Wdrożenie i próby: RUNTIME_20_VERIFICATION.md („Wydanie 1.1.5 + `.20`”).

Wycofanie do `.19` przez zamek:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.19/UPSTREAM-0.2.0-ps5steam.19.json
```
