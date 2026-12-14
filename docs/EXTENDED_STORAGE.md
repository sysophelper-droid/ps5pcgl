# Pamięć rozszerzona PS5 (M.2 i USB) jako miejsce instalacji

[English version](en/EXTENDED_STORAGE.md)

Stan: 2026-12-13, wersja 1.4.2 (zadanie T2). Zaimplementowane i przetestowane na hoście; **na konsoli nie sprawdzone** —
właściciel projektu nie ma dysku M.2, próbę wykonają inne osoby (lista w `docs/EXTENDED_STORAGE_VERIFICATION.md`).
Moduł: `src/storage_targets.{h,c}` (wykrywanie, etykiety, zapas), użycie w `download_manager.c`, `local_games.c`,
`local_library.c`, `game_preset.h`, `game_launch.c` (kod diagnostyczny). Uzupełnia [STORAGE_TARGETS.md](STORAGE_TARGETS.md).

## 1. Cele

| Indeks | Id (ustawienia) | Montowanie | Katalog gier | Etykieta (klucz) |
| --- | --- | --- | --- | --- |
| 9 | `STORAGE_ID_EXT(0)` = 32 | `/mnt/ext0` — dysk USB sformatowany przez konsolę jako pamięć rozszerzona | `/mnt/ext0/ps5pcgamelauncher/games` | „Pamięć rozszerzona” (`storage.ext.extended`) |
| 10 | `STORAGE_ID_EXT(1)` = 33 | `/mnt/ext1` — dysk SSD M.2 w gnieździe konsoli | `/mnt/ext1/ps5pcgamelauncher/games` | „Dysk SSD M.2” (`storage.ext.m2`) |

Przypisanie `/mnt/ext1` = M.2 i `/mnt/ext0` = pamięć rozszerzona USB pochodzi z Playden
(`src/steam/install_volumes.cpp`, opis w prywatnych notatkach badawczych). Rodzaj `STORAGE_KIND_EXT` = 3, `slot` = N
z `/mnt/extN`. `STORAGE_TARGET_MAX` rośnie z 9 do 11 (`GAME_PRESET_MOUNTS`, `UI_TARGET_MAX` za nim). Id są stałe, więc
zapamiętany domyślny nośnik (`prefs.default_target`) działa bez migracji. Etykieta nigdy nie zawiera nazwy woluminu.

`storage_kind_drive(kind)` = USB albo pamięć rozszerzona: „nośnik inny niż `/data`”. Tego warunku używają wszystkie
miejsca, które wcześniej pytały o `STORAGE_KIND_USB` (gry lokalne, ich korzenie w zadaniach kopiowania/przenoszenia).

## 2. Wykrywanie

Jak USB ([STORAGE_TARGETS.md](STORAGE_TARGETS.md), „Wykrywanie”), z dwiema różnicami:

1. Tryb ścisły: `st_dev` gniazda `/mnt/extN` musi różnić się od `/mnt` — pusty katalog bez dysku daje `ABSENT` (`ENXIO`).
2. **Test zapisu tylko we własnym folderze.** Pamięć rozszerzona jest dyskiem konsoli (gry PS5, jej baza danych), więc
   w jej katalogu głównym nie powstaje nic poza `ps5pcgamelauncher/`: folder jest tworzony (`mkdir 0777`) przy pierwszym
   teście, a plik próbny `.ps5pcgl-probe-<pid>` zapisywany jest w nim (USB: w katalogu głównym, dopóki folderu nie ma).
   Folder, który jest plikiem albo dowiązaniem → `NOT_WRITABLE` (`ENOTDIR`, nigdy przez dowiązanie); brak prawa zapisu →
   `NOT_WRITABLE` (`EACCES`/`EPERM`); `ENOSPC`/`EDQUOT` → `FULL` (gry zostają widoczne). Na pamięci rozszerzonej liczy się
   tylko nazwa `ps5pcgamelauncher` — folder `ps5steam` (zapas z czasów przed pozycją 67, tylko USB) jest tam obcy i nie
   jest używany ani do testu, ani jako katalog gier. Szczegóły deskryptorów: sekcja 9.

Typ systemu plików nie jest znany (prawdopodobnie UFS/system konsoli, nie exFAT). `exfat` → EXFAT, `ufs`/`pfs`/… → POSIX,
inny → UNKNOWN — wszystkie dopuszczone; FAT → `UNSUPPORTED`, `MNT_RDONLY` → `READ_ONLY`. Haczyk zmiany nazwy
`app_paths_rebrand_mount` (pozycja 67) nie dotyczy `/mnt/ext*`: stare wersje nigdy tam nie pisały.

`storage_targets_presence` (czytelnicy, gry lokalne co 5 s) nic nie zapisuje — także na pamięci rozszerzonej.

Diagnostyka `storage.target`: `result = indeks×100 + stan×10 + typ`, więc `/mnt/ext0` to 900–999, `/mnt/ext1`
1000–1099; `error` = wolne GiB albo `errno`. Bez ścieżek i nazw.

## 3. Zapas miejsca

| Nośnik | Zapas (natywna aplikacja) | Powód |
| --- | --- | --- |
| `/data` | `APP_PATHS_CONSOLE_RESERVE` = 60 GiB | konsola odmawia zapisu przy ~50–60 GB „wolnych” |
| `/mnt/ext*` | `STORAGE_EXT_RESERVE` = 16 GiB | dysk konsoli; ile miejsca system sobie zostawia — nieznane (ostrożne założenie do sprawdzenia na PS5) |
| `/mnt/usbN` | 0 | nośnik tylko nasz |

`storage_target_reserve(t)` zwraca zapas według rodzaju; `storage_target_usable` = wolne − zapas. Zapas liczy się wszędzie,
gdzie wcześniej liczył się zapas `/data`: wybór domyślnego nośnika (`storage_targets_default`), sprawdzenie miejsca przy
„Zainstaluj”/„Przenieś…” w mostku UI, `console_reserve` menedżera pobierania (instalacja Steam, `spec.reserve` Epic i GOG,
przeniesienie gry, kopia/przeniesienie gry lokalnej). Poza natywną aplikacją (testy hosta) zapas wynosi 0;
`storage_targets_set_ext_reserve` ustawia go w testach.

## 4. Nazwy plików

Bez zmian: reguły exFAT + Windows (`storage_name_component_check`, `storage_relative_path_check`) obowiązują dla każdej
ścieżki pod katalogiem gry na każdym nośniku. System plików pamięci rozszerzonej nie jest znany, a te reguły są wspólnym
bezpiecznym podzbiorem (exFAT, UFS, Wine): bez `<>:"/\|?*`, znaków sterujących, spacji/kropki na końcu, nazw
zarezerwowanych, z limitem 255 jednostek UTF-16 i 1023 bajtów ścieżki. Gra przeniesiona z M.2 na USB exFAT nie trafi więc
na nazwę, której exFAT nie przyjmie.

## 5. Gdzie działa

| Funkcja | Jak |
| --- | --- |
| Nowa instalacja (Steam, Epic, GOG) | cel `STORAGE_ID_EXT(n)` jak każdy inny; `install_game_dir(<games>)` |
| „Przenieś…” (gry dostawców) | `install_move_ex` między dowolnymi dwoma celami; zapas celu w sprawdzeniu miejsca |
| Gry lokalne | `<mount>/Games` (dowolna wielkość liter) na `/mnt/ext*` skanowany jak na USB; „Przenieś…”/„Kopiuj na konsolę”/usuwanie uznają ten korzeń |
| Etykieta nośnika w szczegółach | `storage_target_label` → „Dysk SSD M.2” / „Pamięć rozszerzona” (EN „M.2 SSD” / „Extended storage”) |
| Odinstalowanie, porządki po anulowaniu, skan zainstalowanych | pętle po wszystkich celach (`STORAGE_TARGET_MAX`) — bez zmian w kodzie |
| Presety (eksport/import) | `<mount>/ps5pcgamelauncher/presets` także na `/mnt/ext*` |
| Zapisy w chmurze | nie zależą od nośnika: zapisy leżą w prefiksie Wine na `/data` |

Identyfikatory gier lokalnych: `LOCAL_ROOT_USB` oznacza „folder `Games` na nośniku innym niż `/data`” — jedna przestrzeń
kluczy dla USB i pamięci rozszerzonej, więc gra przeniesiona z USB na M.2 zachowuje numer (profil, czas gry, okładka).

## 6. Uruchamianie

Ścieżka gry trafia do runtime'u bez listy dozwolonych montowań: `runtime_windows_path` zamienia `/mnt/ext1/…` na
`Z:\mnt\ext1\…` (dysk `Z:` = `/`), a profil L2 (`C:\…\steamapps\common\<installdir>`) to dowiązanie w prefiksie do tego
samego folderu. Przegląd: w `src/` jedyne porównanie z `/mnt/usb` to kod diagnostyczny 861 (`DIAG_LOCAL_PREPARED`,
teraz `root_kind` 0 `/data`, 1 USB, 2 `/mnt/ext*`); w łatkach forka (`third_party/prospero-win/patches`) `/mnt` występuje
tylko jako `/mnt/sandbox/<tytuł>_NNN/app0` (0044, 0089, 0104) — **runtime nie ogranicza montowań, zmiana forka nie jest
potrzebna**.

Niewiadome do próby na PS5 (nie da się ich sprawdzić na hoście):

- czy proces gry (tytuł `PPSA99587`, Wine) widzi `/mnt/ext*` tak jak `/mnt/usbN`;
- czy montowanie pozwala na `mmap` z `PROT_EXEC` (Wine ładuje pliki PE z folderu gry) — gdyby było `noexec`, gra nie
  wystartuje (objaw: błąd ładowania `.exe`/`.dll` w `session-N.log`);
- typ systemu plików (`fs_name` w diagnostyce `storage.target`), szybkość tworzenia wielu plików;
- czy konsola toleruje obcy folder w katalogu głównym pamięci rozszerzonej (np. po restarcie, przy sprawdzaniu dysku).

## 7. Testy (host)

| Moduł | Co sprawdza |
| --- | --- |
| `tests.test_storage_targets` | id 32/33, indeksy 9/10, rodzaj, ścieżki, etykiety PL/EN, test zapisu tylko w `ps5pcgamelauncher/`, folder-plik i dowiązanie odrzucone, brak zapisu, tryb ścisły, prawdziwy obraz exFAT zamontowany jako `ext1`, zapas i wybór domyślny; dowiązanie jako gniazdo, `games`, `presets` → odrzucone; `ps5steam` na pamięci rozszerzonej pominięty |
| `tests.test_download_manager` | instalacja na M.2, przeniesienie M.2 → USB → `ext0`, zapas pamięci rozszerzonej (przeniesienie wstrzymane z „brak miejsca”), odinstalowanie; gra lokalna USB → M.2 → kopia na konsolę → usunięcie; folder roboczy i kosz tylko w `ps5pcgamelauncher/`, źródło z dysku bez zapisywalnego folderu, sumy rozmiarów bez przepełnienia |
| `tests.test_install_store` | przeniesienie zabiera wszystkie rekordy uruchomienia (Epic/GOG), bez stanu sesji; rekord „przeniesiona” na dysku bez prywatnej transakcji nie usuwa źródła; dowiązany `games` nie jest śledzony |
| `tests.test_game_preset` | dowiązany `presets` na dysku: bez eksportu, listy i importu przez dowiązanie |
| `tests.test_local_meta` | porządki usuwają tylko nazwy, które tworzymy (`.ps5pcgl-copy-`/`-trash-` + 8 cyfr szesnastkowych) |
| `tests.test_local_games` | `Games` na `ext0`/`ext1` skanowany, numer gry zachowany po przeniesieniu z USB na M.2 |
| `tests.test_game_launch` | gra lokalna z `mnt/ext1/Games`: profil z `Z:\…\mnt\ext1\…`, folder gry nietknięty; gra Epic i GOG przeniesiona na M.2 (Epic dalej na `ext0`) przygotowuje się do startu |
| `tests.test_runtime_prospero` | `runtime_windows_path` i cały profil dla `/mnt/ext1`, `/mnt/ext0` |
| `tests.test_ui_bridge` | M.2 na liście nośników z etykietą PL/EN i wolnym miejscem, instalacja na M.2, zapas → „brak miejsca” |

Wyniki: `docs/EXTENDED_STORAGE_VERIFICATION.md`.

## 8. Decyzje i ograniczenia

- Zapas 16 GiB to założenie — do korekty po pierwszych próbach (stała `STORAGE_EXT_RESERVE`).
- Ekran instalacji pokazuje „za mało miejsca” według wolnego miejsca bez zapasu (jak dotąd dla `/data`); ostateczne
  sprawdzenie przy „Zainstaluj” i w menedżerze pobierania odejmuje zapas.
- Kolejność na liście: wewnętrzna, USB 1–8, pamięć rozszerzona, M.2 (kolejność indeksów).
- Formatowanie i zarządzanie pamięcią rozszerzoną zostaje po stronie konsoli; aplikacja niczego tam nie formatuje ani nie
  montuje.

## 9. Bezpieczeństwo nośników (przegląd 1.4.2)

Model zagrożeń: inne homebrew na konsoli nie są granicą zaufania (mogłyby podmienić nasz `eboot`), ale **zawartość nośników
wymiennych i pamięci rozszerzonej jest niezaufana** — można ją przygotować na PC. Wyścigi wymagające równoległego
wrogiego zapisu na zamontowanym dysku są poza modelem.

| Ryzyko | Ochrona |
| --- | --- |
| Gniazdo `/mnt/extN`/`/mnt/usbN` jako dowiązanie albo pusty katalog po odłączeniu | gniazdo otwierane `O_NOFOLLOW\|O_DIRECTORY`; `st_dev` sprawdzany na tym deskryptorze (tryb ścisły); dowiązanie → `ABSENT` |
| Folder aplikacji założony poza zamontowanym dyskiem | `mkdir` po ścieżce, potem `openat(<deskryptor gniazda>, "ps5pcgamelauncher", O_NOFOLLOW\|O_DIRECTORY)` i ten sam `st_dev` co gniazdo — inaczej `NOT_WRITABLE` |
| Plik próbny | nazwa unikalna dla procesu, `openat(…, O_CREAT\|O_EXCL\|O_NOFOLLOW)` względem deskryptora folderu, odczyt kontrolny przez deskryptor (treść unikalna dla próby: exFAT zmienia numer i-węzła przy zmianie nazwy); stare stałe nazwy usuwane tylko jako zwykłe pliki |
| `games`/`presets` jako dowiązanie (USB i pamięć rozszerzona) | test nośnika: `NOT_WRITABLE`; `install_store` (`root_safe`): dwa ostatnie poziomy korzenia gier sprawdzane `lstat` przy instalacji, przeniesieniu, skanie i usuwaniu; presety: `lstat` folderów przy eksporcie, imporcie i liście |
| Przeniesienie gubiące metadane | kopiowane jest wszystko z `.ps5steam/` poza rekordem instalacji i stanem sesji (dzienniki, staging, znaczniki `commit-`/`epic-direct-`, `*.tmp`); błąd `readdir` przerywa kopię; przed usunięciem źródła inwentarz kopii (pliki, bajty) musi się zgadzać |
| Rekord „przeniesiona” na dysku usuwający źródło na innym nośniku | prywatna transakcja `move-<id>.txn` w `state_dir` (`/data`), zapisana po sprawdzeniu kopii, z oboma celami i inwentarzem; odzyskiwanie usuwa źródło tylko z nią i przy zgodnym inwentarzu |
| Folder roboczy i kosz gier lokalnych w `<mount>/Games` | oba w `<mount>/<folder aplikacji>` (na `/data`: prywatny folder gier lokalnych); porządki tylko nazw `.ps5pcgl-copy-`/`-trash-` + 8 cyfr szesnastkowych |
| Rozmiary z dysku przepełniające sumę | suma rozmiarów nasycana; zapotrzebowanie = bajty + blok na plik i folder + 64 MiB + zapas, każda suma sprawdzana; zapas sprawdzany ponownie przed opublikowaniem kopii |

Ograniczenie platformy: `libkernel` tytułu eksportuje tylko `_openat` (bez `mkdirat`, `renameat`, `unlinkat`), więc
`mkdir`, zmiana nazwy i usunięcie pliku próbnego idą po ścieżce, a ich skutek jest sprawdzany przez deskryptory. Pozostałości
po nazwach `.ps5pcgl-copy-*`/`-trash-*` w `<mount>/Games` z wersji przed 1.4.2 nie są już usuwane automatycznie.

Na konsoli (1.4.3, FW 13.60) `_openat` z deskryptorem katalogu zwraca `EINVAL` dla każdego zestawu flag — test nośnika
oznaczał wtedy `/data` i każdy dysk USB jako `NOT_WRITABLE` (`storage.target` 23/121, błąd 22), a zainstalowane gry znikały.
Od poprawki 1.4.3 odmowa `openat` (`EINVAL`, `ENOSYS`, `EOPNOTSUPP`) przełącza moduł na ścieżki jak w 1.4.2: nazwa
otwierana po ścieżce z `O_NOFOLLOW` (ostatni człon nigdy nie jest dowiązaniem) po sprawdzeniu, że folder jest katalogiem
na tym samym `st_dev` co jego deskryptor; odmowa `O_DIRECTORY` przy otwieraniu gniazda — `lstat` (dowiązanie = `ELOOP`)
i zwykłe `open` z porównaniem `st_dev`/`st_ino`. Jednorazowe zdarzenie `storage.target` 9900 (błąd = errno `openat`)
oznacza tryb ścieżek. Widoczność zainstalowanych gier nie zależy od testu zapisu: `storage_target_listable` — `READY`,
`READ_ONLY`, `FULL` albo `NOT_WRITABLE`, którego foldery przeszły kontrole bez zapisu (`StorageTarget.readable`).

Poprawki po przeglądzie 1.4.3. **Bez blokowania:** w trybie ścieżek istniejący wpis jest najpierw sprawdzany `lstat` —
FIFO, urządzenie albo gniazdo w miejscu folderu lub pliku próbnego jest odrzucane przed jakimkolwiek `open` (`ENOTDIR`
dla folderu, poza tym `ENXIO`; dowiązanie = `ELOOP`), a samo `open` ma `O_NONBLOCK`. **Zakotwiczenie zapisu:** bez
`openat` utworzenia nie da się przypiąć do deskryptora, więc przed utworzeniem pliku próbnego każdy człon ścieżki folderu
poniżej punktu montowania przechodzi `lstat` (katalog, nie dowiązanie, ten sam `st_dev`), plik powstaje z
`O_CREAT|O_EXCL|O_NOFOLLOW`, a zanim zostanie zapisany choć bajt: `fstat` (zwykły plik, `st_dev` nośnika), ponowny `lstat`
folderu (ten sam `st_dev`+`st_ino` co sprawdzony) i `lstat` ścieżki pliku (to ten sam plik). Po zmianie nazwy odczyt
zwrotny (treść unikalna dla próby) i te same kontrole; plik jest usuwany po ścieżce tylko, gdy ścieżka nadal wskazuje ten
plik. Gdy cokolwiek się zmieniło, zapisywalność nośnika pozostaje niepotwierdzona: `NOT_WRITABLE` z błędem `ESTALE` —
gry są widoczne, jeśli foldery przechodzą kontrole odczytu, ale nośnik nigdy nie jest miejscem instalacji. **Ryzyko
rezydualne:** podmiana i przywrócenie folderu dokładnie między dwiema kontrolami pozostaje niewykrywalne, a w trybie
`openat` pusty plik może zostać w podmienionym (przeniesionym) folderze. Model zagrożeń: inne homebrew nie są granicą
zaufania (mają te same uprawnienia); nośniki wymienne są niezaufane, ale exFAT nie ma dowiązań symbolicznych, a podmiana
w trakcie próby wymaga programu działającego na konsoli. **Duplikaty:** instalacja na nośniku `NOT_WRITABLE` (widocznym
tylko dzięki kontrolom odczytu) nigdy nie zastępuje tej samej gry na zweryfikowanym miejscu (`READY`, `READ_ONLY`, `FULL`)
ani na dysku wewnętrznym — `install_scan` pomija taki duplikat, a interfejs (`installed_find`) i menedżer pobierania
(`installed_locked`: szczegóły, uruchomienie) wybierają tak samo: pierwszy poprawny rekord `INSTALLED` w kolejności skanu,
inaczej pierwszy rekord. **Kolejka:** ponowienie „spróbuj teraz” wpisu czekającego na nośnik (`DL_ERR_STORAGE`) dotyczy
tylko identycznego żądania — ta sama operacja, cel, cel przeniesienia i wybór „Usuń grę i dane”; inaczej `EEXIST`.
