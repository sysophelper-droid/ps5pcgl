# Nośniki docelowe gier — zadanie 40 (WP-A)

[English version](en/STORAGE_TARGETS.md)

Status: zaimplementowane i przetestowane na hoście (macOS, APFS + obrazy exFAT/FAT32).
Próby PS5 — do wykonania z użytkownikiem (weryfikacja).
Moduł: `src/storage_targets.{h,c}`. Bez sieci, bez mbedTLS, bez sekretów; kompiluje się
we wszystkich trzech wariantach (payload, payload interaktywny, natywny).

## Cele

| Indeks | Id (ustawienia) | Montowanie | Katalog gier | Etykieta |
| --- | --- | --- | --- | --- |
| 0 | `STORAGE_ID_INTERNAL` = 1 | `/data` | `/data/ps5pcgamelauncher/games` | „Pamięć wewnętrzna” |
| 1–8 | `STORAGE_ID_USB(n)` = 16+n | `/mnt/usb0` … `/mnt/usb7` | `/mnt/usbN/ps5pcgamelauncher/games` | „USB 1” … „USB 8” |
| 9–10 | `STORAGE_ID_EXT(n)` = 32+n | `/mnt/ext0` (pamięć rozszerzona USB), `/mnt/ext1` (M.2) | `/mnt/extN/ps5pcgamelauncher/games` | „Pamięć rozszerzona”, „Dysk SSD M.2” — [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md) |

Etykieta nigdy nie zawiera nazwy woluminu (może zawierać dane osobowe) ani ścieżki
urządzenia. Id jest stałe dla gniazda montowania i służy do zapamiętania domyślnego
nośnika w ustawieniach (integrator dopisuje pole w magazynie ustawień).

## Wykrywanie (`storage_targets_refresh`, `storage_target_probe`)

Dla każdego gniazda kolejno:

1. `stat(mount)` — brak/nie katalog → `ABSENT` (`ENOENT`/`ENOTDIR`).
2. USB (tryb ścisły, domyślny): `st_dev` gniazda musi różnić się od `/mnt`. Pusty katalog
   `/mnt/usbN` pozostawiony po odłączeniu → `ABSENT` (`ENXIO`).
3. `fstatfs` (na konsoli natywnie `_fstatfs` z `libkernel` — `fstatfs` eksportuje tylko
   `libkernel_sys`; w payloadzie `fstatfs` z `libc.a`): typ systemu plików, wolne
   (`f_bavail × f_bsize`, ujemne → 0) i całkowite miejsce, rozmiar bloku.
4. Typ: `exfat`/`exfatfs` → EXFAT; `msdos`/`msdosfs`/`vfat` → FAT → `UNSUPPORTED`
   (`EFBIG`: limit 4 GiB na plik); `ufs`/`apfs`/`zfs`/`tmpfs`/`pfs`/… → POSIX;
   inne → UNKNOWN (dopuszczone, reguły nazw exFAT i tak obowiązują wszędzie).
5. `MNT_RDONLY` → `READ_ONLY` (`EROFS`).
6. Test atomowego zapisu (`.ps5pcgl-probe`) w `<mount>/ps5pcgamelauncher` (dopóki istnieje tylko stary: `<mount>/ps5steam`), jeśli istnieje, lub w `<mount>`. Nośnik USB, który właśnie stał się gotowy, przechodzi najpierw `app_paths_rebrand_mount` (pozycja 67, `docs/REBRAND.md`):
   od 1.4.2 `.ps5pcgl-probe-<pid>.tmp` (`openat` względem deskryptora folderu, `O_CREAT|O_EXCL|O_NOFOLLOW`, 512 B
   treści unikalnej dla próby, `fsync`) → `rename` na `.ps5pcgl-probe-<pid>` → odczyt przez deskryptor i porównanie →
   `unlink`. Gniazdo dysku otwierane bez podążania za dowiązaniem, folder aplikacji przez `openat(…, O_NOFOLLOW)` na tym
   samym urządzeniu, dowiązane `games`/`presets` → `NOT_WRITABLE` (`docs/EXTENDED_STORAGE.md` sekcja 9). Pozostałość po
   awarii (zwykły plik o starej stałej nazwie `.ps5pcgl-probe`/`.ps5steam-probe`) jest usuwana; obcy wpis o takiej nazwie
   (np. katalog) nie jest ruszany i nie przeszkadza. Niepowodzenie → `NOT_WRITABLE` z `errno` (np. `/data` bez
   przyznania przez Lapy → `EACCES`/`EPERM`). Test jest serializowany mutexem: równoległe
   `refresh` (wątek hot-plug) i `storage_target_probe` (menedżer pobierania) w jednym procesie używałyby tej
   samej nazwy pliku i wzajemnie go usuwały (fałszywe `NOT_WRITABLE`; poprawka weryfikatora).
7. Ponowny odczyt wolnego miejsca → `READY`.

`storage_targets_refresh` zwraca liczbę gotowych celów i zwiększa `generation` tylko wtedy,
gdy zmienił się id/stan/typ/ścieżka któregoś gniazda (podłączenie/odłączenie USB,
przyznanie `/data`). UI może wołać ją cyklicznie z wątku roboczego (operacje plikowe —
nie z wątku UI) i odświeżać widok przy zmianie `generation`.

## Wybór domyślny (`storage_targets_default`)

Kolejność: zapamiętany id (gdy `READY` i mieści `required`) → pamięć wewnętrzna →
gotowy USB z największą ilością wolnego miejsca. Brak gotowych → `-1/ENOENT`, wszystkie
za małe → `-1/ENOSPC`. Wywołujący przekazuje `required` już z zapasem
(`INSTALL_SPACE_RESERVE`, 64 MiB) — patrz [INSTALL_STORE.md](INSTALL_STORE.md).

## Reguły nazw (exFAT + Windows/Wine)

`storage_name_component_check` / `storage_relative_path_check` zwracają `STORAGE_NAME_*`:

| Kod | Reguła |
| --- | --- |
| `EMPTY` | pusta nazwa, `//`, `/` na końcu |
| `DOT` | element `.` lub `..` |
| `CHAR` | `< > : " / \ \| ? *` (także `C:`, `\`) |
| `CONTROL` | 0x00–0x1F oraz 0x7F |
| `TRAILING` | spacja lub kropka na końcu elementu |
| `RESERVED` | `CON PRN AUX NUL COM1–9 LPT1–9`, bez względu na wielkość liter i rozszerzenie (`con.txt`) |
| `TOO_LONG` | element > 255 jednostek UTF-16 (znak spoza BMP liczy się podwójnie) |
| `UTF8` | niepoprawne UTF-8 (nadmiarowe kodowanie, surogaty, > U+10FFFF, ucięte) |
| `PATH_TOO_LONG` | ścieżka ≥ 1024 bajty |
| `ABSOLUTE` | ścieżka zaczyna się od `/` |

Porównanie bez wielkości liter (`storage_name_compare_fold`, `storage_name_hash_fold`):
proste odwzorowanie wielkich liter dla ASCII, Latin-1, Latin Extended-A (w tym polskie
litery), podstawowej greki i cyrylicy. Inne pismo porównywane jest dokładnie — tabela
upcase exFAT obejmuje więcej znaków, więc kolizja w innym piśmie może nie zostać wykryta
(znane ograniczenie, w praktyce manifesty Steam używają ASCII).

## Diagnostyka

Zdarzenie `storage.target` przy każdej zmianie gniazda w `refresh`:
`result = gniazdo×100 + stan×10 + typ` (gniazdo 0 wewnętrzna, 1–8 USB, 9–10 `/mnt/ext0`–`/mnt/ext1`; stan
`STORAGE_STATUS_*` 0–5; typ `STORAGE_FS_*` 0–3), `error` = wolne GiB (≤ 1 000 000) dla
`READY`, w przeciwnym razie `errno`. Bez ścieżek, nazw woluminów i identyfikatorów.

## Teksty UI (`storage_status_text`)

Gotowy · Nośnik niepodłączony · Brak zapisu na nośniku · Nośnik tylko do odczytu ·
Nieobsługiwany system plików (użyj exFAT) · Błąd odczytu nośnika.

## Testowalność

`storage_targets_set_roots_for_test(internal, usb_parent, require_usb_mount)` podmienia
korzenie (`/data`, `/mnt`); `require_usb_mount=0` pozwala używać zwykłych katalogów jako
gniazd USB. Ustawienia statyczne — tylko przed `refresh`, nie wielowątkowo.

## Decyzje

- Pamięć rozszerzona PS5 (`/mnt/ext*`) od 1.4.2: [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md) (wcześniej poza zakresem — brak możliwości testu).
- FAT32 odrzucany jako cel gier (pliki > 4 GiB); NTFS PS5 nie montuje.
- Korzeń prywatny aplikacji (`app_paths`, WP-F) nie jest tu używany: katalog gier na
  pamięci wewnętrznej to zawsze `/data/ps5pcgamelauncher/games` (DESIGN §2); bez przyznania `/data`
  cel wewnętrzny jest po prostu niegotowy.
