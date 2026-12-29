# Zależności i pochodzenie przykładu

[English version](THIRD_PARTY.en.md)

W wersji 1.3.0 archiwum ZIP aplikacji zawiera launcher, pomocnik Lapy, program kafelków ekranu głównego
i host Wine (`pw.bin`). Moduły Wine i komponenty zgodności gier trafiają do
[wydania runtime'u 0.2.0-ps5steam.36](../../releases/tag/runtime-0.2.0-ps5steam.36).
To wydanie wskazuje także źródła pliku `pw.bin`.

Kod ABI powiadomienia w `src/main.c` oparto na przykładzie `samples/hello_world/main.c`
z [ps5-payload-sdk v0.44](https://github.com/ps5-payload-dev/sdk/tree/v0.44/samples/hello_world).
Oryginalny przykład: Copyright (C) 2023 John Törnblom, GPL-3.0-or-later.
Kod własny tego prototypu również udostępniamy na GPL-3.0-or-later; tekst licencji znajduje się w `LICENSE`.
Wybór licencji nie oznacza publikacji projektu ani danych użytkownika.

SDK jest pobierany z repozytorium autora i przechowywany lokalnie w `.toolchain/`.
Zgodnie z jego README większość SDK jest na GPLv3+, a nagłówki FreeBSD mają licencje BSD.
LLVM jest odrębną zależnością z Homebrew; jego licencja to Apache-2.0 WITH LLVM-exception.
Nie kopiujemy bibliotek ani nagłówków z oficjalnego, zamkniętego SDK Sony.

Parser JSON klienta: [cJSON v1.7.19](https://github.com/DaveGamble/cJSON/tree/v1.7.19),
Copyright (c) 2009–2017 Dave Gamble and cJSON contributors, MIT. Oryginalne pliki
oraz licencja są w `third_party/cjson/`, z przypiętymi SHA-256 w UPSTREAM.json.
`src/contract_json.c` ustawia limit zagnieżdżenia i lokalnie wycisza ostrzeżenia
zgodności nagłówków SDK/macOS przy kompilacji zależności; nie zmienia jej źródeł.
Walidacja UTF-8, duplikatów, liczb, zakresów i DTO jest własną warstwą kontraktu.

Hostowy [jsonschema](https://github.com/python-jsonschema/jsonschema) 4.26.0 (MIT)
i jego zależności są przypięte w `contract/requirements.txt`, instalowane w
`.toolchain/contract-python/`. Służą serwisowi diagnostycznemu i testom;
nie trafiają do pakietu PS5. Schemat korzysta z JSON Schema Draft 2020-12.

Mbed TLS 3.6.7 jest budowany z oficjalnego archiwum o sumie przypiętej
w `network-deps.lock.json`. Autorzy: The Mbed TLS Contributors. Licencja podwójna
Apache-2.0 OR GPL-2.0-or-later; zachowano pełny tekst w `third_party/mbedtls/LICENSE`.
Dobór funkcji w `src/tls_config.h` oparto na konfiguracji `configs/config-suite-b.h`.
[Źródłowe wydanie](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-3.6.7).
Deklaracje natywnych funkcji sieciowych odpowiadają publicznym API z
[SDK netdb.c](https://github.com/ps5-payload-dev/sdk/blob/v0.44/libc/netdb.c)
i [OpenOrbis Net.h](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/Net.h).

Źródła: [SDK](https://github.com/ps5-payload-dev/sdk),
[LLVM](https://llvm.org/docs/DeveloperPolicy.html#licensing).

## Backend graficzny

Deklaracje ABI i inicjalizację VideoOut w `src/video_ps5.c` zaadaptowano z
[SDL_ps5video.c](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/video/ps5/SDL_ps5video.c),
Copyright (C) 1997–2018 Sam Lantinga. Algorytm układu pamięci w
`src/video_layout.c` zaadaptowano z
[SDL_ps5tilemap.c](https://github.com/ps5-payload-dev/SDL/blob/37acbcac579944f196c1620c44b108cf52985749/src/video/ps5/SDL_ps5tilemap.c),
Copyright (C) 2026 John Törnblom. Oba źródła mają licencję zlib;
pełne noty zachowano w `assets/SDL-LICENSE.txt`. Nasze pliki oznaczają adaptację;
nie stanowią oryginalnego kodu SDL. Projekt nie linkuje całej biblioteki SDL.

Deklaracje ABI i schemat inicjalizacji pada w `src/input_ps5.c` zaadaptowano
z [SDL_ps5joystick.h](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/joystick/ps5/SDL_ps5joystick.h)
i [SDL_ps5joystick.c](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/joystick/ps5/SDL_ps5joystick.c),
Copyright (C) 1997–2015 Sam Lantinga, zlib. Pełna nota jest dołączona
w `assets/SDL-LICENSE.txt`; źródła przypięto też w `assets/graphics-sources.json`.

## Fonty

Barlow Regular i Barlow Semi Condensed SemiBold: Copyright 2017 The Barlow
Project Authors, [projekt Barlow](https://github.com/jpt/barlow), licencja
SIL Open Font License 1.1, pełny tekst `assets/fonts/OFL.txt`.
Pliki pochodzą z repozytorium Google Fonts. Dokładne rewizje i SHA-256 zapisano
w `assets/fonts/sources.json`. `assets/font_data.h` zawiera bitmapy glifów
wygenerowane z tych fontów przez `scripts/generate_fonts.py`.
Pillow 12.0.0 służy wyłącznie do generowania fontów i podglądu na Macu;
nie jest częścią kodu uruchamianego na PS5.

## Natywny pakiet aplikacji

`third_party/native-app/` zawiera narzędzia budowania, skrypt linkera,
CRT i źródła generatora modułu startowego z ps5-native-app-boilerplate,
Copyright (C) 2026 BlackBearReloaded, GPL-3.0-or-later.
Dokładna kopia źródłowa pochodzi z
[forka mpereiraesaa, rewizja 38c9175869f101c8ab7f2c14195c69c5e581e905](https://github.com/mpereiraesaa/ps5-native-app-boilerplate/tree/38c9175869f101c8ab7f2c14195c69c5e581e905).
Oryginalne repozytorium BlackBearReloaded zwracało HTTP 404 podczas pobierania;
użyto dostępnego forka i zachowano autorstwo oryginału. Lista plików i sumy
są w `third_party/native-app/UPSTREAM.json`; pełna licencja w tym samym katalogu.

Przypięte pliki pozostają niezmienione. `scripts/native_imports.py` generuje
kopię czytnika metadanych w `build/native/elf_object.cpp` z jedną własną korektą:
dla biblioteki `libSceAppContent` nazwa modułu to `libSceAppContentUtil`.
Różnicę potwierdzono odczytem metadanych eksportów na własnej konsoli 13.60.
Manifest pakietu zapisuje to mapowanie i sumy źródeł generatora. Wynikowy ELF
jest dodatkowo sprawdzany pod kątem poprawnej pary nazw.
`console/appcontent_stub.c` zawiera wyłącznie własne metadane linkera;
jego implementacje nie trafiają do pakietu. Aplikacja wywołuje moduł systemowy.

`sce_module/libc.prx` jest generowany z tych źródeł, nie kopiowany z konsoli
ani zamkniętego SDK. SHA-256 wyniku musi wynosić
`e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036`.
To moduł zgodności z loaderem, a nie implementacja biblioteki C.
Narzędzie hostowe linkuje zlib z macOS do kompresji kontenera.

## Serwis Node/TypeScript — zadanie 09

Runtime hosta: Node.js 22.23.2 (Node.js, licencja MIT i licencje komponentów
w dystrybucji). Kod serwisu używa wbudowanych HTTPS, Crypto, FS i Net.
Zależności npm są przypięte z integralnością archiwów w service/package-lock.json:
Ajv 8.20.0 (MIT) z zależnościami; narzędzia deweloperskie TypeScript 7.0.2
(Apache-2.0) i @types/node 22.20.5 (MIT). npm ci jest uruchamiane z --ignore-scripts.
Pliki licencji pozostają w zainstalowanych pakietach node_modules; ten katalog
nie jest kopiowany do PS5 ani archiwum źródeł. Archiwum zachowuje lockfile.

Źródła: https://nodejs.org/ oraz https://github.com/ajv-validator/ajv,
https://github.com/microsoft/TypeScript i https://github.com/DefinitelyTyped/DefinitelyTyped.

## Steam QR — zadanie 10

steam-session 1.9.4 (Alex Corn / DoctorMcKay, MIT), wraz z przypiętymi zależnościami
w service/package-lock.json. Źródło: https://github.com/DoctorMcKay/node-steam-session.
Działa na Macu, nie jest kopiowane jako runtime do PS5. Własny adapter usuwa
surowy listener debug i udostępnia wyłącznie DTO kontraktu.

QR-Code-generator Project Nayuki (MIT), C: third_party/qrcodegen/qrcodegen.c i .h,
rewizja 3c6d0b3cefb4e049dc337e82237c9644399716a8. Oryginalne źródła i licencja
w nagłówkach zachowane bez zmian; sumy zapisano w UPSTREAM.json i sprawdzamy
przed kompilacją. Własny wrapper ogranicza wejście do wyzwania Steam i wersji 10.
Na natywnej PS5 mapuje brakujący symbol __assert na wewnętrzny trap, zachowując
sprawdzanie niezmienników. Źródło: https://github.com/nayuki/QR-Code-generator.
Te same pliki, bez zmian (sumy jak wyżej), są kopiowane do forka runtime prospero-win (łatka 0059: `native/qrcodegen.c/.h`,
runtime `0.2.0-ps5steam.20`, kod QR adresu WWW otwartego przez grę — [docs/RUNTIME_20.md](docs/RUNTIME_20.md) §0.2); tam
kompilowane bez `assert` (`native/pw_url_qr.c`), licencja MIT w nagłówkach i w `THIRD_PARTY.md` forka.

## Sesja klienta Steam — zadanie 12

steam-user 5.3.0 (Alex Corn / DoctorMcKay, MIT), typy @types/steam-user 5.1.1
(MIT). Źródło: https://github.com/DoctorMcKay/node-steam-user.
Wersje oraz integralność wszystkich zależności npm: service/package-lock.json;
instalacja z --ignore-scripts. Runtime działa wyłącznie na Macu.
Adapter wyłącza zapis plików, automatyczne odnawianie i automatyczne logowanie
webowe. Dla przypiętej wersji opakowuje wewnętrzne _getLoginSession, aby usunąć
surowe listenery debug przed użyciem tokenów. Pliki upstream nie są modyfikowane.

## Natywny transport Steam (sekcja D)

Publiczne odniesienia do protokołu: steam-session 1.9.4 i steam-user 5.3.0 (MIT),
z sumami referencyjnymi w steam-protocol.lock.json. Ich implementacje w Node
pozostają narzędziami referencyjnymi/testowymi, nie są częścią natywnego runtime PS5.

miniz tinfl 3.1.0, Rich Geldreich i współautorzy, MIT: third_party/miniz/.
Źródło: [miniz 3.1.0](https://github.com/richgel999/miniz/tree/3.1.0).
Niezmienione pliki upstream mają sumy w UPSTREAM.json; miniz_export.h to
mały, generowany nagłówek z makrem eksportu. Kompilowane jest tylko inflate.

Dane certyfikatów CA Mozilli z wbudowanej listy głównych certyfikatów dystrybuowanej przez
Node.js v22.23.2, MPL-2.0: assets/certificates/steam-roots.pem. Pochodzenie, liczba
i SHA-256 są w sąsiednim UPSTREAM.json. Wygenerowana publiczna reprezentacja
w C to src/steam_roots.h. Nie zawiera żadnych kluczy prywatnych.

## Sekcje E–G: pobieranie gier, runtime, Steamworks, UI 2.0 (integracja)

Dokładne adresy, rewizje i sumy SHA-256 każdego pliku są w `third_party/*/UPSTREAM.json`
(i w plikach `PROVENANCE`); poniżej skrót. Komponenty oznaczone „tylko budowa/testy” nie trafiają
do pakietu PS5.

### Kompilowane do aplikacji PS5

- **stb_image 2.30** — [nothings/stb](https://github.com/nothings/stb/tree/013ac3beddff3dbffafd5177e7972067cd2b5083),
  MIT lub domena publiczna (`third_party/stb/LICENSE`). `src/cover_image.c` kompiluje dołączony nagłówek z obsługą
  JPEG i PNG. Rewizja i sumy plików są w `third_party/stb/UPSTREAM.json`.
- **LZMA SDK 25.01** (Igor Pavlov, [ip7z/7zip](https://github.com/ip7z/7zip) rewizja
  `5e96a8279489832924056b1fa82f29d5837c9469`, archiwum SHA-256 `723adfb79067f4f6611a12228017f8528a617b23ec5e1b55273732f534015069`),
  domena publiczna (nagłówki plików „Igor Pavlov : Public domain”; `License.txt` to ogólna nota 7-Zip).
  Tylko dekoder `LzmaDec.c` + nagłówki w `third_party/lzma/`, kompilowane przez `src/steam_lzma.c`.
- **zstd v1.5.7** (Meta Platforms, [facebook/zstd](https://github.com/facebook/zstd) rewizja
  `f8745da6ff1ad1e7bab384bd1f9d742439278e99`, archiwum SHA-256 `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`),
  licencja podwójna BSD-3-Clause / GPL-2.0-only — używamy na **BSD-3-Clause** (`third_party/zstd/LICENSE`).
  Tylko dekompresor (`lib/common` + `lib/decompress`, bez asemblera, legacy i kompresora; 31 plików
  z sumami), kompilowany przez `src/steam_zstd.c`.
- **Wariant `--gpu` (RADV)** — budowany lokalnie w Dockerze (`scripts/radv_build.py`, obraz
  `ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac`), statycznie linkowany tylko do wariantów `--gpu`/`--gpu-probe`;
  pochodzenie w `third_party/radv/PROVENANCE` i `UPSTREAM.json`:
  - Mesa 26.2.0 z winsys PS5 — [mihawk-99/PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa)
    `1ba9874f478657ccf6da72ce55f0260164cc0bd0`, MIT (Mesa, winsys PS5, `wsi_common_videoout.c`), zlib (wrap meson) — Zlib;
  - `libps5platform.a` — warstwa platformy z [mihawk-99/PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK)
    `611893fc25ef3e138f5bc2c90d829d8b58174cd2` (na wydaniu ps5-payload-sdk v0.42, SHA-256 `8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da`),
    GPL-3.0-or-later; zawiera dlmalloc 2.8.6 i regex z musl 1.2.5 (MIT);
  - `libclang_rt.builtins-x86_64.a` (LLVM compiler-rt 18.1.8 z pakietu Ubuntu
    `libclang-rt-18-dev_18.1.8-20ubuntu11_amd64.deb`, SHA-256 członu `61002d0f8fa316a09db9c97f47744cfa5866862e9dc3fdd554d7cf6fdc3c2566`), Apache-2.0 WITH LLVM-exception;
  - skrypt linkera `ps5-pie-unwind.ld` i przepis łączenia z [mihawk-99/PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)
    `f410e67a0241b3e8edcdbcd2a9b285dfc4a412ed` (GPL-3.0-or-later, przepis przeniesiony do `scripts/native_app.py`)
    oraz PS5_VulkanTemplate `91179df7` `link-title.sh` (MIT);
  - nagłówki Vulkan (Khronos Vulkan-Headers v1.4.354, SHA-256 `4ca3606e57728febf8aef097c9d7ba6c52385955bb4a6dc06fcf9fc3d76541de`), Apache-2.0 OR MIT.
  Archiwum ZIP wydania zawiera wariant GPU, który łączy libc++, libc++abi i libunwind z
  [ps5-payload-sdk v0.44](https://github.com/ps5-payload-dev/sdk/tree/v0.44) na licencji Apache-2.0 WITH LLVM-exception.
  `radv_build.py` archiwizuje przypięte źródła.
- **Shadery i rasteryzer SDF** (`src/shaders/*.glsl`, `src/draw_cpu.c`, `src/draw_list.c`) — przeniesione
  z PS5_VKHomebrewUI rewizja `2188642afbcc8d84d36149124f3d9e39dc1b1a05` (`draw_list.cpp`,
  `src/gfx/vk/shaders/batch.{vert,frag}`), GPL-3.0-or-later; funkcje odległości wg Inigo Quileza (MIT).
  Żadne pliki nie są vendorowane. Narzędzie budowy shaderów: glslang 14.0.0 (SHA-256 `80bbb916a23e94ea9cbfb1acb5d1a44a7e0c9613bcf5b5947c03f2273bdc92b0`,
  BSD-3-Clause/BSD-2-Clause/MIT/Apache-2.0/GPL-3.0-or-later WITH Bison-exception) — nic nie jest linkowane.
- **SteamStub** (`src/steamstub.c`): 1.0 i 3.x (także start z TLS) — implementacja własna według publicznych
  faktów o formacie, bez kodu Steamless.
  **2.1 i 2.0 (x86)** — przeniesienie do C logiki z Playden ([leolobato/playden-ps5](https://github.com/leolobato/playden-ps5),
  GPL-3.0, commit `41a52fcab0c5436c3777b189ad5d381a639b1b1c`, `src/runtime/steam_stub.cpp`: wykrywanie pól z funkcji
  startowej, łańcuchy XOR, XTEA SteamDRMP.dll, wzorce pól, AES/XOR kodu, punkt wejścia i zerowanie sumy;
  zob. `docs/STEAMSTUB.md` §2.2). Generatory testowe `wrap_v21`/`wrap_v20` w `tests/make_test_pe.py`
  wzorowane na `tests/steam_stub_fixture.h` Playden. Z tego samego pliku Playden (`Inspect3`/`Apply`) pochodzi też
  konwencja 3.x „rozmiar kodu = SizeOfRawData” (blok skradziony + pierwsze rozmiar − 16 B sekcji; `wrap_v3(whole_section=True)`). Playden odtwarza zachowanie Steamless (atom0s, CC BY-NC-ND 4.0);
  kodu Steamless nie czytano ani nie przejęto.
- **Steamworks i Steam Cloud** (`src/steamworks_layer.c`, `src/steam_cloud.c`): kod własny. Projekt algorytmu
  wzorowany na playden-ps5 `runtime/steamworks`, `cloud_sync`, `cloud_mapping` (GPL-3.0, bez kopiowania kodu);
  lista interfejsów Steamworks jako fakty z gbe_fork `tools/generate_interfaces` (LGPL-3.0); numery pól
  protobuf z [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs).
- **Format kafelków psfwd** — [heydemoura/ps5-forwarder-format](https://github.com/heydemoura/ps5-forwarder-format)
  `22e8762ad7dbd01e18bd8c0e95f86461fdf8aaf4`, GPL-3.0-or-later (`third_party/ps5-forwarder-format/`):
  aplikacja zawiera ponownie zbudowane `eboot.bin` kafelka i `launcher.elf` z `src-upstream/` z łatkami 0001–0006
  oraz opisany wyżej moduł zgodności `sce_module/libc.prx`. Sumy źródeł i łatek są w
  `third_party/ps5-forwarder-format/UPSTREAM.json`. Biblioteka referencyjna służy testom na komputerze.
- **Pomocnik Lapy dla PS5** — `lapy.elf` w archiwum aplikacji to opisany niżej pomocnik na licencji MIT.
  Rewizja upstreamu i suma pomocnika dla naszego tytułu są w `third_party/prospero-win/UPSTREAM.json` pod `build.lapy`.
- **Biblioteki pomocnicze Windows** — launcher zawiera własne biblioteki DLL dla Steam2 i CEF na licencji GPL-3.0-or-later.
  Źródła i informacje o budowaniu są w [pe_helpers/README.md](pe_helpers/README.md).

### Runtime 0.2.0-ps5pcgl.47

Zobacz [opis wydania](docs/RUNTIME_47.md) i [dołączone informacje o licencjach](docker/runtime/deathloop/NOTICE.txt).
Łatka 0181 adaptuje domyślne planowanie wątków Leonarda Lobato z Playden (prospero-win b4f240364, LGPL-2.1-or-later).
0182 dodaje Wine 1321 na tej samej licencji. 0183 i Wine 1322 adaptują PC5 0270 / Wine 1129
(bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b`, GPL-3.0).
DXVK 2.6.2-prospero3-ps5pcgl.3 zawiera łatkę 0008 na licencji Zlib dla obu architektur.

Rdzeń DEATHLOOP (VKD3D-Proton 0003–0008, LGPL-2.1-or-later) korzysta z obserwacji z Playden PS5_Mesa.
Prywatny sterownik (GPL-3.0-or-later) zawiera łatki Mesa 0022–0026 (MIT) i mapy zajętości z Playden opisane w 0023.
Zamiennik `mspace.o` korzysta z dlmalloc 2.8.6 Douga Lei (MIT-0) z łatką heap 0001 i kodu pośredniczącego Mihawka
(GPL-3.0-or-later) z PS5_PayloadSDK `611893fc25ef3e138f5bc2c90d829d8b58174cd2`.

### Runtime gier 0.2.0-ps5steam.36 (w obrębie tytułu)

[Plik przypięć runtime'u](third_party/prospero-win/UPSTREAM.json) wskazuje źródła i sumy łatek. Archiwum źródeł
jest powiązane z wydaniem wskazanym powyżej, a procedury opisuje [instrukcja budowania runtime'u](docs/RUNTIME_BUILD.md).
`ps5pcgl-runtime.json` (do runtime'u `0.2.0-ps5steam.36` `ps5steam-runtime.json`) podaje listę plików i ich sumy. Noty licencyjne są w `LICENSES/`,
`win/wine/share/wine/licenses/` i w katalogu gbe_fork.

| Komponent | Wersja lub rewizja | Licencja i źródło |
| --- | --- | --- |
| Host Wine (`pw.bin`), pomocnik (`pw_child.elf`) i integracja z PS5 | prospero-win v0.2.0, `644e32e400c555e340d507383398c5d21b39b0b0`, z serią łatek 0.2.0-ps5steam.36 do 0106 | LGPL-2.1-or-later dla [prospero-win](https://github.com/mpereiraesaa/prospero-win). Zlinkowany host jest rozprowadzany na GPL-3.0 z [native app boilerplate](https://github.com/mpereiraesaa/ps5-native-app-boilerplate) `9c0b994a048521af6fb84c73ded364504fe250e9` i [PS5 payload SDK v0.42](https://github.com/ps5-payload-dev/sdk/tree/v0.42), oba na GPL-3.0-or-later. Budowa PRX korzysta z boilerplate `30597512539e7edfde079cbcaf4a626bc0a948c5`. |
| Moduły, czcionki, dane językowe i szablon prefiksu Wine | Wine 11.17, `490f6d5dcbb2a5047345b8af88d114bbcaad69a8`, z łatkami upstreamu i forka | LGPL-2.1-or-later. [Źródło Wine](https://gitlab.winehq.org/wine/wine) i seria łatek prospero-win przypinają wbudowany kod i dane. Zobacz poniższe informacje o notach Wine. |
| RADV (`libvulkan.prx`) | [PS5_Mesa](https://github.com/mpereiraesaa/PS5_Mesa) `01d70579b8d410d6a482e36c6f184798ae4c83ad`, z łatkami do rewizji `4c20a72f082a48d82351f227ae9f3a0c2a094ca1` | Mesa jest głównie na MIT. Wynikowy moduł jest na GPL-3.0 i wykorzystuje [PS5_Vulkan](https://github.com/mpereiraesaa/PS5_Vulkan) `8aee3afb37bcfad06f0c7d263b901040f08ebbd0` oraz [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK) `95c08f27386fc698f6bbe21dde3030140a41d10b` (GPL-3.0-or-later). |
| Mesa WGL/Zink | Mesa 26.2.0, [PS5_Mesa](https://github.com/leolobato/PS5_Mesa) `4778ff0a643eb7eb45d43c412d4d3d776444060c`, z łatką do rewizji `e80806494bab0843f9a3aa11a4a921bd23c8b489` | Głównie MIT. Noty Mesy są w `LICENSES/mesa/`. [Pakiet narzędziowy llvm-mingw 20260922 UCRT](https://github.com/mstorsjo/llvm-mingw/releases/tag/20260922) dostarcza kod bibliotek LLVM (Apache-2.0 WITH LLVM-exception) i MinGW-w64 (warunki poszczególnych składników są w `LICENSES/llvm-mingw/`). |
| DXVK | 2.6.2-prospero3-ps5steam.2 i opcjonalnie 3.1.1-ps5steam.1 | Zlib. [Fork dla PS5](https://github.com/mpereiraesaa/dxvk) `4228f2e06b410df7ea3f552f07c2fd7c9d368df6` z siedmioma łatkami. [DXVK 3.1.1](https://github.com/doitsujin/dxvk) `b1a1c99ab52b687cf950d62c88bc2fa316b41663` z dziewiętnastoma łatkami. Zobacz `components.dxvk` i `components.dxvk3` w pliku przypięć. |
| VKD3D-Proton | 3.0.1-ps5steam.2 | LGPL-2.1-or-later, dxil-spirv i dxbc-spirv na MIT. [Źródło](https://github.com/HansKristian-Work/vkd3d-proton) `3b10bd7a7ec6a7347e616cf8bea59333afec2255` i dwie łatki w `components.vkd3d_proton`. |
| Pliki dla CONTROL Resonant i Alan Wake 2 (`remedy/d3d12core.dll`, `libvulkan-remedy.prx`) | VKD3D-Proton i RADV jak wyżej, każdy z jedną dodatkową łatką | Licencje jak dla VKD3D-Proton i RADV. Łatka RADV to zmiana Leonardo Lobato z [PS5_Mesa](https://github.com/leolobato/PS5_Mesa/commit/e9b8b93203c171494853d0f98063f09f04ac5e50) (Playden), dostosowana. Zobacz `components.remedy`. |
| OpenAL Soft | 1.25.2 dla x86 i x64 | LGPL-2.1-or-later, z warunkami PFFFT typu BSD w `LICENSE-pffft`. [Źródła i pliki binarne](https://github.com/kcat/openal-soft/releases/tag/1.25.2). |
| FFmpeg, Wine Mono, czcionki Liberation, gbe_fork | 8.1.3, 11.3.0, 2.1.5, release-2026_09_27 | FFmpeg LGPL-2.1-or-later, Wine Mono na różnych licencjach, Liberation OFL-1.1, gbe_fork LGPL-3.0-only. Odnośniki do źródeł, teksty licencji i rewizje upstreamu podano poniżej. |
| FreeType i obsługa modułów natywnych PS5 | FreeType 2.13.3 i SDK v0.42 | [FreeType](https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz) na licencji FreeType. Moduł zawiera kopię zlib z FreeType (Zlib). Moduły PS5 używają bibliotek LLVM z przypiętego SDK (Apache-2.0 WITH LLVM-exception). |
| TLS runtime'u i certyfikaty główne | GnuTLS 3.8.13, Nettle 3.10.2, zestaw certyfikatów CA Mozilli z 2026-09-25 | [GnuTLS](https://www.gnupg.org/ftp/gcrypt/gnutls/v3.8/gnutls-3.8.13.tar.xz) jest na LGPL-2.1-or-later. Dołączony libtasn1 jest na LGPL-2.1-or-later, libunistring na LGPL-2.1-or-later z tabelami Unicode na LGPL-3.0-or-later lub GPL-2.0-or-later, a inih na BSD-3-Clause. [Nettle](https://ftp.gnu.org/gnu/nettle/nettle-3.10.2.tar.gz) wraz z hogweed i mini-gmp jest używany na LGPL-3.0-or-later. [Zestaw certyfikatów CA](https://curl.se/ca/cacert-2026-09-25.pem) jest na MPL-2.0. |

Warunki użycia kodu i danych włączonych do Wine są w `LICENSES/wine/NOTICES.md` i `LICENSES/wine/libs/`.
Obejmują między innymi Capstone, FluidSynth, ICU, JPEG, JPEG XR, lcms2, OpenLDAP, mpg123, musl, libpng, SymCrypt,
libtiff, wewnętrzny vkd3d Wine, libxml2, libxslt, zlib i biblioteki LLVM. Źródła tych kopii wskazuje przypięta
rewizja Wine wraz z łatkami. FAudio jest na licencji Zlib. Przebudowane moduły XAudio2 używają FAudio 26.10
z rewizji Wine `c23103d8083872c75cd4f9a5d6`. Przejęte moduły mogą zawierać import 26.09 z Wine.

### Pochodzenie wcześniejszych wersji runtime'u (osobny tytuł `PPSA99995`)

Budowany przez `scripts/runtime_build.py` w Dockerze (obrazy `ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac`);
pinezki w `third_party/prospero-win/UPSTREAM.json`:

- [ps5-payload-sdk `dfcd88c5`](https://github.com/ps5-payload-dev/sdk/tree/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0) (GPL-3.0-or-later): kod startowy programów, które uruchamia elfldr lub pldmgr
  (`lapy.elf`, `pw_child.elf`, payloady aplikacji), od 1.5.0. Budowane ze źródeł, `toolchain.lock.json` → `payload_sdk`.
- **prospero-win v0.2.0** — [mpereiraesaa/prospero-win](https://github.com/mpereiraesaa/prospero-win)
  `644e32e400c555e340d507383398c5d21b39b0b0`, LGPL-2.1-or-later; wydanie `prospero-win-v0.2.0.zip`
  (SHA-256 `7585efc624c2f8077c0d579a045ef808129a7b0bc525a9dd9c5c6db0c51626ca`). **Nasz fork** `0.2.0-ps5steam.1` (eboot SHA-256 `49ae1f91e704f356cf42566590af98b5c95286cfd573171a773251efee248431`)
  z łatkami w `third_party/prospero-win/patches/`:
  `0001` powrót do tytułu wywołującego / `exit` (PS5Steam, LGPL-2.1-or-later),
  `0002` biblioteka 128 gier (PS5Steam, ta sama zmiana co PC5 0001),
  `0003` kierunki gałek jako klawisze (z bornaradusin/PC5 v1.3.0 `1109437a6d9df903f95bd497273189cb58f5e9d0`, LGPL-2.1-or-later).
  Od `0.2.0-ps5steam.3` także `0004`/`0005` (DualSense), od `0.2.0-ps5steam.4` `0006`–`0014` (eboot SHA-256
  `9ad8a6b629cd110173b3cf9bf6cfa795751588ee8096ac3e622aa1d539deef71`; sekcja „Runtime `0.2.0-ps5steam.4`” niżej).
  Fundament budowy tytułu: ps5-native-app-boilerplate `9c0b994a048521af6fb84c73ded364504fe250e9` (GPL-3.0-or-later),
  ps5-payload-sdk v0.42 (SHA-256 `8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da`), zlib 1.3.2 (SHA-256 `bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16`, Zlib).
- **Szablon prefiksu Wine** — Wine `490f6d5dcbb2a5047345b8af88d114bbcaad69a8` + seria łatek prospero-win
  (SHA-256 serii `451b11db16ce1ef6193caf2e4f6838406938c01305ed25702f27fb338828ae1e`), LGPL-2.1-or-later; host-only łatka `docker/runtime/host-wine-no-fs32.patch`
  nie jest dystrybuowana. Wynik `wineboot` nie jest bitowo powtarzalny (znaczniki czasu rejestru); referencyjny zip
  SHA-256 `3a0e7209c7fdf789cf592c052b69038f01c434a435fabfa0424c1f1e90a34468` (1856 plików).
- **DXVK 2.6.2-prospero2** — [mpereiraesaa/dxvk](https://github.com/mpereiraesaa/dxvk), Zlib
  (archiwum SHA-256 `c00c1cd7df7ce70e89130b61c1fcd2d3a18ac473f274a219da4478147e4f3c90`).
- **Lapy** — [mpereiraesaa/PS5-Lapy-JB-Daemon](https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon)
  v0.3.2-experimental `b48b7d7236eca25c7b9dfd6c040c763ae05dde80`, MIT; wydany `lapy.elf` SHA-256 `43fab6d8045b525403f025a7b15e313aeaeac174bba6bff19a32b0000293c647`,
  pomocnik dla `PPSA99587` SHA-256 `7d52677d4b3b50e5363109e454dcd50829bf3252848a7041d107dc7422985752`. Protokół przyznania `/data` zaimplementowano od nowa
  w `src/lapy_client.c`.
- **gbe_fork** `release-2026_09_27` — [Detanup01/gbe_fork](https://github.com/Detanup01/gbe_fork)
  `7103add7ca6ef3ef8353279219880068f2494fc8`, LGPL-3.0-only (`third_party/gbe_fork/LICENSE`); archiwum
  `emu-win-release-vs22.7z` SHA-256 `300186c34f49a9ea75b33ce2af299267cc1dad0225cf45e81a229578d4e11c85c85`. Do pakietu runtime trafiają wyłącznie
  niezmienione `release/regular/x86/steam_api.dll` (`cae4372bceda997d6c73cebc1c14eb27d39b74a7999d8f28384bdfd8d746a79c`) i `x64/steam_api64.dll` (`70d9826a402d3a78b0c07e9f7ea7c6832468a1113013f31ea570fccaa5445ea9`), podmieniane
  w katalogu gry tylko po potwierdzonej licencji; od 2026-10-26 także niezmienione `release/steamclient_experimental/`
  `steamclient.dll` (`64ce34be…4345`), `steamclient64.dll` (`319051c7…90d3`), `GameOverlayRenderer.dll` (`1d5774dc…65ab`),
  `GameOverlayRenderer64.dll` (`2348ed93…8a75`) — kopiowane do gry w trybie steamclient (gry sprawdzające podpis
  `steam_api.dll`) — oraz `steamclient_loader_x86.exe`/`_x64.exe` (tylko w pakiecie, nieużywane); pełne sumy w
  `third_party/gbe_fork/UPSTREAM.json`. `steamclient_extra*` nigdy nie są dystrybuowane.

### Tylko testy hosta

- **prospero-win-parsers** (`third_party/prospero-win-parsers/`, prospero-win v0.2.0 `644e32e400c555e340d507383398c5d21b39b0b0`, LGPL-2.1-or-later):
  parsery profilu, presetów wejścia, `profiles.lst` i argv runtime — wyłącznie test kontraktu, poza `src/`.
- **Fixture SteamKit** ([SteamRE/SteamKit](https://github.com/SteamRE/SteamKit) `2049844fdf746420c9f31a9575d4b75c40a5d575`,
  `SteamKit2/Tests/Files`, LGPL-2.1): manifest depotu 440 i fragmenty CDN jako wektory protokołu
  (`tests/fixtures/steam_manifest/PROVENANCE.md`, `tests/fixtures/steam_chunk/PROVENANCE.json` z sumami);
  dane testowe, nie kod.

### Wcześniejszy runtime `0.2.0-ps5steam.4`

Budowany przez `scripts/runtime_build.py` (`title`, `wine-ps5`, `components`, `template-overlay`, `package`);
pinezki w `third_party/prospero-win/UPSTREAM.json` (`fork`, `wine_ps5`, `components`), opis: `docs/RUNTIME_04.md`.

- **Łatki forka prospero-win 0006–0014** (`third_party/prospero-win/patches/`, LGPL-2.1-or-later, autorstwo zachowane
  w nagłówkach): `0006`/`0007` — bornaradusin/PC5 v1.8.7 `cca889738e922229d73cd314888c9ce88faef801`
  `patches/prospero-win/0009` (SHA-256 u PC5 `8fc0cdbfa8a44e432fda2691af7b8852a1a132d3d43c7f85a502d3c6ab8be2c5`)
  i `0011` (`86dbed4611582e11effb985a19a5f5df41f0ebdfdff4cd721ea40d7281678039`), autor bornaradusin; `0008` — PC5 `0037`
  (`b3a975bf2cdc5a1e3cc6478ba6d07949bb54b5018c9c0196cfd17d145590cd13`), autor SuperLeiyan; łatki Wine 0490/0491 w nich
  bajt w bajt jak u PC5. `0010` — upstream prospero-win #695 `14f106e043098c542e0b14707c8483c7fc1c4869` (Jonathan Litten).
  `0011`–`0013` — własne (nazwy kluczy jak w Playden `leolobato/playden-ps5` `9f5a7cbe`, GPL-3.0: tylko nazwy, bez kodu).
  `0014` — własna, wnosi bajt w bajt łatkę Wine `0919-dnsapi-report-unavailable-unix-backend.patch` z PC5 `0021`
  (SHA-256 pliku PC5 `02a524f9796de3e68fcfd9e753d970895ea95930e272558a560c08c500013fed`, łatki 0919
  `87cad6d86c1f3c98dccee27e226249dbc4ae4218a153f49e2baaa588e054124b`; jej nagłówek wskazuje MihawkOS 0965).
- **FFmpeg 8.1.3** — [github.com/FFmpeg/FFmpeg](https://github.com/FFmpeg/FFmpeg), tag `n8.1.3`, commit
  `1041abdc962f4cc4f394aa8de9dc5236c0c3b9e7` (przypina go `tools/build_ffmpeg_ps5.sh` z łatki forka 0006 = PC5 0009;
  `build-wine-ps5.sh` sprawdza zgodność z `UPSTREAM.json`). Archiwum wydania `ffmpeg-8.1.3.tar.xz`, SHA-256
  `7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3`, podpis `.asc` sprawdzony kluczem wydań
  `FCF986EA15E6E293A5644F10B4322F04D67658D8`; treść równa commitowi. **LGPL-2.1-or-later**: konfiguracja PC5 bez
  `--enable-gpl/--enable-nonfree/--enable-version3` (w `config.h` budowy `.4`: `CONFIG_GPL 0`, `CONFIG_NONFREE 0`,
  `CONFIG_VERSION3 0`, `FFMPEG_LICENSE "LGPL version 2.1 or later"`). Statycznie w `winedmo.prx` i `winegstreamer.prx`;
  licencje w pakiecie: `win/wine/share/wine/licenses/ffmpeg/` (`COPYING.LGPLv2.1`, `LICENSE.md`). Budowa: nasm 2.16.01
  (Ubuntu 24.04, obraz `ps5steam-runtime-wineps5:2`). H.264 i AAC są objęte patentami (MPEG LA / Via LA) — uwaga dla
  prywatnego, niekomercyjnego homebrew, nie blokada. Wcześniejsza próba FFmpeg 8.1.1 (`scripts/codecs_build.py`,
  `winedmo.prx` `830b7a0e…` dołożony ręcznie na konsoli 2026-10-27) zostaje zastąpiona.
- **VKD3D-Proton 3.0.1** — [HansKristian-Work/vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton)
  `3b10bd7a7ec6a7347e616cf8bea59333afec2255`, LGPL-2.1-or-later (dxil-spirv, dxbc-spirv: MIT); wydanie
  `vkd3d-proton-3.0.1.tar.zst` SHA-256 `3cf2315522af5e43605ef6d3c41dad91387040bf97199934f3f7ab76caaa2f0c`; przebudowane
  (`scripts/runtime04_pe.py vkd3d-build`, powtarzalnie) z łatką PC5 `patches/vkd3d-proton/0001` (FL 12_0 z tiled
  resources tier 1, bajt w bajt, SHA-256 `e7c50f485b42506098c371af7a3c283ceafeb7f5a0450d4cc935e85c3ee6772a`,
  `third_party/prospero-win/patches/vkd3d-proton/`). `d3d12.dll`/`d3d12core.dll` (sumy w `UPSTREAM.json`) w szablonie
  prefiksu; licencje w `win/wine/share/wine/licenses/vkd3d-proton/`, łatka w `ps5steam-source/vkd3d-proton/`.
- **Wine Mono 11.3.0** (wersja wymagana przez Wine 11.17: `WINE_MONO_VERSION`) — [dl.winehq.org](https://dl.winehq.org/wine/wine-mono/11.3.0/),
  archiwum `wine-mono-11.3.0-x86.tar.xz` SHA-256 `54a1b0111c3fe4b785eae688af94d27e64995707ad648b6fee8000381b80d298`;
  w pakiecie bez `lib/mono/*-api` (zestawy referencyjne kompilatora) i bez 156 dowiązań symbolicznych: 519 plików,
  127 202 289 B, suma drzewa w `UPSTREAM.json`. `wine-mono-11.3.0-x86.msi`
  SHA-256 `df2dfc1665c2511882e7cabd56eafd0c0a3d94e5a7e86f969277f6c189d418d3` — z niego `winemono-support.msi`:
  60 plików `drive_c/windows/Microsoft.NET` w szablonie i 53 klucze rejestru .NET (`docker/runtime/prefix-dotnet.reg`).
  Licencje mieszane według [COPYING](https://gitlab.winehq.org/mono/wine-mono/-/raw/wine-mono-11.3.0/COPYING)
  (SHA-256 `0265443ffc97c9450dbcf402c2430bf9fe87d7a6c92d5d7684fcecfe749bf75d`, w pakiecie
  `win/wine/share/wine/licenses/wine-mono/COPYING`): Mono — MIT X11 lub LGPL (ICSharpCode.SharpZipLib — GPL z wyjątkiem),
  Mono Basic — MIT/LGPL-2, FNA — MS-PL/MIT, FAudio/FNA3D/MojoShader/SDL — zlib, FNAMF, winforms, WPF, monoDX,
  System.Speech i reszta — MIT. Pliki bez zmian.
- **Rejestracje Media Foundation** `docker/runtime/prefix-media.reg` — z pakietu PC5 v1.8.7 `PPSA11018.zip`
  (SHA-256 `070339b4055c66f7abf9e4ec0ec4aaf803c9ffa736875448ff6f4f96fc42caa7`) `pc5/prefix-media.reg`
  (`a8657e20511761d5eec2908531ee9d36109c7989700092f7cb94a0e4f55f09af`) bez czterech sekcji urządzeń HID/WINEBUS;
  dane rejestracyjne Wine (LGPL-2.1-or-later).
- **Tylko narzędzie przygotowania** (`scripts/codecs_build.py`, nie w pakiecie `.4`): FFmpeg 8.1.1 — archiwum
  [ffmpeg-8.1.1.tar.xz](https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz) SHA-256
  `b6863adde98898f42602017462871b5f6333e65aec803fdd7a6308639c52edf3` (podpis sprawdzony tym samym kluczem), konfiguracja
  tylko LGPL; z niego `winedmo.prx` `830b7a0e…` z próby 2026-10-27, który `.4` zastępuje.
- **Tylko test hosta** (`scripts/codecs/host-test.sh`, obraz `scripts/codecs/Dockerfile.mfhost`): Ubuntu `ffmpeg`
  (pakiet 24.04, GPL, z libx264) tworzy wyłącznie pliki testowe `test.mp4`/`test.webm`; nie trafia do pakietu.
  `mftest.exe` i `hello.cs` to kod własny (GPL-3.0-or-later).
- **Heurystyka gier lokalnych** (`src/local_games.c`, `docs/LOCAL_GAMES.md`) — reguły wyboru programu `.exe` (folder `Games/`
  na nośniku, preferencja `-Shipping`, obniżenie małych programów startowych i narzędzi) **napisane od nowa** na podstawie
  opisu działania PC5 (`title/pc5_source.c`, bornaradusin/PC5, LGPL-2.1-or-later). Kod PC5 nie jest kopiowany ani
  przypinany (wpis informacyjny, bez sum).
- **Czcionki Liberation 2.1.5** (runtime `0.2.0-ps5steam.19`, szablon prefiksu, `docs/RUNTIME_19.md` §0.6) —
  [liberationfonts/liberation-fonts](https://github.com/liberationfonts/liberation-fonts), SIL Open Font License 1.1;
  12 plików `Liberation{Sans,Serif,Mono}-*.ttf` z pakietu Ubuntu `fonts-liberation_2.1.5-3_all.deb` (SHA-256
  `065c2ab1abc9108b17d401016dc594b79750904390f095845c93bb06e1153acc`), niezmienione, pod nazwami Windows (`arial*.ttf`,
  `times*.ttf`, `cour*.ttf`) w `drive_c/windows/Fonts` szablonu; licencja (`LICENSE` 2.1.5, SHA-256
  `93fed46019c38bbe566b479d22148e2e8a1e85ada614accb0211c37b2c61c19b`) w pakiecie runtime
  `win/wine/share/wine/licenses/liberation-fonts/LICENSE`; suma każdego pliku w `UPSTREAM.json` `components.liberation_fonts`.
  Wartości rejestru Visual C++ 2010–2013 (`docker/runtime/prefix-vcredist.reg`) za PC5 2.2.6 (`title/pc5_game.c`,
  LGPL-2.1-or-later; same wartości, bez kodu). Łatka Wine 1083 (fork 0057) rozszerza 1049/1050 z PC5 0985/0986.
- **Noto Sans CJK SC Regular 2.004** (runtime `0.2.0-ps5pcgl.39`, szablon prefiksu) —
  [notofonts/noto-cjk](https://github.com/notofonts/noto-cjk/tree/523d033d6cb47f4a80c58a35753646f5c3608a78),
  SIL Open Font License 1.1. Niezmieniony plik [NotoSansCJKsc-Regular.otf](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf) (SHA-256
  `2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b`) trafia do
  `drive_c/windows/Fonts/NotoSansCJKsc-Regular.otf`. Plik licencji [LICENSE](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/LICENSE) (SHA-256
  `6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2`) trafia do
  `drive_c/windows/NotoSansCJK-LICENSE.txt`. Oba pliki przypięto w `UPSTREAM.json` w sekcji `components.cjk_fonts`.

## Wersja 1.0.0: dźwięki, tło na Home, pakiet `.pkg` (2026-11-02)

- **Dźwięki interfejsu** (`src/ui_sound.c`) — syntezowane we własnym kodzie, bez próbek. Wywołanie `sceAudioOut*` (użytkownik
  systemowy, port główny, S16 stereo, 48 kHz) jak w backendzie dźwięku
  [SDL dla PS5](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/audio/ps5/SDL_ps5audio.c)
  (zlib, ta sama rewizja co backend wideo wyżej); kod nie jest kopiowany. Biblioteka `libSceAudioOut` — import systemowy z SDK
  ps5-payload-sdk v0.44.
- **Tło na Home** (`scripts/home_background.py`, `packaging/bc7_dds.c`) — grafika i koder BC7 własne (GPL-3.0-or-later).
  Format nagłówka `pic0.dds`/`pic1.dds` odczytany z pliku `sce_sys/pic0.dds` projektu
  [OpenNOW-PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5) (tylko pierwsze 300 bajtów, do porównania; plik nie jest
  dołączany). Wymagania formatu: [OpenNOW-PS5 docs/PLATFORM_NOTES.md](https://github.com/OpenCloudGaming/OpenNOW-PS5).
  Kopiowanie metadanych przez ShadowMountPlus (`src/sm_install.c`, `copy_sce_sys_to_appmeta`) — tylko do opisu.
- **Pakiet `.pkg`** — narzędzie `packaging/pkgtool` (własne, GPL-3.0-or-later) na bibliotece
  [LibProsperoPkg](https://github.com/drakmor/LibProsperoPkg) (SvenGDK/drakmor, **GPL-3.0-or-later**), rewizja
  `be79990357efa6c1a873ae7443dec6e640172914` (`packaging/pkgtool/UPSTREAM.json`). Biblioteka **nie jest dołączona** do
  repozytorium ani do aplikacji: `scripts/pkg_build.py` pobiera ją do `.toolchain/pkg-src/` tylko do zbudowania pakietu
  (zawiera dane do podpisywania pakietów PS5 i moduł `right.sprx`, które biblioteka umieszcza w pakiecie). Wymaga .NET SDK 10.
- **libmspack v1.11** ([kyz/libmspack](https://github.com/kyz/libmspack), `305907723a4e7ab2018e58040059ffb5e77db837`,
  **LGPL-2.1-or-later**, `third_party/libmspack/COPYING.LIB`) — dekompresor MS Cabinet (`cabd`, LZX, MSZIP, Quantum) do bibliotek
  PhysX z instalatora dołączonego do gry ([docs/PHYSX.md](docs/PHYSX.md)); pliki i sumy w `third_party/libmspack/UPSTREAM.json`,
  kompilowane bez zmian przez `src/mspack_*.c`. Pliki testowe libmspack w `tests/fixtures/libmspack/` (tylko testy). Biblioteki
  NVIDIA PhysX nie są dołączane do projektu: aplikacja wyjmuje je z instalatora, który jest w folderze gry użytkownika.

## Dane poprawek gier od społeczności

- **umu-protonfixes** ([Open-Wine-Components/umu-protonfixes](https://github.com/Open-Wine-Components/umu-protonfixes),
  `9466f1e`, **BSD-2-Clause**, Copyright (c) 2018, Chris Simons) — tylko **dane** poprawek per gra (nazwy i wartości zmiennych
  `[debug] env`, kolejność ładowania DLL, argumenty, wartości rejestru) w `assets/game_fixes.tsv` → `src/game_fixes_data.h`.
  `scripts/game_fixes_gen.py extract` czyta pliki poprawek modułem `ast` Pythona (nic z nich nie jest uruchamiane); żaden kod
  Pythona nie trafia do projektu. Tekst licencji jest też w nagłówku `src/game_fixes_data.h`; warunek 2 licencji (powielenie
  noty przy dystrybucji binarnej) spełnia ten dokument:

    Copyright (c) 2018, Chris Simons
    All rights reserved.

    Redistribution and use in source and binary forms, with or without
    modification, are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this
       list of conditions and the following disclaimer.

    2. Redistributions in binary form must reproduce the above copyright notice,
       this list of conditions and the following disclaimer in the documentation
       and/or other materials provided with the distribution.

    THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS "AS IS"
    AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
    IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
    DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
    FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
    DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
    SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
    CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
    OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
    OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

- **MihawkOS** `docs/PROTON_GAME_KNOWLEDGE.md` (mihawk-99/PS5_MihawkOS `ee6f530`, GPL-3.0-or-later) — wiedza, które przełączniki
  Protona/Wine działają na PS5, i zasada „dane, nie kod”; listy odrzuceń w `scripts/game_fixes_gen.py` są napisane od nowa.

## Steam Online 1.5.0

[Źródła pomocników i testy rdzenia](steam_online/host) to adaptacja `tools/steam-host` oraz `tests/steam_host_core_test.cpp` z projektu [Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) autorstwa Leonardo Lobato, GPL-3.0-or-later. Zmiany obejmują dwujęzyczne komunikaty, kontrolę czasu przekazania i potwierdzanie gotowości. Usunięto trwały dziennik pomocnika i testowe pomijanie logowania.

Kanał powiadomień i Wine 1307 pochodzą z [prospero-win](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24) projektu Playden, w tym z łatek Wine 1034 i 1059, [LGPL-2.1-or-later](steam_online/runtime/COPYING.LGPL). Zobacz łatki forka 0164 i 0165. Do plików wykonywalnych dołącz odpowiadające im źródła i noty licencyjne. Pakiet aplikacji nie zawiera klienta Valve.
