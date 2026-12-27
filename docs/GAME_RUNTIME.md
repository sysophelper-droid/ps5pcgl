# Runtime gier Windows (prospero-win) — strona aplikacji

[English version](en/GAME_RUNTIME.md)

Pakiet WP-F (zadania 49, 50, 54, 55, 55a, 56 — część aplikacji). Projekt: research/DESIGN_E_G.md §3 WP-F,
rozpoznanie: research/PROSPERO_WIN_INTEGRATION.md. Uruchamianie gier, powrót, kafelki i
ShadowMountPlus opisuje [GAME_LAUNCH.md](GAME_LAUNCH.md). Dowody i próby PS5: GAME_RUNTIME_VERIFICATION.md.

## 1. Co robi ta część

| Moduł | Rola |
| --- | --- |
| `src/app_paths.{c,h}` | Układ ścieżek na konsoli, wybór korzenia prywatnego, **migracja** `/download0/ps5steam` → `/data/ps5pcgamelauncher` (najpierw rebranding `/data/ps5steam`, `docs/REBRAND.md`), wolne miejsce przez `_fstatfs`, listowanie katalogów przez `getdents` (natywnie). |
| `src/lapy_client.{c,h}` | Wysłanie pomocnika Lapy do elfldr (127.0.0.1:9021) i protokół przyznania `/data` (ELV1); wspólna warstwa lokalnego TCP (`LocalNetOps`) dla Lapy, ShadowMountPlus i launchera psfwd. |
| `src/runtime_prospero.{c,h}` | Generator `steam-<appid>.profile`, presetów `input/ps5steam-*.input` (nazwy presetów zostają po pozycji 67) i scalanie `profiles.lst` dokładnie wg schematu przypiętego runtime; kontrola folderu runtime wg manifestu sum; prefiks Wine gry z szablonu (miejsce, stempel wersji, wznawianie). Pomocniki: SHA-256, ograniczony czytnik JSON, zapis atomowy. |
| zmiany w `settings_platform.c`, `settings_store.c`, `private_store.c`, `metadata_cache.c`, `pairing_store.c` | Wyjątek „właściciel uid 0 / `st_nlink==0`” dozwolony dla **obu** korzeni prywatnych (`app_paths_is_private_root`), a nie tylko `SETTINGS_DIRECTORY`; wolne miejsce korzenia `/data` przez `_fstatfs`. |

Żaden z modułów nie używa mbedTLS. `app_paths.c`, `runtime_prospero.c` i `runtime_launch.c` nie zależą od sieci (wchodzą
do każdego wariantu budowy). `lapy_client.c`, `smp_client.c` i `psfwd_tile.c` używają `net_platform.c` — patrz „Integracja” w raporcie.

## 2. Układ danych na konsoli

| Co | Ścieżka | Właściciel / tryb |
| --- | --- | --- |
| Korzeń prywatny | `/download0/ps5steam` (bez przyznania) lub `/data/ps5steam` (po migracji) — `app_paths_private_root()` | 0700, pliki 0600 |
| Znacznik korzenia | `<root>/app-root.bin` (64 B: `PS5ROOT1`, wersja 1, rozmiar 64, pliki, katalogi, bajty, czas UTC, źródło 0 świeży / 1 migracja / 2 nieczytelne `/download0`, CRC-32) | 0600 |
| Profile gier PS5Steam (WP-E) | `<root>/profiles/steam-<appid>.bin` | 0600 |
| Cloud (WP-G) | `<root>/cloud/` | 0700 |
| Dziennik uruchomień | `<root>/launch/<sesja>.json` | 0700/0600 |
| Szablon prefiksu | `<root>/runtime/template/<wersja>/` + `template.json` | — |
| Runtime | `/data/homebrew/PPSA99995/` + `ps5steam-runtime.json` (manifest naszego pakietu, WP-K) | exec 0755 dla plików `exec` |
| Profile prospero-win | `/data/prospero-win/profiles/steam-<appid>.profile`, `profiles.lst` | 0666, katalogi 0777 (tytuł runtime je czyta) |
| Presety | `/data/prospero-win/input/ps5steam-{xinput,mouse,arrows,wasd}.input` | 0666 |
| Prefiks gry | `/data/prospero-win/prefixes/steam-<appid>/` (+ stempel `drive_c/.ps5steam-template`) | 0666/0777 (Wine w tytule runtime zapisuje) |
| Logi runtime | `/data/prospero-win/logs/next.txt`, `session-0..7.log` | tylko odczyt |
| Gra | `/data/ps5pcgamelauncher/games/steam-<appid>/` lub `/mnt/usbN/ps5pcgamelauncher/games/steam-<appid>/` (`APP_PATH_GAME`) | WP-A |

Tryby 0777/0666 dla danych dzielonych z tytułem runtime są świadome: to inny tytuł (inne poświadczenia), a Playden
robi to samo dla wspólnych katalogów. Dane prywatne (sesja, metadane) pozostają 0700/0600 w korzeniu prywatnym.

## 3. Przyznanie `/data` (Lapy) — `lapy_grant_data`

Sekwencja (wg prospero-win `pw_data_mount.c` / `pw_lapy_elevation.c`, implementacja własna):

1. `/data` widoczne **i** `lstat("/data")` działa → już podniesione uprawnienia, nic nie wysyłamy.
   (`stat` działa, a `lstat` daje `EPERM` → `/data` tylko „pokazane” przez inny payload; wtedy prosimy pomocnika.)
2. Odczyt pomocnika (`<app0>/lapy.elf`, ≤ 4 MiB) → połączenie z elfldr `127.0.0.1:9021` → wysłanie ELF → na tym samym
   gnieździe `REQUEST` (24 B LE: `ELV1`, wersja 1, rozmiar 24, rodzaj, zdolność 1 = system plików, PID, status).
3. Odpowiedź `PREPARE` (status 0) → **`seteuid(geteuid())`** → `PREPARED` → końcowe `RESPONSE`. `RESPONSE` z OK bez wcześniejszego
   `PREPARE` jest odrzucane (`EPROTO`). Statusy → errno: 4 `ESRCH`, 5 `ENOENT`, 6 `EPERM`, 9 `ETIMEDOUT`, inne `EACCES`.
4. Odpytywanie co 100 ms do 5 s. Zwykle wystarczają potem trzy pomiary co 50 ms, maksymalnie 1 s.
5. Przed wyborem magazynu aplikacja wywołuje `storage_data_access()` także po rozpoznaniu istniejących uprawnień.
   Samo wyświetlenie `/data` (np. przez nexHEN) nie dowodzi dostępu. Aplikacja otwiera katalog i sprawdza jego
   system plików tak jak przy wykrywaniu dysków. Ta kontrola nie tworzy plików. Zapis sprawdza osobno odświeżanie
   miejsc instalacji.

Po odmowie dostępu aplikacja pozostaje przy `/download0`. Jedno powiadomienie przy starcie, wybór dysku,
ustawienia miejsca instalacji, runtime'u i aktualizacji pokazują przyczynę, firmware, etap Lapy i errno.
Nieznana wersja pozostaje nieznana. Przy błędzie na firmware nowszym niż 14.42 aplikacja informuje o braku obsługi.
Próg komunikatu nie potwierdza zgodności wcześniejszych wersji. Zgłoszenie przez kod QR zachowuje kody liczbowe
([ISSUE_REPORTING.md](ISSUE_REPORTING.md)).

**Wymaganie:** wywołać na początku `main`, zanim powstaną wątki (sieć, okładki, ustawienia) — `seteuid` zmienia poświadczenia
procesu, a pomocnik klonuje je dla dokładnie tego PID. Pomocnik musi być zbudowany dla `PPSA99587` (WP-K:
`make owned-helper TARGET_TITLE=PPSA99587`). Bez elfldr lub pomocnika wynik to `-1` i aplikacja działa dalej na `/download0`.

## 4. Korzeń prywatny i migracja — `app_paths_init(granted)`

- Bez przyznania: korzeń `/download0/ps5steam` (jak dotąd), wynik `APP_PATHS_LEGACY_ONLY`.
- Z przyznaniem: najpierw rebranding `app_paths_rebrand(/data/ps5steam, /data/ps5pcgamelauncher)` (pozycja 67, `docs/REBRAND.md`), potem
  `app_paths_migrate(/download0/ps5steam, /data/ps5pcgamelauncher)` (opis poniżej z nazwami sprzed pozycji 67):
  1. `/data/ps5steam` istnieje i ma poprawny `app-root.bin` → gotowe (`DATA_READY`); ewentualne zaległe sprzątanie.
     Istnieje bez znacznika (np. paczka runtime rozpakowana przez FTP utworzyła `/data/ps5steam/runtime/template/…` przed
     pierwszym startem z przyznaniem) → katalog jest **przejmowany**: kopia trafia bezpośrednio do niego (zamiast stagingu),
     istniejące pliki o innych nazwach zostają, katalog dostaje 0700, znacznik nadal jest zapisywany na końcu — do tego
     momentu aktywny pozostaje stary magazyn. (Poprawka weryfikatora: wcześniej `EEXIST` = trwały tryb awaryjny.)
  2. Plan: przejście drzewa źródła (głębokość ≤ 4), tylko nazwy naszych magazynów `[a-z0-9._-]{1,80}`, bez `*.tmp`/`*.lock`,
     tylko pliki zwykłe i katalogi (dowiązania i obce nazwy pomijane, liczone w `skipped`), limity 4096 plików i 1 GiB.
  3. Miejsce: plan + 64 MiB, a na `/data` dodatkowo rezerwa konsoli 60 GiB (Playden: zapisy kończą się `ENOSPC` ~5,3 GB przed zerem).
  4. Kopia do `/data/ps5steam.migrating/` (albo do przejętego `/data/ps5steam`): każdy plik przez `.mig-part` (0600, `fsync`), **porównanie bajt po bajcie ze źródłem**,
     dopiero potem `rename`. Wznowienie: plik w stagingu o tej samej treści jest używany ponownie (`reused`).
  5. Znacznik `app-root.bin` zapisywany na końcu, `fsync`, `rename(staging → /data/ps5steam)` (bez przejęcia), `fsync` rodzica.
  6. Sprzątanie `/download0/ps5steam` (tylko nasze nazwy, od dołu). Po przyznaniu zapis do `/download0` może dawać `EACCES` —
     wtedy `legacy-cleanup.pending` w nowym korzeniu i ponowna próba przy każdym starcie (dane źródła nie przeszkadzają).
- Przerwanie w dowolnym momencie: albo nienaruszony stary magazyn (nadal aktywny), albo kompletny, oznaczony nowy.
- Nieczytelne `/download0` po przyznaniu (`EACCES`/`EPERM` na katalogu) → świeży korzeń, `legacy_unreadable=1`
  (sesji nie da się przenieść — trzeba zalogować się ponownie kodem QR; stare pliki zostają nietknięte).
- Błąd migracji (np. brak miejsca) → `APP_PATHS_DEGRADED`: korzeń pozostaje na `/download0` (odczyt sesji/biblioteki działa),
  zapisy mogą się nie udawać do czasu kolejnej próby przy następnym starcie. UI powinien pokazać komunikat (pkt 9).
- `app_paths_is_private_root(dir)` (inline, bezstanowa): `true` dla obu korzeni i ich bezpośrednich podkatalogów o bezpiecznych
  nazwach — używana tylko w buildach natywnych dla wyjątków uid 0 / `st_nlink 0` w magazynach.

## 5. Generator profilu — `runtime_profile_render` / `runtime_profile_install`

Wejście fali 1: `RuntimeLaunchSpec` (integrator mapuje z `game_profile` WP-E). Wynik: tekst ≤ 8192 B, zapis atomowy
`/data/prospero-win/profiles/steam-<appid>.profile` (tmp + `fsync` + `rename` + `fsync` katalogu), SHA-256 treści do dziennika.

| Pole | Reguła |
| --- | --- |
| `id`, `prefix` | `steam-<appid>` |
| `name` | znaki sterujące → spacja, nieprawidłowe UTF-8 → `?`, przycięte, ≤ 96 B na granicy znaku; puste → `Steam <appid>` |
| `executable` | `Z:` + folder gry + ścieżka względna (separatory `/` i `\`), komponenty bez `..`, `:`, `<>"|?*`, znaków sterujących, kropki/spacji na końcu; ścisłe UTF-8; ≤ 259 znaków; musi kończyć się `.exe` |
| `working_directory` | względny katalog roboczy ze Steam albo katalog pliku `.exe` |
| `arguments` | ≤ 512 B, drukowalne, ścisłe UTF-8, parzysta liczba `"` (jak `pw_wine_launch_split`) |
| `dll_overrides` | tabela grafiki + `extra_dll_overrides` (znaki WINEDLLOVERRIDES, ≤ 256); z `ddraw_builtin` każda wzmianka o `ddraw` (`ddraw`, `ddraw.dll`, `*ddraw`) usunięta i dopisane `ddraw=b` (`runtime_dll_overrides_set`) |
| `runtime` | `wine-wow64` |
| `architecture` | `pe32` / `pe64` |

| Grafika (`RUNTIME_GFX_*`) | `graphics` | `dll_overrides` | Warunek |
| --- | --- | --- | --- |
| AUTO | `auto` | — | — |
| GDI | `gdi` | — | — |
| DXVK (D3D8–11) | `dxvk` | `d3d8,d3d9,d3d10core,d3d11,dxgi=n` | — |
| OPENGL | `opengl` | — (tytuł dodaje `opengl32=n`; własne `opengl32` odrzucane) | — |
| D3D12 | `dxvk` | `d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n` | `RUNTIME_CAP_VKD3D` |

`[display]`: `desktop` (domyślnie 1920x1080, 320x200–3840x2160), `scaling`, opcjonalnie `view = desktop`, zawsze `show_fps`
(domyślnie `false`), `menu = true` tylko z `RUNTIME_CAP_MENU`. `[runtime]` tylko gdy coś ustawiono (`cpu`, `thread_scheduling`,
`shared_input`, `fast_clock`). `[debug] env = NAZWA=WARTOŚĆ` (≤ 5, `RuntimeLaunchSpec.env`) tylko gdy są zmienne; reguły
przypiętego parsera (rodziny nazw, zmienne tytułu, `DXVK_HUD`/`GALLIUM_HUD` przy `show_fps`, znaki wartości, duplikaty) są w
`src/prospero_env.h`, wspólnym z edytorem „Profil gry”; naruszenie → `RUNTIME_E_ENV` (18). Wszystkie te klucze są w v0.2.0
(łatki forka ich nie zmieniają), więc nie wymagają możliwości runtime. Wyjątek: `[debug] winedebug = <kanały>`
(`RuntimeLaunchSpec.winedebug`, „Log diagnostyczny Wine” z [GAME_PROFILES.md](GAME_PROFILES.md)) jest pierwszą linią sekcji
`[debug]` tylko z `RUNTIME_CAP_WINE_DEBUG`; wartość spoza `[a-z0-9_+\-,]{1,95}` (`prospero_winedebug_check`) → `RUNTIME_E_ENV`.
Bez możliwości klucza nie ma (gra startuje z `WINEDEBUG` tytułu `err+all,+loaddll,+process`), a `[debug]` powstaje tylko
dla `env`.

### Sterowanie (zadania 54, 55, 55a)

| Tryb profilu gry | `[input] mode` | Uwagi |
| --- | --- | --- |
| `XINPUT` (pad Xbox) | `xinput` | DualSense jako kontroler XInput 0 |
| `MIXED` | `xinput` + przypisania | pad XInput **i** przypisane klawisze/mysz jednocześnie |
| `KEYBOARD_MOUSE` | `keyboard` + przypisania | gry bez obsługi pada (zadanie 55) |
| `DUALSENSE` | `dualsense` | tylko z `RUNTIME_CAP_DUALSENSE` (łatka PC5 0004 naszego forka); domyślny pad gier bez wyboru gracza (bez linii presetu) — [GAME_PROFILES.md](GAME_PROFILES.md) |

**Tryb pada to sam pad** (2026-10-27, `runtime_preset_dropped`): w `xinput` i `dualsense` generator nie pisze linii presetu
klawiatury (`ps5steam-arrows`, `-mouse`, `-wasd`), a w `dualsense` także `ps5steam-xinput`. Tytuł nakłada profil na preset
(`pw_game_input_overlay`) i zostawia przypisania oraz kursor presetu przy `mode` z profilu, więc „Pad Xbox” wybrany w grze
z domyślną klawiaturą (stara gra DirectDraw → `arrows`) dawał w praktyce tryb mieszany. Pad z klawiszami: `MIXED`.
Opis całej pozycji 54 i próba K12: [GAME_PAD.md](GAME_PAD.md), GAME_PAD_VERIFICATION.md.

Fizyczna klawiatura i mysz USB (55a) działają w każdym trybie (prospero-win `pw_hid_ps5`) — profil nic nie musi włączać.
Przypisania: 17 przycisków (`cross … touchpad`, kolejność `PW_GAME_BUTTON`) z wartościami dokładnie ze słownika runtime
(`a–z`, `0–9`, `f1–f24`, nazwy klawiszy, `vk:0xNN` małymi literami, `mouse_left|right|middle`, `none`); `mouse` (dziedzicz /
`none` / `left_stick` / `right_stick`), `mouse_speed` 1–20000. Kierunki gałek (`left_stick_up` …) tylko z `RUNTIME_CAP_STICK_KEYS`
(łatka PC5 0003). Martwa strefa: w v0.2.0 i w przypiętym forku jest stała (`PW_WINE_POINTER_DEADZONE` 20/128 dla kursora,
histereza 64/48 kierunków gałek w łatce 0003), więc pole profilu WP-E (`deadzone`, %) trafia do `RuntimeLaunchSpec.deadzone`,
ale linia `stick_deadzone = <%>` powstaje **tylko** z możliwością `deadzone` (fala 4). Żadna przenoszona łatka jej nie
deklaruje — na dziś linia nigdy nie jest emitowana, a edytor profilu pokazuje, że runtime jej nie użyje.

Presety (`runtime_presets_install`): `ps5steam-xinput`, `ps5steam-mouse` (lewa gałka = kursor), `ps5steam-arrows` (krzyżak =
strzałki, prawa gałka = kursor), `ps5steam-wasd` (WASD na lewej gałce + kursor na prawej; wymaga `RUNTIME_CAP_STICK_KEYS`).
Mapowanie presetów WP-E: `xinput` → `ps5steam-xinput`, `wasd-mouse` → `ps5steam-wasd` (bez możliwości: `ps5steam-mouse`),
`arrows` → `ps5steam-arrows`. Linie profilu nadpisują preset (semantyka `pw_game_input_overlay`).

### Możliwości runtime (capabilities)

Parser prospero-win **odrzuca cały profil** przy nieznanym kluczu lub wartości. Dlatego generator emituje rozszerzenia tylko,
gdy manifest zainstalowanego runtime je deklaruje (`"capabilities"`): `return`, `exit`, `stick_keys`, `dualsense`, `menu`,
`library128`, `vkd3d`, `hud`, `deadzone` (fala 4), `wine_debug`. Nieznane nazwy są ignorowane. Upstream v0.2.0 bez listy =
brak zadeklarowanych możliwości. Jedna możliwość wynika z wersji (`runtime_version_capabilities`, dokładane przez
`runtime_manifest_parse` do `RuntimeInfo.capabilities`): `wine_debug` dla wersji `0.2.0` i `0.2.0-*`, bo `[debug] winedebug`
jest kluczem samego tytułu od v0.2.0 (`pw_game_profile.c` `debug_field`; `native/wine64_main.c` ustawia `WINEDEBUG` i loguje
`PW_WINE64 winedebug=`) — tak samo w wydaniu upstream, jak w forku `0.2.0-ps5steam.1–3`. Runtime innej wersji musi ją
zadeklarować.
Testy potwierdzają, że wynik z możliwościami jest odrzucany przez parser v0.2.0 — klucz do dopasowania generatora do wersji.

Przypięty fork (`third_party/prospero-win/UPSTREAM.json`, `fork.capabilities`, sprawdzane testem
`test_wave4_dead_zone_is_written_only_when_the_runtime_declares_it`):

| Możliwość | Łatka forka | Co włącza w aplikacji |
| --- | --- | --- |
| `return`, `exit` | 0001 | argumenty `return=PPSA99587` / `exit=1` (niezałatany runtime je ignoruje) |
| `library128` | 0002 | limit `profiles.lst` 128 zamiast 32 |
| `stick_keys` | 0003 (PC5) | kierunki gałek jako klawisze, preset `ps5steam-wasd` |
| `dualsense` | 0004 (PC5), od `0.2.0-ps5steam.3` | `mode = dualsense`; domyślny pad gier bez wyboru gracza; parser tytułu przyjmuje wartość od łatki 0003 (test kontraktu z parserem forka: `fork_parsers` w `tests/test_runtime_prospero.py`) |
| `menu`, `vkd3d`, `hud` | nieprzenoszone | bez `menu`, D3D12 odrzucane |
| `deadzone` | brak | `stick_deadzone` nie jest emitowane |
| `wine_debug` | brak łatki — klucz upstream v0.2.0; z wersji `0.2.0`/`0.2.0-*` | `[debug] winedebug` z „Log diagnostyczny Wine” (testy `test_wine_debug_is_written_only_for_the_capability_and_both_parsers_take_it`, `test_wine_debug_capability_follows_the_runtime_version_or_its_declaration`) |

Nazwę `deadzone` musi przyjąć też `docker/runtime/runtime_manifest.py` (`CAPABILITIES`, WP-K), zanim łatka forka ją zadeklaruje.
Aplikacja zna możliwości od startu (porządek `profiles.lst`, [GAME_LAUNCH.md](GAME_LAUNCH.md) §5) i pokazuje w edytorze
profilu, które ustawienia runtime pominie (`UiModel.runtime_caps`).

## 6. `profiles.lst` — `runtime_profiles_merge` / `runtime_profiles_sync`

- Indeks istnieje → zachowane obce linie i komentarze w kolejności; stare `steam-<cyfry>.profile` usuwane i dopisywane od nowa
  w kolejności priorytetu (pierwszy = uruchamiana gra, potem ostatnio grane); nieprawidłowe lub zdublowane obce wpisy są
  **zakomentowane** (`# ps5steam: invalid|duplicate entry disabled: …`), bo jeden zły wiersz unieważnia cały indeks w tytule.
- Brak indeksu → tworzony z listy katalogu (obce `*.profile` posortowane) + nasze wpisy; inaczej istniejące gry użytkownika
  zniknęłyby z launchera (indeks zastępuje skanowanie).
- Limit 32 wpisów (128 z `library128`); obce wpisy liczą się do limitu; jeśli obce wypełniają limit — `ENOSPC` (nie wypychamy cudzych).
- Plik ≤ 64 KiB, zapis atomowy 0666.

## 7. Kontrola runtime — `runtime_check(dir, flags)`

Manifest `ps5steam-runtime.json` (format uzgodniony z WP-K, ścisły JSON):

```json
{"version":"0.2.0-ps5steam1","capabilities":["return","exit"],
 "files":[{"path":"eboot.bin","sha256":"<64 hex małymi>","exec":true,"size":143974}, ...]}
```

`version` `[A-Za-z0-9._+-]{1,31}`; `path` względna, drukowalne ASCII bez `\ : * ? " < > |` (prefiks Wine ma
`Program Files (x86)`), bez `..`, `.`, pustych komponentów, spacji na brzegach komponentu (≤ 512 B);
`exec` i `size` opcjonalne; dodatkowe klucze ignorowane (zgodność w przód); ≤ 65 536 plików, manifest ≤ 8 MiB.
Poziomy: `QUICK` (obecność, rozmiar, bit wykonywania), `FULL` (+ SHA-256 strumieniowo, bufor 64 KiB z budżetu),
`REPAIR_EXEC` (ustawia 0755 dla plików `exec` — typowe po FTP bez `SITE CHMOD`). Statusy: `OK`, `MISSING`, `MANIFEST`,
`FILE_MISSING`, `SIZE`, `HASH`, `EXEC`, `IO` (pierwszy błąd + liczba złych plików).

## 8. Prefiks gry — `runtime_prefix_prepare(template, prefix, version, …)`

- Szablon: `<root>/runtime/template/<wersja>/` z `template.json` (ten sam format; `version` musi być równe wersji runtime).
- Stempel `prefix/drive_c/.ps5steam-template` = wersja → gdy zgodny, nic się nie dzieje (`already`).
- Brak prefiksu: kopia do `<prefix>.staging`, każdy plik przez `.ps5steam-part` z liczeniem SHA-256 i porównaniem z manifestem
  (uszkodzony szablon → `EIO`, prefiks nie powstaje), stempel, `rename` na miejsce. Wznowienie: plik w stagingu o właściwym
  rozmiarze i skrócie jest używany ponownie.
- Prefiks z innym stemplem (aktualizacja runtime): **odświeżane są tylko** `drive_c/windows/**` i `dosdevices/**` (DLL Wine muszą
  pasować do runtime) oraz pliki brakujące; zapisy gier, rejestr użytkownika i dane w `drive_c/users` zostają.
- Miejsce: potrzebne bajty + 256 MiB zapasu (+ rezerwa 60 GiB na `/data`), sprawdzane przed kopią i co 64 pliki; postęp przez
  wywołanie zwrotne (anulowanie → `ECANCELED`).

### 8a. Rejestr prefiksu dla trybu steamclient — `runtime_prefix_steamclient(prefix, client32, client64, pid)`

Gry sprawdzające podpis `steam_api.dll` (DiRT Rally) zachowują oryginalną bibliotekę Valve; ta ładuje klienta Steam
z `HKCU\Software\Valve\Steam\ActiveProcess`. Po przygotowaniu prefiksu (etap 7, Wine nie działa) generator zastępuje
w `<prefix>/user.reg` cały blok tego klucza: `ActiveUser` (stała `0x771F810D`), `pid` (`0x20`, pierwszy proces Wine =
sama gra), `SteamClientDll`, `SteamClientDll64` (ścieżki Windows do `.ps5steam-steamclient` w folderze gry; tylko
drukowalne ASCII, `\` i `"` escapowane), `Universe` = `Public`. Inne klucze zostają bajt w bajt; plik ≤ 8 MiB, zapis
atomowy 0666 (tytuł przepisuje rejestr przy wyjściu). Bez `user.reg` powstaje plik z nagłówkiem Wine. `client32 = NULL`
usuwa blok (tryb biblioteki). Szczegóły i ograniczenia: [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) „Tryb steamclient”.

## 9. Diagnostyka (tylko kody — bez ścieżek, nazw, appid)

| Zdarzenie | `result` | `error` |
| --- | --- | --- |
| `runtime.stage` | 100 tylko `/download0`, 101 `/data` gotowe, 102 zmigrowano, 103 świeży korzeń, 104 tryb awaryjny | 0 / `cleanup_pending` |
| `runtime.failed` | 100 migracja nieudana, 101 nie da się utworzyć aktywnego korzenia (`main.c` → `download_prepare_root`) | errno |
| `runtime.stage` | 200 `/data` już przyznane, 201 przyznane przez Lapy | ms oczekiwania |
| `runtime.failed` | 200 brak pomocnika, 201 wymiana Lapy nieudana, 202 brak `/data` po zgodzie | errno / status Lapy / ms |
| `runtime.failed` | 203 aplikacja nie może użyć `/data` po zgłoszeniu sukcesu | errno |
| `runtime.stage` / `runtime.failed` | 300 runtime OK / 300+status (`301`…`307`) | pliki / złe pliki |
| `runtime.stage` | 400 prefiks aktualny, 401 skopiowany, 403 odświeżony | ponownie użyte pliki |
| `runtime.failed` | 400 prefiks nieudany | errno |
| `profile.stage` | 1 profil zapisany, 2 odrzucony przez generator, 3 błąd zapisu, 4 `profiles.lst` zapisany, 5 błąd indeksu | 0 / `RUNTIME_E_*` / errno |
| `profile.stage` | 6 sterowanie zapisanego profilu (po 1) | `RUNTIME_INPUT_*` (0 `xinput`, 1 `dualsense`, 2 `keyboard`, 3 mieszany) + 10, gdy pominięto preset klawiatury w trybie pada |

Kody 500–713 (uruchamianie, powrót, ShadowMountPlus, kafelki) — [GAME_LAUNCH.md](GAME_LAUNCH.md) §7.

## 10. Decyzje (2026-10-25, praca autonomiczna)

1. **Bezstanowy `app_paths_is_private_root` w nagłówku** — zmienione magazyny nie dostają nowej zależności linkowania, więc
   istniejące testy (np. `test_storage_platform`) kompilują się bez zmian.
2. **Nieczytelne `/download0` po przyznaniu → świeży korzeń** zamiast trwałego trybu awaryjnego: inaczej aplikacja nie mogłaby
   nic zapisać. Kosztem jest ponowne logowanie QR; stare pliki zostają.
3. **Rezerwa 60 GiB** na `/data` (pomiar Playden) dla migracji i prefiksu.
4. **`getdents` zamiast `opendir`** w buildzie natywnym: shim libc aplikacji natywnej nie eksportuje `opendir/readdir/closedir`
   (sprawdzone na NID-ach `api-surface.txt`); `getdents` jest w libkernel, bufor 64 KiB jak w prospero-win.
5. **Odświeżanie prefiksu** ogranicza się do `drive_c/windows` i `dosdevices` — chroni zapisy gier kosztem ewentualnych
   nieaktualnych wpisów rejestru szablonu (do sprawdzenia przy pierwszej aktualizacji runtime).
6. **D3D12** jako `graphics = dxvk` + nadpisania DLL (brak wartości `vkd3d` w schemacie), tylko gdy runtime deklaruje `vkd3d`.
7. Ścieżki gry w profilu przez `Z:` (prospero-win mapuje `Z:` na `/`), także dla `/mnt/usbN` — widoczność USB po przyznaniu
   to próba PS5.
8. **Przejmowanie `/data/ps5steam` bez znacznika** (weryfikator) zamiast `EEXIST`: katalog należy do PS5Steam z nazwy, a paczka
   runtime/szablonu tworzy go przed pierwszą migracją. Bezpieczeństwo zachowane — aktywny korzeń zmienia się dopiero po znaczniku.
9. **Ścieżki w manifestach** (weryfikator): drukowalne ASCII bez `\ : * ? " < > |`, bo prefiks Wine zawiera `Program Files (x86)`.
   `docker/runtime/runtime_manifest.py` (WP-K, `PATH_CHARS`) trzeba zrównać z tą regułą (sekcja „Integracja”).
