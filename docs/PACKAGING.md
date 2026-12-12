# Pakiet PS5 (.pkg) i tło na ekranie głównym

[English version](en/PACKAGING.md)

**2026-11-02, PS5:** tło na ekranie głównym **działa** (1.0.1 / `16b95e2207d1`, instalacja folderowa). Pakiet `.pkg` instaluje się, ale **nie startuje** (CE-100096-6, §6) — do wyjaśnienia; dystrybucja na razie instalacją folderową.

Stan: **zaimplementowane na hoście 2026-11-02** (wersja 1.0.0). Tło: build `a44672558143` (pliki `pic0.dds`/`pic1.dds`
w pakiecie). Pierwszy pakiet: **`PS5-PC-Game-Launcher-1.0.0.pkg`**, build `60b652e5e41c` (bez hosta logów), 52 644 411 B,
SHA-256 `acad221fa7a0539b2f3406f1341d019779657d2952eb8b0dc309e0481661295a`, obraz `\x7FFIH`, raport gotowości bez problemów
(`eboot.bin: FakeAuthoritySelf`) — 2026-11-02 (§2.4); próby PS5 — §5.

## 1. Tło na ekranie głównym

Ekran główny PS5 pokazuje za zaznaczonym kafelkiem grafikę aplikacji. Ikona (`sce_sys/icon0.png`, 512×512) była od pozycji 67;
od wersji 1.0.0 pakiet ma też tło:

| Plik | Znaczenie | Format |
| --- | --- | --- |
| `sce_sys/pic0.dds` | tło zaznaczonego kafelka | 3840×2160, BC7_UNORM, nagłówek DDS z DX10, 1 powierzchnia, 1 poziom mipmap |
| `sce_sys/pic1.dds` | tło przejścia przy uruchamianiu | jak wyżej (te same bajty co `pic0.dds`) |

- Grafika powstaje przy każdym buildzie z kodu (`scripts/home_background.py`, Pillow): ciemny granatowy gradient w kolorach ikony
  (`#172638`, akcent `#7eccef`), jasne smugi, przygaszona siatka kart gier (biblioteka) i duży monitor z ikony z symbolem
  odtwarzania po prawej — lewa część zostaje spokojna, bo konsola rysuje tam nazwę i ikonę. Bez cudzych grafik.
- Kodowanie BC7: własne narzędzie `packaging/bc7_dds.c` (C, budowane na Macu przez `native_app.py`): tryb 6 BC7 dla każdego
  bloku 4×4 (punkty końcowe z osi głównej + jedna poprawka metodą najmniejszych kwadratów, p-bit 1, więc nieprzezroczystość
  zostaje 255). Nagłówek jak w plikach `pic0.dds` innych aplikacji PS5 (flagi `0xA1007`, `DXGI_FORMAT_BC7_UNORM` = 98,
  tryb alfa 1); rozmiar 8 294 548 bajtów.
- Instalacja folderowa (`/data/homebrew/PPSA99587` przez ShadowMountPlus): SMP kopiuje pliki `*.png`, `*.dds` i `*.at9`
  z `sce_sys` do `/user/appmeta/PPSA99587` **tylko przy pierwszej rejestracji**. Na konsoli, gdzie kafelek już jest, tło pojawi się
  po `python3 scripts/native_app.py reregister --mode meta` (narzędzie zapisuje teraz także `pic0.dds`/`pic1.dds` do
  `/user/appmeta/PPSA99587` i `/user/app/PPSA99587/sce_sys`, z kopią zapasową i trybem `restore` jak dla ikony;
  [REBRAND.md](REBRAND.md) „Kafelek na Home”) i ponownym uruchomieniu konsoli. Instalacja z `.pkg` kopiuje je sama.
- Pliki tła są w `PACKAGE_FILES` (`scripts/native_app.py`), więc trafiają do instalatora, aktualizatora (limit plików
  aktualizatora 8 → 10, `console/update_screen.c`) i pakietu `.pkg`.

## 2. Pakiet `.pkg`

### 2.1 Do czego

Dystrybucja dla innych osób: jeden plik instalowany na konsoli z jailbreakiem menedżerem pakietów, bez Maca, bez pldmgr
i bez instalatora-payloadu. Dotychczasowa ścieżka (`native_app.py install`/`update` przez pldmgr, [DEPLOYMENT.md](DEPLOYMENT.md))
zostaje dla rozwoju.

### 2.2 Budowanie

```sh
python3 scripts/native_app.py pkg          # build GPU bez --log-host, potem pakowanie
```

Wynik w `dist/pkg/`:

- `PS5-PC-Game-Launcher-<wersja>.pkg` — pakiet (debug fPKG aplikacji PS5 typu homebrew),
- `PS5-PC-Game-Launcher-<wersja>.pkg.sha256`,
- `pkg-build-info.json` — wersja, build, Content ID, `contentVersion`, wersja pakietu, rozmiar, SHA-256, sumy plików, rewizja
  biblioteki, raport gotowości do uruchomienia i ostrzeżenia.

Zasady:

- Pakiet do dystrybucji jest zawsze budowany **bez** `--log-host` — aplikacja nie wysyła wtedy diagnostyki UDP na adres Maca
  autora (`pkg_build.build_pkg` odmawia pakietu z ustawionym hostem logów).
- Zawartość: dokładnie pliki pakietu aplikacji (`PACKAGE_FILES`: `eboot.bin`, `sce_module/libc.prx`, `sce_sys/icon0.png`,
  `pic0.dds`, `pic1.dds`, `param.json`, `lapy.elf`, `psfwd/…`), skopiowane do czystego katalogu `build/pkg-stage`; każdy plik
  jest sprawdzany z sumą z `dist/native-build-info.json`.
- Identyfikatory z `param.json`: Title ID `PPSA99587`, Content ID `XX0000-PPSA99587_00-PS5PCGL000000001` (od 1.2.13; wcześniej
  `UP9000-PPSA99587_00-PS5STEAM00000001` z prefiksem Sony; ten sam Title ID i kafelek co instalacja folderowa), `contentVersion` z wersji aplikacji ([VERSIONING.md](VERSIONING.md)).
- Wersja pakietu (`NN.NN`, wymagana przez format): `MAJOR.MINOR` wersji aplikacji (1.0.0 → `01.00`). Numer poprawki jest
  w nazwie pliku i w `contentVersion`.

### 2.3 Narzędzie

- `packaging/pkgtool/` — mały program .NET (`Program.cs`, `pkgtool.csproj`, GPL-3.0-or-later) na bibliotece
  [LibProsperoPkg](https://github.com/drakmor/LibProsperoPkg) (GPL-3.0-or-later). Wywołuje `ProsperoPackageBuilder.Build`
  w trybie `Homebrew`, format `DebugImage` (klucz montowania z Content ID i zerowego kodu dostępu — bez licencji/RIF).
- **Moduły nie są ponownie podpisywane.** `eboot.bin` i `psfwd/eboot.bin` podpisuje już `native_app.py` (SELF), `libc.prx` to
  podpisany moduł systemowy. Natomiast `lapy.elf` i `psfwd/launcher.elf` to surowe pliki ELF, które aplikacja sama wysyła do
  loadera ELF — gotowy „packager homebrew” biblioteki zamieniłby każdy `*.elf` w SELF i zepsułby je; dlatego narzędzie używa
  ogólnego buildera z `LicenseFree=false`, `FakeSignSelfModules=false`.
- Biblioteka **nie jest w repozytorium**: `scripts/pkg_build.py` pobiera ją do `.toolchain/pkg-src/LibProsperoPkg` w rewizji
  z `packaging/pkgtool/UPSTREAM.json` (sprawdza rewizję i czystość katalogu) i buduje narzędzie `dotnet build` do
  `build/pkgtool`. **Na macOS w kontenerze** `mcr.microsoft.com/dotnet/sdk:10.0` (Docker Desktop): .NET dla macOS nie ma
  SHA3-256 (`SHA3_256.IsSupported` = false), a PFS PS5 używa go do kluczy i skrótów — pierwsza próba na hoście 2026-11-02
  skończyła się `PlatformNotSupportedException`. Repozytorium jest montowane pod tą samą ścieżką, pamięć NuGet w
  `.toolchain/nuget`. Na Linuksie wystarczy .NET SDK 10. Biblioteka zawiera dane do podpisywania pakietów PS5
  (debug) — dlatego trzymamy ją poza repozytorium.

### 2.4 Uprawnienie do uruchomienia biblioteki

Budowanie i uruchomienie narzędzia wykonuje kod pobrany z zewnątrz (LibProsperoPkg, pakiety NuGet .NET, obraz .NET SDK).
W sesji 2026-11-02 automatyczny tryb uprawnień asystenta zablokował ten krok, więc `python3 scripts/native_app.py pkg`
uruchamia użytkownik w terminalu. Pierwsze uruchomienie (narzędzie na hoście macOS) przerwał brak SHA3-256; drugie (kontener
.NET) zbudowało pakiet 1.0.0.

### 2.5 Instalacja na konsoli

Wymagania: PS5 z jailbreakiem z obsługą fPKG (na FW 13.60: Relapse z `kstuff` — wymagany do uruchamiania pakietów fPKG —
oraz instalator pakietów, np. etaHEN „Direct Package Installer”/Itemzflow albo PS5 Xplorer).

1. Skopiuj `PS5-PC-Game-Launcher-<wersja>.pkg` na USB (exFAT) albo wyślij menedżerem pakietów przez sieć.
2. Zainstaluj pakiet instalatorem z jailbreaka.
3. Uruchom kafelek „PS5 PC Game Launcher”. Dane aplikacji są poza pakietem (`/data/ps5pcgamelauncher`), więc reinstalacja
   i aktualizacja pakietu ich nie usuwa.

**Uwaga — konsola z instalacją folderową:** pakiet ma ten sam Title ID (`PPSA99587`) co instalacja w
`/data/homebrew/PPSA99587` (ShadowMountPlus). Nie instaluj pakietu obok aktywnej instalacji folderowej, dopóki próba P4 (§5)
nie potwierdzi, jak system i SMP się wtedy zachowują; najpierw usuń kafelek folderowy w SMP (dane w `/data/ps5pcgamelauncher`
zostają).

## 3. Testy (host)

- `tests/test_bc7_dds.py` — koder BC7 (ASan/UBSan): nagłówek identyczny z plikami PS5, niezależny dekoder trybu 6 (PSNR > 36 dB
  na gradiencie z szumem, nieprzezroczystość), bloki jednolite i dwukolorowe, odmowa złych rozmiarów i danych.
- `tests/test_pkg_build.py` — format `VERSION`, `contentVersion`, wersja pakietu, katalog do pakowania (dokładnie pliki pakietu,
  bez dowiązań), odmowy przed użyciem biblioteki (host logów, stary `param.json`, zmieniony plik).
- `tests/test_reregister.py`, `tests/test_update.py`, `tests/test_installer.py` — 10 plików pakietu, `pic0`/`pic1` w trybie META
  i `restore`.

## 4. Pliki

`scripts/home_background.py`, `packaging/bc7_dds.c`, `scripts/pkg_build.py`, `packaging/pkgtool/{Program.cs,pkgtool.csproj,UPSTREAM.json}`,
`scripts/native_app.py` (`render_background`, `write_param`, akcja `pkg`), `console/reregister_screen.c`, `console/update_screen.c`.

## 5. Próby PS5

| Nr | Próba | Oczekiwane |
| --- | --- | --- |
| P1 | Aktualizacja (`native_app.py update`), potem `reregister --mode meta`, restart konsoli | zaznaczony kafelek pokazuje nowe tło; ikona i nazwa bez zmian |
| P2 | Uruchomienie z kafelka | tło przejścia (`pic1.dds`), aplikacja startuje normalnie |
| P3 | `reregister --mode restore` (wycofanie) | wraca poprzedni stan metadanych |
| P4 | `.pkg` na konsoli **bez** instalacji folderowej (albo po jej usunięciu w SMP): instalacja, start, logowanie bez QR (dane w `/data`), gra | wszystko jak przy instalacji folderowej; tło i ikona z pakietu |
| P5 | Aktualizacja `.pkg` nowszą wersją | instalator przyjmuje nowszą wersję; dane zostają |

## 6. Pakiet 1.0.0 nie startuje (2026-11-02) — warianty podpisu

Próba użytkownika: po instalacji `PS5-PC-Game-Launcher-1.0.0.pkg` tło działało, ale uruchamiała się stara instalacja folderowa
(ten sam Title ID, SMP montuje `/data/homebrew/PPSA99587`). Po pełnym odinstalowaniu i instalacji z pakietu aplikacja **nie
startuje**. Pakiet był bez hosta logów, więc nie wiadomo, czy `eboot.bin` w ogóle się załadował.

Różnica względem homebrew pakowanych przez LibProsperoPkg: nasz `eboot.bin` (SELF z narzędzia `native_app.py`) ma identyfikator
uprawnień `0x3100000000000002` (jak biblioteka dynamiczna), a biblioteka dla programu wykonywalnego (`e_type 0xFE10`) daje
`0x3100000000000001`; nasz `libc.prx` ma kontener `0xEEF51454`, a biblioteka robi SELF `0x1D3D154F`. Instalacja folderowa
przez SMP to toleruje; w pakiecie (PFS) — prawdopodobnie nie (NIESPRAWDZONE).

Warianty (`native_app.py pkg --sign a|b`):

| Wariant | `eboot.bin`, `sce_module/libc.prx` | Nazwa |
| --- | --- | --- |
| `a` | jak w instalacji folderowej (podpis `native_app.py`) | `…-a.pkg` |
| `b` (domyślny od 1.0.1) | surowe ELF-y z tego samego buildu (`build/native/eboot.elf`, `libc.raw.elf`, sumy w `native-build-info.json` `raw_sha256`) podpisane przez `ProsperoFself.MakeFself` biblioteki | `….pkg` |

`lapy.elf` i `psfwd/launcher.elf` zostają surowe w obu wariantach (aplikacja wysyła je do loadera ELF).

Diagnostyka (tylko konsola autora): `python3 scripts/native_app.py pkg --diagnostic --log-host $LOG_HOST --sign b` →
`…-diag-b.pkg` z logami UDP; odbiór: `/usr/bin/python3 scripts/native_app.py capture --host $PS5_HOST` przed uruchomieniem
kafelka. Brak `app.start` = loader odrzucił moduł (podpis/pakiet); `app.start` i dalsze zdarzenia = problem w aplikacji.
Kontrola środowiska: przykładowy pakiet biblioteki `src/HomebrewTest/UP9000-PPSA99099_00-PROSPERO00000000-A0100-V0100.pkg`
(w `.toolchain/pkg-src/LibProsperoPkg`) — jeśli i on nie startuje, brakuje obsługi fPKG (kstuff) na konsoli.

**Błąd biblioteki przy wariancie `b` (2026-11-02):** `IndexOutOfRangeException` w `ProsperoNapsLayoutBuilder.BuildU2c`. Gdy liczba
bloków obrazu (`NumUBlocks`) jest wielokrotnością 8, format ma dodatkową, końcową grupę u2c (`(NumUBlocks + 8) >> 3`), a kod
czytał jej bazę z `first[8 * g]` — poza tablicą. Wariant `a` budował się tylko dlatego, że jego rozmiary dawały inną liczbę
bloków. Łatka `packaging/pkgtool/patches/0001-naps-u2c-trailing-group.patch`: baza końcowej grupy = indeks terminatora (jak
`Delta` dla bloków za ostatnim). `scripts/pkg_build.py` przywraca pobraną bibliotekę do przypiętej rewizji i nakłada łatki
z tego katalogu (opis w `UPSTREAM.json` `patches`). Wcześniejsze 17-minutowe „zawieszenie” tego samego buildu nie miało
wyjścia (postęp był przechwytywany) — od teraz narzędzie wypisuje postęp z czasem na bieżąco.
