# Runtime `0.2.0-ps5steam.21` — poprawki projektów pokrewnych (PEERS 2026-11-16, A1 + A2)

[English version](en/RUNTIME_21.md)

Stan: 2026-11-16 (**tylko host**, konsola wyłączona; aplikacja 1.1.8). Wcześniej: `0.2.0-ps5steam.20`
([RUNTIME_20.md](RUNTIME_20.md)); próby na konsoli: RUNTIME_21_VERIFICATION.md. Źródło pozycji:
research/PEERS_2026-11-16.md (A1 poz. 1–19 — runtime, A2 poz. 20–24 — aplikacja); przebieg nocy:
NIGHT_PLAN_2026-11-16.md.

Zasada nocy: łatka, która nie nakładała się na naszą bazę, została **dopasowana**, a nie pominięta. Każda przeniesiona łatka
zachowuje autora źródła i linię „Ported … from …” (LGPL-2.1+ dla Wine/tytułu i VKD3D-Proton, MIT dla Mesa, Zlib dla DXVK).
Kod aplikacji Playdena (GPL-3.0-only) nie był kopiowany — reguły aplikacji napisano od nowa.

## Zestawienie

| Łatka | Poz. | Źródło | Co |
| --- | --- | --- | --- |
| fork **0060** | 17 | upstream prospero-win `2ccffbbd` (#698, mpereiraesaa), przeniesione ręcznie | tytuł opróżnia oczekujące flipy VideoOut (`pw_videoout_quiesce` w `libvulkan.prx`, co 4 ms, 5 cichych odczytów, limit 500 ms) przed `LoadExec`/powrotem do aplikacji/wyjściem do Home |
| fork **0061** — Wine **1085–1087** | 1 | Playden runtime 1016–1018 (leolobato/prospero-win `244a115`) | gniazda FreeBSD: komunikaty sterujące `IP_RECVTOS`/`IP_RECVTTL` (1085), `SO_SNDBUF=0` (1086); `GetAdaptersAddresses` nie zawodzi, gdy `DnsQueryConfig` zwraca błąd (1087 — naprawia skutek naszego 0014/Wine 0919) |
| fork 0061 — Wine **1088** | 14 | PC5 Wine 1002 (0130) | bufor gniazda, którego jądro odmawia (`ENOBUFS`/`EINVAL`), połowiony aż do akceptacji (min. 4096 B, ≤ 32 próby) |
| fork **0062** — Wine **1089–1090** | 7 | Playden 0975 (= PC5 1009), Playden 1020 | pamięć V8/Chromium: czyszczenie zwolnionej strony obok chronionej przez stronę hosta i `STATUS_COMMITMENT_LIMIT` zamiast `ACCESS_DENIED` — **tylko z `PW_CHROMIUM_MEMORY=1`** (możliwość `chromium_memory`) |
| fork 0062 — Wine **1091–1092** | 8 | Playden 1000 (część), 1007 | 32-bit z 4 GiB (flaga obrazu albo `PW_LARGE_ADDRESS_AWARE=1` z Wine 1012) faktycznie rezerwuje 2 GiB–`0xfff00000`; „wolne” poniżej 4 GiB tylko w zarezerwowanym |
| fork 0062 — Wine **1093–1094** | 18 | MihawkOS 2430, 2461 (dopasowane) | stała rezerwacja z commitem ponad limit hosta (~1 TiB) umieszczana gdzie indziej; region pamięci urządzenia RADV `0x4000000000` + 256 GiB wyłączony z wolnych zakresów Wine, utracone 256 GiB dorezerwowane od `0x9000000000` |
| fork **0063**, **0064** | 6 | PC5 0120, 0132 (bez zmian, autor bornaradusin) | `fstatvfs` z `_fstatfs` libkernel; `pw_cwd_follow` podąża za dowiązaniem z ukośnikiem (`dosdevices/z:/`) |
| fork **0065** — Wine **1095–1096** | 6 | Playden 0979 + nasze | Z:\ (korzeń tytułu) raportuje `/data`; wolne miejsce wolumenu `/data` pomniejszone o rezerwę konsoli **60 GiB** (`PW_DATA_RESERVE_MB`) |
| fork **0066** — Wine **1097–1100** | 15 | PC5 0957, 0967, 0968, 0969 (po MihawkOS 2427/2457) | każdy plik należy do gracza (uid→SID), `ProcessCommandLineInformation`, `GetModuleHandle` zestawu API bez `NULL+1`, numer procesora z RDTSCP i czas wątku z `CLOCK_THREAD_CPUTIME_ID` |
| fork **0067** — Wine **1101–1102** | 9 | Playden 0967, 0969 (= PC5 1012) | `SendMessage` do okna pulpitu z innego wątku nie czeka (The Evil Within); `msvcp90/80 ctype<char>::narrow` jako skok przez vtable |
| fork 0067 — Wine **1103–1104** | 16 | PC5 0951 + 0964, 0952 | konsola bez okna (`SetConsoleTitle`, pusty bufor ekranu 80×25, `Get/SetConsoleCursorInfo`); vkd3d-shader: `saturate` jako min/max przed vs_3_0 |
| fork **0068** — Wine **1105–1106** | 10 | Playden 1001 (= PC5 1011), PC5 1015 | d3dx9 `ID3DXEffectCompiler`: `GetFunctionByName`, `CompileShader`, `CompileEffect`; **d3dx9_24…43 po raz pierwszy z naszej budowy** |
| fork **0069** — Wine **1107** | 11 | PC5 1005 (0136) + przypięcie w loaderze | `libgnutls` zostaje załadowany: przypięcie w `pw_wine_dl` (`ntdll.prx`) — działa z crypt32/secur32 wydania; sama 1107 czeka na przebudowę crypt32/secur32 z GnuTLS (§3) |
| fork 0069 — Wine **1108–1109** | 19 | MihawkOS 2083, 2101 | wątek czyta własne Dr0–Dr7; dbghelp/`MiniDumpWriteDump` dla żywego procesu (dbghelp w `ship`) |
| fork **0070** — Wine **1112–1116** | 12 | PC5 1006, 1004, 1007, 1008, 1013 | filmy: colorcnv/msvproc jednym wątkiem, kolejność strumieni MP4 i id od 1, `AddBuffer(NULL)`, liczba kl./s ASF/WMV (winedmo bez zmian względem PC5, winegstreamer przez `pw_media_frame_rate`) |
| fork 0070 — Wine **1117–1119** | 13 | MihawkOS 2008, 2009, 2022 (GloriousEggroll) | `StopWhenReady` kończy po 100 ms, późne zdarzenia MF po `Shutdown`, sample grabber woła aplikację poza blokadą |
| fork **0071** — Wine **1120–1121** | 5 | MihawkOS 2408, 2409 (bez nagłówka GPL-3.0) | adapter nazywa się „AMD Radeon PlayStation 5 GPU”; AGS podaje RDNA2, 36 CU, 2230 MHz, 448 GB/s, 10,28 TFLOPS |
| fork **0072** | 21 | po PC5 0001 (nasze) | `[debug] env` przyjmuje `LC_ALL` z nazwą lokalizacji (możliwość `game_locale`) |
| RADV **0011** | 4 | leolobato/PS5_Mesa `15f78ec3` (Leonardo Lobato) | shadery pikseli w **wave32** dla wszystkich gier; `RADV_PS5_PS_WAVE64=1` przywraca wave64 |
| RADV **0012** | 5 | PC5 `patches/radv/0011` (bornaradusin) | PCI ID GPU **1002:73DF** (było 1002:0000) |
| DXVK **0007** | 2 | leolobato/dxvk `7337645d` (PR doitsujin/dxvk#6028) + dopasowanie | płot D3D11 współdzielony bez eksportu → `E_INVALIDARG` zamiast skoku pod adres 0; to samo przy `OpenSharedFence` i sterowniku bez `VK_KHR_external_semaphore_win32` |
| VKD3D-Proton **0002** | 3 | PC5 vkd3d-proton 0002 + MihawkOS vkd3d 0003 + nasze | zasoby i płoty współdzielone bez `VK_KHR_external_memory_win32`: zwykła alokacja, `CreateSharedHandle`/`OpenSharedHandle` → `E_NOTIMPL`; `kmt_local = 0` (niezerowana pamięć w 3.0.1) |
| aplikacja 1.1.8 | 20–24 | pomysły PC5, Playdena, MihawkOS, prospero-win-profiles (napisane od nowa) | NW.js, fakty systemowe (procesor, `LC_ALL`, `SteamGameId`), reguły silników, Source SDK Base / `realm` / język `installscript.vdf`, przepisy gier — §0.4 |

Pozycje **już obecne** (bez łatki, z dowodem): **13d** (MihawkOS 2087, 32-bit `demuxer_destroy`) — linia jest w samym Wine 11.17
(`git blame` → `490f6d5`, upstream); **19a** (MihawkOS 2100, bcrypt bez IV) — nasz bcrypt to PE na SymCrypt (`dlls/bcrypt/Makefile.in`
buduje tylko `bcrypt_main.c`, `alloc_key` zeruje wektor, wydanie nie ma `bcrypt.prx`, GnuTLS wydania 3.8.13 nie ma błędu 3.8.9).
Zarezerwowane, nieużyte: Wine 1110–1111.

**Liczby:** seria Wine **229** łatek (194 z `.20` + 35), SHA-256 `e44cdcfbdd92cc1e35e494eabaf8355192e444665ced6a4903048a239180c88d`;
łatki forka 0001–0072; RADV `PS5_Mesa 01d70579` + 0001–0012 = `a13d2e2370ac`, archiwum `d795bad8…`; DXVK
`2.6.2-prospero3-ps5steam.2` (0001–0007), VKD3D-Proton `3.0.1-ps5steam.2` (0001–0002). Manifest: 26 możliwości (`.20` +
`chromium_memory`, `game_locale`).

## 0. Kontrakt aplikacja ↔ runtime

Jak w `.19`/`.20`: starszy runtime **odrzuca** nieznaną nazwę `[debug] env` spoza rodzin, więc aplikacja pisze nowe wiersze
**tylko przy możliwości z manifestu**. Limity bez zmian po obu stronach: 5 wierszy env, nazwa ≤ 47 znaków (48 B), wartość ≤ 95
(96 B), rodziny `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_` (+ `LC_ALL` od 0072).

### 0.1 Możliwości

| Bit | Nazwa | Łatka | Co aplikacja robi |
| --- | --- | --- | --- |
| 27 | `chromium_memory` | fork 0062 (Wine 1089/1090) | gra NW.js (reguła 2e) dostaje `[debug] env PW_CHROMIUM_MEMORY=1`, gdy jest wolny wiersz i profil nie nazywa tej zmiennej |
| 28 | `game_locale` | fork 0072 | każda gra dostaje `LC_ALL=<ll_CC>.UTF-8` (ostatni wiersz, gdy wolny) — §0.3 |

Bez tych możliwości (runtime `.20` i starsze) aplikacja 1.1.8 nie pisze ani `PW_CHROMIUM_MEMORY`, ani `LC_ALL` (własny `LC_ALL`
profilu jest pomijany, generator odmawia `RUNTIME_E_ENV`), więc profil przechodzi przez starszy parser.

### 0.2 Przełączniki środowiska

| Zmienna | Domyślnie | Czyta | Kto ustawia | Uwagi |
| --- | --- | --- | --- | --- |
| `PW_CHROMIUM_MEMORY` | wył. | Wine 1089/1090 (`ntdll.prx`, `virtual.c`) | aplikacja — tylko NW.js + `chromium_memory`; gracz przez `[debug] env` | dokładnie `1`; odczyt raz; poza tym kod jak w `.20` bajt w bajt |
| `PW_DATA_RESERVE_MB` | 61440 (60 GiB) | Wine 1096 (`file.c`) i fork 0065 (`fstatvfs`) | nikt (furtka do prób: `[debug] env PW_DATA_RESERVE_MB=0`) | MiB dziesiętnie; `0` = bez rezerwy; pusta/niecyfrowa/ponad 16 TiB → domyślne 60 GiB (literówka nigdy nie oddaje grze miejsca konsoli); dotyczy tylko wolumenu `/data` |
| `RADV_PS5_PS_WAVE64` | wył. (wave32) | RADV 0011 (`libvulkan.prx`) | gracz przez `[debug] env RADV_PS5_PS_WAVE64=1` (rodzina `RADV_`) | `1/y/yes/t/true`; przy jednoczesnym `RADV_PERFTEST=pswave32` wygrywa wave32; dotyczy tylko shaderów pikseli |
| `PW_PS5_GPU_REGION` | wł. | Wine 1094 | gracz: `PW_PS5_GPU_REGION=0` przywraca układ `.20` | furtka, gdy gra 64-bit nie startuje z nowym układem pamięci |
| `WINE_PS5_HIGH_RESERVE_ELSEWHERE` | auto | Wine 1093 | **nie przez profil** — rodzina `WINE_` nie jest w `[debug] env` | `0` wyłącza, `1` wymusza przeniesienie; tylko do prób deweloperskich (nazwa z MihawkOS) |
| `PW_LARGE_ADDRESS_AWARE` | wył. | Wine 1012 (`.15`) + **1091** | gracz/profil (bez zmian) | od `.21` faktycznie rezerwuje 2–4 GiB dla programu 32-bit |
| `LC_ALL` | — | Wine `ntdll/unix/env.c` (`unix_to_win_locale`) | aplikacja przy `game_locale` | §0.3 |
| `DXVK_CONFIG_FILE` | — | DXVK | aplikacja 1.1.8 (przepisy, poz. 24) | `C:/.ps5pcgl-dxvk.conf`; rodzina `DXVK_` działa też na `.20` — bez możliwości |

`SteamGameId`/`SteamAppId` (poz. 21) **nie** idą przez env (tytuł odrzuca te nazwy): aplikacja wpisuje je do `user.reg`
`[Environment]` (HKCU) gier Steam, a Wine dokłada HKCU\Environment do środowiska procesu (`add_registry_environment`) — hak
`amd_ags` z Wine 0042 (3321460) wreszcie działa. Bez zmian w runtime.

### 0.3 `LC_ALL` (możliwość `game_locale`, fork 0072)

- Tytuł (`debug_env_field` w `src/pw_game_profile.c` forka) przyjmuje jedną nazwę spoza rodzin: `LC_ALL` z wartością
  `[a-z]{2,3}(_[A-Z]{2})?(.UTF-8)?` (`pl_PL.UTF-8`, `en_US.UTF-8`, `fil_PH.UTF-8`, `pl`, `pl_PL`); `C`, `pl_PL.utf8`, `PL_pl.UTF-8`,
  powtórzenie → profil odrzucony (`PW_ERR_MALFORMED`); `LANG`, `LC_MESSAGES`, `LC_ALLX` → nieobsługiwana nazwa. Ta sama reguła
  w aplikacji (`prospero_env_locale`, kod `PROSPERO_ENV_LOCALE`).
- Wartość z aplikacji: „Język gry” wybrany dla gry (nazwa Steam → kod → POSIX), inaczej język aplikacji
  (`i18n_posix_locale`: `pl` → `pl_PL.UTF-8`, `en` → `en_US.UTF-8`, kod społeczności → region albo zwykła lokalizacja, nieznany
  → `en_US.UTF-8`). Własny `LC_ALL` profilu wygrywa. Diagnostyka `runtime.stage 895` (1 zapisany, 2 runtime bez `game_locale`,
  3 brak wolnego wiersza, 4 wiersz profilu).
- **Skutek**: Wine bierze lokalizację Windows gry z `LC_ALL` (gdy `setlocale` daje „C”) — gra w polskiej aplikacji widzi
  polską lokalizację Windows: strona kodowa ANSI **CP1250** i **przecinek** dziesiętny. Gra, która parsuje liczby bieżącą
  kulturą, zachowa się jak na polskim PC. Furtka: „Język gry: English” dla tej gry albo `[debug] env LC_ALL=en_US.UTF-8`.

### 0.4 Aplikacja 1.1.8 (poz. 20–24; opis szczegółowy w dokumentach aplikacji)

- **20 NW.js / RPG Maker MV/MZ** — `nw.dll`/`nw_elf.dll`/`nw.pak`/`package.nw` → DXVK + `--single-process --in-process-gpu
  --no-sandbox --disable-gpu-sandbox --js-flags=--max-old-space-size=1024` (+ `PW_CHROMIUM_MEMORY=1`); `runtime.stage 890` = 1
  ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
- **21 fakty systemowe** — `CentralProcessor\N` (`ProcessorNameString`, `Identifier`, `~MHz`, `VendorIdentifier`) i
  `System\Identifier = AT compatible` w `system.reg` (diag 891); `SteamGameId`/`SteamAppId` w `user.reg` (diag 892); `LC_ALL` (§0.3)
  ([GAME_LAUNCH.md](GAME_LAUNCH.md) krok 7–8).
- **22 reguły silników** — FNA bez FNA3D i MonoGame DesktopGL → OpenGL, SIL (FTL) → OpenGL, XNA tylko przy `Game`/`Graphics`,
  Watcom → tłumacz x86, bootstrap Unity (`pe_launch_instead`), UDK `EULAAccepted` (diag 890/893).
- **23 Steamworks i instalacja** — Source SDK Base (215/218/243730/243750) posiadane przez konto → `owned_app_ids.txt` +
  `depots.txt` gbe; depoty `realm` ≠ `steamglobal` pomijane; podklucz językowy `installscript.vdf` wg języka gry
  ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md), [STEAM_DEPOTS.md](STEAM_DEPOTS.md)).
- **24 przepisy gier** — tabela `recipes[]` (GTA IV CE, GTA SA, Black Mesa, Splinter Cell: Conviction, PES6, Gears of War: E-Day,
  HoMM IV, STRETCHER.MEN), pamięć DXVK per gra 2–6 GiB, linie `d3d9.*` w `C:/.ps5pcgl-dxvk.conf` (diag 894)
  ([GAME_PROFILES.md](GAME_PROFILES.md) 2f).

## 1. Zmiany zachowania widoczne dla wszystkich gier

- **wave32 domyślnie** (RADV 0011): `ps_wave_size` jest w kluczu pamięci shaderów RADV, a nowa biblioteka i tak zmienia UUID
  pamięci — **pierwsze uruchomienie każdej gry po aktualizacji kompiluje potoki od nowa** (dłuższe ładowanie raz). Różnica wobec
  Playdena: Playden zostawia wave64 dla istniejących profili („version 1”), my przełączamy wszystkie gry (decyzja nocy).
- **Nazwa i ID GPU**: Vulkan, DXGI (DXVK), VKD3D-Proton i AGS widzą 1002:73DF „AMD Radeon PlayStation 5 GPU” (wcześniej „PS5”
  1002:0000; wined3d zna 0x73df jako RX 6700 XT). Klucz adaptera w rejestrze zmienia się z `DEV_0000` na `DEV_73DF` — istniejący
  prefiks dostaje nowy wpis i LUID (stary usuwa `cleanup_devices` win32u — sprawdzone w źródle, nie na konsoli); pamięci potoków
  DXVK/VKD3D kluczowane ID przebudowują się raz. AGS: RDNA2, 36 CU / 18 WGP, 64 ROP, 2230 MHz, pamięć 1750 MHz, 448 GB/s,
  10,28 TFLOPS (gdy ID 73DF i nazwa zawiera „PlayStation 5 GPU”).
- **Wolne miejsce**: `GetDiskFreeSpace(Ex)` dla C:\ i Z:\ (oraz katalogu na `/data`) = wolne statfs − 60 GiB, nie mniej niż 0;
  rozmiar dysku bez zmian; USB — pełne wolne miejsce USB. Przy statfs < 60 GiB gra widzi 0 B wolnego (aplikacja w tym stanie i tak
  odmawia instalacji).
- **Układ pamięci 64-bit** (Wine 1094): każda gra — region RADV wyłączony, dorezerwowane 256 GiB od `0x9000000000`.
- **Wyjście z gry** (fork 0060): gry Vulkan (DXVK/VKD3D/Zink/RADV) czekają przy wyjściu zwykle 16–40 ms, najwyżej 500 ms; gry GDI —
  bez zmian.
- **VKD3D-Proton**: nowy build id (`v3.0.1-2-g3772b8d5`) — gry D3D12 przebudowują pamięć potoków raz.
- Rozmiar wysyłki runtime rośnie o ok. 150 MB (d3dx9_24…43 ×2) i resztę nowych modułów.

## 2. Logi (tylko liczby, adresy i stałe kody — bez nazw, tokenów, ścieżek gracza)

| Źródło | Linia |
| --- | --- |
| tytuł (0060) | `PW_WINE64 display quiesce reason=<powód> status=<0 drained, 1 brak wyjścia, -1 limit> waited_ms=<ms> pending=<n>`; `… status=unavailable` (brak eksportu w `libvulkan.prx`) |
| Wine 1088 | `wine-ps5: socket <receive buffer\|send buffer> of <N> bytes refused by the kernel, <M> set` (najwyżej 8 razy) |
| Wine 1089 | `wine-ps5: PW_CHROMIUM_MEMORY=1: a page decommitted beside a protected one is cleared through its host page, a commit without memory reports the commit limit` |
| Wine 1091 | `wine-ps5: a 32-bit program's 4 GiB of address space: <N> of 2047 MiB above 2 GiB reserved in <P> pieces (image flag <0\|1>)` |
| Wine 1093 | `wine-ps5: a reservation of <rozmiar> bytes asked at <adres>, above the console's <limit>, placed at <adres> (WINE_PS5_HIGH_RESERVE_ELSEWHERE; only the first is said)` |
| Wine 1094 | `wine-ps5: the GPU driver's device memory 0x4000000000-0x8000000000 is no place for Windows memory (PW_PS5_GPU_REGION=0 gives it back): 256 GiB of the high area lie there, 256 GiB more reserved at 0x9000000000` |
| fork 0062 (`pw_wine_dmem_ps5.c`) | `wine-ps5: direct memory <krok> refused: address …, … bytes, protection …, status …, largest free block <N> MiB (refusal <n>)` (pierwsze 32, potem co 1000.) |
| Wine 1106 | `FIXME: Failed to compile the effect, hr …: <komunikaty kompilatora>` (kanał d3dx) |
| DXVK 0007 | `Exporting semaphores of type 8 not supported by device` (płot współdzielony bez eksportu) |
| VKD3D 0002 | `Can't share a resource without VK_KHR_external_memory_win32.`, `Can't share a fence without VK_KHR_external_semaphore_win32.`, `Can't open shared handle … without Win32 external handles.`, `Shared resource without VK_KHR_external_memory_win32: it can't be shared.` |
| aplikacja | `runtime.stage/failed 890–895` (reguła silnika, procesor, `SteamGameId`, UDK, przepis — bity, `LC_ALL`) |

Wine 1095/1096, 1097–1100, 1103, 1107–1109, 1112–1119, 1120/1121 i RADV 0011/0012 nie dodają linii logu (tylko TRACE/WARN Wine).
Zniknąć powinny: `Unhandled IPPROTO_IP message header type 68` (FIXME), `GetAdaptersAddresses` z błędem, wined3d `Failed to retrieve
GPU description for device "PS5" 1002:0000`, `[ScePthread/System] Internal Memory is running out.` (Spec Ops).

## 3. Znane ograniczenia

- **Wine 1107 uśpiona**: runtime wysyła `crypt32.prx`, `secur32.prx` i `libgnutls.prx` z wydania v0.2.0 (budowa `--without-gnutls`),
  więc 1107 działa dopiero po przebudowie crypt32/secur32 z GnuTLS (obraz `ps5steam-runtime-wineps5:2` nie ma `pkg-config`, pełna
  przebudowa Wine). Skuteczna poprawka poz. 11 to przypięcie `libgnutls` w loaderze `ntdll.prx` (fork 0069). Naszego crypt32 bez
  GnuTLS **nie wolno** wysyłać (traci import PFX).
- **Poz. 1 bez prawdziwych adapterów**: 1087 naprawia sposób zawodzenia, nie treść — `GetAdaptersAddresses` zwraca loopback i
  odłączony „Ethernet” bez DNS; ICE Steam dalej nie ma kandydata hosta (przekaźniki/STUN bez zmian). Prawdziwe tablice: nsiproxy
  albo adapter z `sceNetCtlGetInfo` (PEERS B34, BACKLOG.md).
- **1094 domyślnie dla każdej gry 64-bit** — sprawdzić grę .NET 7+ (rezerwacja GC 256 GiB); furtka `PW_PS5_GPU_REGION=0`.
- **1091**: wiele odwzorowań jądra w 2–4 GiB może rozbić rezerwację na kawałki i zapełnić tabelę 64 regionów dmem (linia logu
  podaje liczbę kawałków; przy przepełnieniu znana linia „no direct memory region”).
- **1093** nie jest sterowalna z profilu (rodzina `WINE_`).
- **1096 / rezerwa**: `mountmgr.sys` (rozmiar woluminu przez urządzenie menedżera montowania, rzadkie) dalej woła `fstatvfs` libc bez
  reguły korzenia i rezerwy. FreeBSD zeruje `f_fsid` dla tytułu, więc „ten sam wolumin” rozpoznaje rozmiar bloku + łączny rozmiar.
- **1100**: zegar wątku tylko dla pseudo-uchwytu `GetCurrentThread()`; zawartość TSC_AUX na jądrze PS5 niepotwierdzona (gdy 0 —
  zachowanie jak dotąd).
- **1105/1106**: pozostałe metody `ID3DXEffectCompiler` (GetDesc, GetFunction, techniki, SetLiteral) to dalej zaślepki;
  tworzenie kompilatora teraz preprocesuje źródło (źródło odrzucone przez preprocesor Wine zawodzi już przy tworzeniu — jak natywnie).
- **1113**: identyfikatory strumieni MP4 od 1 (jak Windows); 1115 działa tylko z `DisableGstByteStreamHandler` (nasz runtime go nie
  ustawia — domyślna ścieżka to winegstreamer/1116).
- **1101**: hak `WH_CALLWNDPROC` na wątku pulpitu nie widzi wysłań z innych wątków (jak u Playdena).
- **wave32 dla wszystkich** — gry sprawdzone na wave64 zmieniają tryb shaderów; reguła „zostaw wave64 per profil” jak u Playdena to
  decyzja aplikacji na później (BACKLOG.md).
- **VKD3D 0002**: gałęzie płotów współdzielonych nieosiągalne na PS5 (płot jest zwykły) — sprawdzone tylko czytaniem kodu.
- Moduły PE z naszej budowy wine-ps5 (także 60 nowych) mają sekcje debug DWARF (np. d3dx9_43 x64: 621 KB w wydaniu → 4,3 MB), stąd
  +187 MB po rozpakowaniu; odchudzenie zmieniłoby wszystkie przypięcia modułów — kandydat do BACKLOG.md.

## 4. Budowa (host, 2026-11-16)

- `runtime_build.py radv`: RADV `a13d2e2370ac52af1822d39accbb04a1084d5f1f`, archiwum
  `d795bad8cd31ce4ebf0f7dbcdc9f137cd2a003b504eefb6ffc7862dae6d0949d` (= zamek; para `.20` w `radv.previous`). RADV 0011
  `0e69cde2…`, 0012 `6193e8e7…`.
- `runtime_build.py title` (×2): `eboot.bin` `6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5`, build id
  `6f84ec071d154933159a6034d5c5bac88ff7c69a` (fork 0001–0072), dwie budowy identyczne; `.20` (`b1dfcea0…`) w `fork.previous`. Testy
  forka w kontenerze: `test_pw_videoout_quiesce`, `test_display_quiesce_wiring.py`, `test_pw_game_profile` (z `LC_ALL`), kontrakt,
  tożsamość tytułu.
- `runtime_build.py wine-ps5` (×2): 229 łatek, exit 0, `SHA256SUMS` 169 modułów identyczne między budowami. Zmienione 17 modułów
  (`ntdll`, `wineserver`, `win32u`, `winedmo`, `winegstreamer`, `libvulkan` `.prx`; `ntdll`, `kernelbase`, `wined3d`, `amd_ags_x64`,
  `winegstreamer` `.dll` ×2; `wow64.dll`), **60 nowych w `ship`**: `iphlpapi`, `msvcp80`, `msvcp90`, `d3dx9_24…43`, `dbghelp`, `quartz`,
  `colorcnv`, `msvproc`, `mfplat`, `mfreadwrite`, `mf` (i386 + x86_64). Przypięcia `.20`: `previous_modules_sha256["0.2.0-ps5steam.20"]`
  (nowe moduły = `null`). Pełna lista z hashami: `third_party/prospero-win/UPSTREAM.json` (`wine_ps5`).
- `build-wine-ps5.sh` sprawdza m.in. eksport `pw_videoout_quiesce`, napis `RADV_PS5_PS_WAVE64`, nazwy `PW_CHROMIUM_MEMORY`,
  `PW_PS5_GPU_REGION`, `WINE_PS5_HIGH_RESERVE_ELSEWHERE`, `PW_DATA_RESERVE_MB` w `ntdll.prx`, napisy 1088/1094/1120, nowe moduły PE
  obu architektur, `amd_ags` 1121; uruchamia 14 nowych testów hosta forka i 5 harnessów (`test_wine_bsd_control_messages`,
  `test_wine_sndbuf_zero`, `test_wine_adapters_without_dns`, `test_wine_sock_buffer_halving`, `test_wine_gpu_identity`).
- `runtime04_pe.py vkd3d-build` (×2 identyczne): VKD3D-Proton `3.0.1-ps5steam.2` — nowe `d3d12core.dll` x64 `179f05e8…`, x86
  `8008c62d…`; `d3d12.dll` bez zmian. `dxvk-build` (×2 identyczne): DXVK `2.6.2-prospero3-ps5steam.2` — nowe `d3d9`, `d3d11`, `dxgi`
  (x64 `35532b2e…`, `a73f4136…`, `af8838ef…`; x86 `1e5fe379…`, `6009a92e…`, `90e81fac…`), `d3d8` i `d3d10core` bez zmian.
  Zamek: `components.dxvk`, `components.vkd3d_proton` (lista `patches` z pochodzeniem każdej łatki).
- `runtime_build.py verify` i `components`: OK. Testy hosta: `tests/test_runtime*.py` 313 OK (5 pominiętych); aplikacja — testy
  zmienionych modułów OK, build GPU bez ostrzeżeń.
- Pełna mapa łatek (grupa → łatki Wine → pliki, hashe): `third_party/prospero-win/UPSTREAM.json` (`fork.patches[].origin`) i
  [third_party/prospero-win/README.md](../third_party/prospero-win/README.md).

## 5. Pakiet, wdrożenie i wycofanie

Etap Pakiet (2026-11-16 05:08, host; `.toolchain/runtime/package/0.2.0-ps5steam.21/`):

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.21.zip` | `cad701e727ca11c4c26cd5909c5d0b510218f8069f50d92885b2a93ca92dc934` | 352 565 599 B; 2412 plików w manifeście, 2424 w zipie, 974 123 190 B po rozpakowaniu (`.20`: 787 MB); dwa przebiegi identyczne |
| `ps5steam-runtime.json` (manifest) | `9f29983f60ab1a458fefc499cbfcc0c64701fae857c698637e4b764e9822367d` | 26 możliwości |
| szablon `ps5steam-template-0.2.0-ps5steam.21.zip` | `2d89352ce30f117321e9394a31aee32a2fe0a1a3b2e4662f028db8c3a62154ef` | 1932 pliki, 136 970 625 B; trzy przebiegi identyczne; względem `.20` zmienione tylko d3d9/d3d11/dxgi/d3d12core/winegstreamer (system32 + syswow64) i `template.json` |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.21.json` | `d33936a7254711115977e81ad34b39dc34b804f5bf017520db882c145d485924` | = `third_party/prospero-win/UPSTREAM.json` (sprawdzone w etapie Wydanie) |
| `eboot.bin` tytułu | `6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5` | fork 0001–0072 |

Względem `.20`: 15 nowych członków zipu (źródła 0060–0072, `dxvk/0007`, `vkd3d-proton/0002`), 80 zmienionych, 0 usuniętych.
Folder do ręcznego wgrania: `dist/console-upload-runtime21/` (`UPLOAD.txt`: zmiana nazwy katalogu szablonu `.20` → `.21` + 106 plików,
415,4 MB, manifesty na końcu). Testy: `tests/test_runtime21.py`. Wdrożenie tylko za zgodą użytkownika —
MORNING_2026-11-16_PEERS.md, próby: RUNTIME_21_VERIFICATION.md.

Wycofanie do `.20` przez zamek (pakiet `.20` jest pełny — 2409 plików — więc nadpisuje 17 zmienionych modułów i 60 modułów, które
`.21` podmienia, kopiami `.20`/wydania; `runtime_deploy.py` niczego nie usuwa):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.20/UPSTREAM-0.2.0-ps5steam.20.json
```

Aplikacja 1.1.8 na `.20` jest bezpieczna: bez `chromium_memory`/`game_locale` nie pisze `PW_CHROMIUM_MEMORY` ani `LC_ALL`;
pozostałe zmiany aplikacji (przepisy, reguły silników, klucze procesora, `SteamGameId` w `user.reg`, `DXVK_CONFIG_FILE`) działają na
każdym runtime. Pojedyncze cofnięcie bez wycofania całości: `[debug] env RADV_PS5_PS_WAVE64=1` (wave64), `PW_PS5_GPU_REGION=0`
(układ pamięci), `PW_DATA_RESERVE_MB=0` (surowe wolne miejsce).
