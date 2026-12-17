# Renderer GPU: Vulkan (RADV) i próba GPU (zadania 59, 60-GPU)

[English version](en/GPU_RENDERER.md) · Odbiór: GPU_RENDERER_VERIFICATION.md

Pakiet WP-I z research/DESIGN_E_G.md. Podstawą jest raport
research/GPU_RENDERER.md. Dowody z hosta i lista prób na PS5:
GPU_RENDERER_VERIFICATION.md.

## Co powstało

| Element | Plik | Rola |
| --- | --- | --- |
| Budowa RADV | `docker/radv/Dockerfile`, `docker/radv/build-radv.sh`, `scripts/radv_build.py` | Archiwum `libvulkan_radeon.ps5.a` (RADV+ACO+NIR, wydanie bez asercji), `libps5platform.a`, nagłówki Vulkan, builtins Linux, skrypt linkera; wszystko z przypiętych rewizji, w Dockerze |
| Przypięcia | `third_party/radv/UPSTREAM.json`, `third_party/radv/PROVENANCE` | Rewizje, sumy, licencje; po budowie sumy artefaktów (`radv_build.py lock`) |
| Backend Vulkan | `src/draw_vk.{c,h}` | Rysuje listę `DrawList` (WP-H) tym samym strumieniem instancji co `draw_cpu`; swapchain VK_KHR_display 1080p FIFO; atlas glifów; tekstury okładek z LRU; tryb „raster CPU, prezentacja Vulkan” |
| Shadery | `src/shaders/batch.{vert,frag}.glsl` → `*.spv.inc` | Port 1:1 shadera wsadowego PS5_VKHomebrewUI (SDF), reguła glifów pokryciowych jak w `draw_cpu` |
| Próba GPU | `src/gpu_probe.{c,h}` | Scena testowa z animacją, pomiary czasu i pamięci, zdarzenia `gpu.stage/gpu.failed` |
| Wariant `--gpu` | `scripts/native_app.py` | Przepis łączenia RADV (raport §1.3), CRT z `ps5_fp_ieee()`, kontrole importów |
| Testy | `tests/test_draw_vk.py`, `tests/draw_vk_harness.c`, `tests/draw_vk_fake.c`, `tests/draw_vk_lavapipe.c` | Fałszywy sterownik Vulkan (ASan/UBSan), lavapipe w Dockerze, kompilacja wariantów, link na Macu |
| Pozycja 60 | `src/ui_render.{c,h}`, `src/video_ps5.c`, `src/ui_screens.{c,h}`, `src/draw_vk.{c,h}` | Taktowanie 59,94 kl./s wariantu `--gpu`, przejścia ekranów, pomiar klatek i pamięci GPU (kody `ui.renderer` 24/25/26) — sekcja „Pozycja 60” niżej |
| Testy 60 | `tests/ui_render_harness.c` (`pacing`, `gpu_memory`), `tests/ui_screens_harness.c` (`transitions`, widoki `transition-*`), `tests/draw_vk_views_lavapipe.c` | Model FIFO na wirtualnym zegarze µs, przejścia na wstrzykiwanym czasie, wszystkie widoki GPU↔CPU na lavapipe |

Domyślny build (bez `--gpu`) **nie zmienia zachowania**: `draw_vk.c` i `gpu_probe.c` bez
`PS5PCGL_GPU=1` kompilują się do zaślepek (`draw_vk_available()==0`, reszta zwraca `-1`/`ENOSYS`),
nie odwołują się do Vulkan, RADV ani nowych importów `sce*`. Ścieżka linkowania i obiekty
domyślnego wariantu są identyczne jak przed zmianą.

## Budowa archiwum RADV (Docker)

```
scripts/radv_build.py build      # obraz + archiwum → .toolchain/radv/1ba9874f4786/radv/
scripts/radv_build.py verify     # SHA256SUMS + PROVENANCE + przypięcia
scripts/radv_build.py lock       # zapisuje sumy artefaktów w third_party/radv/UPSTREAM.json
scripts/radv_build.py headers    # nagłówki Khronos v1.4.354 (testy hosta, bez Dockera)
scripts/radv_build.py glslang    # glslangValidator 14.0.0 zbudowany na Macu (bez CMake)
scripts/radv_build.py shaders [--check]
scripts/radv_build.py lavapipe   # draw_vk na lavapipe w kontenerze, porównanie z draw_cpu
scripts/radv_build.py lavapipe-views [--dump DIR]   # wszystkie widoki UI 2.0 (139): draw_vk (lavapipe) vs draw_cpu (60, krok 3)
```

- Obraz: `ubuntu:24.04@sha256:68ee2200…` (natywny `linux/arm64` na Macu z Apple Silicon; prospero-clang
  to clang hosta z `-target x86_64-sie-ps5`, więc obiekty PS5 nie zależą od architektury kontenera).
  Narzędzia: LLVM/Clang 18, libclc-18, SPIR-V LLVM Translator 18, SPIRV-Tools, meson 1.6.1 (PyPI),
  glslang-tools, lavapipe. Dokładne wersje pakietów trafiają do `packages.txt` obok artefaktów.
- Kroki (`docker/radv/build-radv.sh`, odtworzone z PS5_Vulkan `tools/setup-native-dependencies.sh` i
  `tools/build-radv.sh release`): pobranie trzech repozytoriów dokładnie na przypiętych commitach
  (`git fetch --depth 1 origin <sha>` + kontrola `HEAD`), instalacja SDK forka
  (`platform/tools/setup-sdk.sh`: wydanie v0.42 z kontrolą SHA-256 + nagłówki forka + `libps5platform.a`),
  narzędzia hosta `mesa_clc`/`vtn_bindgen2`, kompilacja krzyżowa meson z opcjami raportu §1.2
  (`-Dradv-winsys=ps5 -Db_ndebug=true …`), pobranie builtins Linux z paczki Ubuntu (dwie sumy SHA-256),
  eksport, `PROVENANCE.txt`, `SHA256SUMS`, archiwa źródeł (`sources/*.tar.gz`, wymóg GPL).
- Wolumen `ps5steam-radv-work` trzyma źródła i drzewa budowy (ponowna budowa jest przyrostowa).
- **Bez montowania katalogów projektu** w kontenerze: wynik jest kopiowany `docker cp`, a źródła do
  testu lavapipe idą strumieniem tar przez stdin. Montowanie folderu spod `~/Documents` czeka na
  zgodę prywatności macOS i blokuje *każde* uruchomienie kontenera w Docker Desktop (zaobserwowane
  2026-10-24, opis w VERIFICATION).
- Pinned: PS5_Mesa `1ba9874f…`, SDK fork `611893fc…`, PS5_Vulkan `f410e67a…`, builtins
  `libclang-rt-18-dev_18.1.8-20ubuntu11_amd64.deb` (deb `e7077f4f…`, plik `61002d0f…`).
  Archiwum budujemy clangiem 18 (autor upstream używa 22) — zgodne z naszym LLVM 18.1.8 i libc++ 18 SDK.
  Różnica clang 18: na celu PS5 nadpisuje widoczność deklaracji `extern` (`-fvisibility-externs-
  nodllstorageclass=default`), przez co ukryte słabe punkty wejścia Mesy (NULL, gdy brak implementacji)
  stawały się słabymi importami dynamicznymi, których konwerter tytułu nie umie rozwiązać
  (`no public SDK stub exports required symbol radv_EnumeratePhysicalDevices`). Budujemy więc z
  `-Dc_args/-Dcpp_args=-fvisibility-externs-nodllstorageclass=keep` (zachowanie nowszego clanga);
  link sprawdza, że w `.dynsym` nie został żaden słaby import.

## Wariant `--gpu` w `scripts/native_app.py`

`native_app.py build --gpu` (próba: `--gpu-probe`, implikuje `--gpu`; to samo dla `install`/`update`):

1. `radv_build.verify()` — brak lub zmiana artefaktów przerywa build.
2. Flagi naszych obiektów: dotychczasowe + `-fdenormal-fp-math=ieee -DPS5PCGL_GPU=1 -DVK_NO_PROTOTYPES
   -isystem <radv>/include` (+ `-DPS5PCGL_GPU_PROBE=1`). Obiekty w `build/native/gpu/`.
3. CRT: kopia `third_party/native-app/app_crt.cpp` z wywołaniem `ps5_fp_ieee()` przed `_init_env`
   (MXCSR 0x1f80, x87 0x37f — konsola startuje tytuł z FTZ/DAZ; RADV/ACO zakładają IEEE). Plik
   dostawcy pozostaje nietknięty (sumy w `UPSTREAM.json`), łatka jest wąska i sprawdzana.
4. Link (`gpu_link`): `-T ps5-pie-unwind.ld -L third_party/native-app` (INCLUDE `ps5-pie.ld`, symbole
   `__eh_frame*` dla libunwind), `--whole-archive libvulkan_radeon.ps5.a`, grupa libc++/libc++abi/
   libunwind (SDK v0.44) + builtins Linux + `libps5platform.a`, `--wrap` wątków, `fclose/fflush` i
   alokatora, `--defsym=<f>=ps5_<f>` dla funkcji libc, których tytuł nie dostaje (lista raportu +
   opcjonalne `localeconv strcasestr mkstemp readlink link symlink`, jeśli platforma je definiuje),
   skrypt wersji czyniący je lokalnymi, `--exclude-libs=ALL`, nasze `app-symbols.map`.
5. Kontrole po linkowaniu: `libSceAgc.sprx` i `libSceAgcDriver.sprx` w `NEEDED`; `localeconv` nie może
   zostać niezwiązany; **żaden import nie może pochodzić wyłącznie z `libkernel_sys.so` /
   `libScePosixForWebKit.so`** (w tytule byłby NULL); brak słabych importów bez dostawcy.
   Dotychczasowe kontrole AppContent działają dalej. Do `-L` trafia `SDK/target/lib`
   (`libunwind.a` żąda `pthread` przez specyfikator bibliotek zależnych).
6. `native-build-info.json` dostaje sekcję `gpu` (rewizje, sumy archiwów, rozmiar `eboot.bin`).

Rozmiar: `eboot` wariantu GPU ma ok. **29 MB** (próbny link całej aplikacji; wariant CPU 2,7 MB),
`llvm-pie.elf` ok. 100 MB (informacje debug z archiwum `debugoptimized`, konwerter ich nie przenosi).
Instalator i aktualizator osadzają pakiet w ELF jako tablice C — dla wariantu GPU to ok. 30–60 MB
ładunku przez pldmgr (do sprawdzenia przy próbie; alternatywa: FTP do `/data/homebrew/PPSA99587`).

W wariancie próby `video_ps5.c` jest kompilowany z `-Dvideo_show_screen=video_show_screen_cpu`,
a `gpu_probe.c` dostarcza `video_show_screen()`: najpierw próba GPU; porażka przed punktem bez powrotu
→ zwykły ekran CPU (`video_show_screen_cpu`), który sam otwiera VideoOut.

## Backend `draw_vk`

API (`src/draw_vk.h`): `draw_vk_init`, `draw_vk_attach_display`, `draw_vk_frame`, `draw_vk_present`,
`draw_vk_frame_pixels`, `draw_vk_readback`, `draw_vk_texture_forget`, `draw_vk_stats`,
`draw_vk_shutdown`, `draw_vk_display_claimed`, `draw_vk_last_error`, `draw_vk_available` oraz czyste
pomocniki `draw_vk_scissor` i `draw_vk_compare`.

Kolejność (raport §2) i **zasada punktu bez powrotu**:

1. `draw_vk_init`: `MESA_SHADER_CACHE_DISABLE=true` (domyślny cache RADV leży w `/app0`, którego pliki
   hashuje nasz aktualizator), instancja Vulkan 1.3 (`VK_KHR_surface`+`VK_KHR_display`), urządzenie
   (`VK_KHR_swapchain`, `dynamicRendering`, `synchronization2`), potok z tablic SPIR-V, zasoby klatek,
   wgranie atlasu glifów (`R8_UNORM`), **autotest offscreen**: scena 128×128 (gradient, ramka,
   koło, kapsuła, trójkąt, obraz RGBA, tekst „Ąż”) z GPU porównana z `draw_cpu` (max różnica ≤ 16,
   średnia ≤ 1 poziom). Każdy błąd → `-1`, wszystko zwolnione, VideoOut nietknięty: wywołujący
   zostaje przy rendererze CPU.
2. `draw_vk_attach_display`: `vkGetPhysicalDeviceDisplayPropertiesKHR`, potem **punkt bez powrotu**
   (`draw_vk_display_claimed()=1` przed `vkGetDisplayModePropertiesKHR`, które w RADV otwiera VideoOut
   na resztę procesu), tryb 1920×1080 najbliższy 59,94 Hz, powierzchnia płaszczyzny 0, swapchain
   `B8G8R8A8_UNORM`, FIFO, min. 3 obrazy. Błąd po tym kroku nie pozwala otworzyć VideoOut ponownie:
   zostaje tryb „raster CPU, prezentacja Vulkan” albo zakończenie aplikacji. Nieudane podłączenie
   zwalnia częściowo utworzoną powierzchnię, swapchain, widoki i semafory, więc można je ponowić
   (zajęcie VideoOut zostaje).
3. Klatka: 2 klatki w locie (płot, semafor akwizycji na slot, semafor renderu na obraz swapchainu),
   bufor instancji na slot (`max_instances × 96 B`, domyślnie 768 KiB), staging tekstur
   `DRAW_VK_UPLOAD_LIMIT` = 8 MiB na slot (mieści obraz 1920×1080 RGBA; większy obraz jest pomijany
   jak brakująca tekstura).
   Każdy przebieg (`DlRun`) = nożyce (reguła środków pikseli jak `draw_cpu`: `[floor(e+0,5), …)`) +
   zestaw deskryptorów tekstury + `vkCmdDraw(6, n, 0, first)`. Atlas jest w zestawie 0 przez całą klatkę.
   Mieszanie: proste alfa (SRC_ALPHA/ONE_MINUS_SRC_ALPHA, alfa ONE/ONE_MINUS_SRC_ALPHA) — jak `draw_cpu`.
   Czas `vkAcquireNextImageKHR` trafia do `DrawVkStats.last_acquire_us` (taktowanie, pozycja 60).
4. Tekstury: identyfikator → obraz (przez ten sam `DrawCpuSources.lookup` co CPU), formaty
   `RGBA8` (identyczność), `XRGB32` (`B8G8R8A8_UNORM` + swizzle A=1, bufor `CoverView`), `R8`
   (swizzle 1,1,1,R), próbnik liniowy clamp-to-edge. LRU w bajtach (maks. 1024 tekstur); budżet
   (pozycja 60, krok 5) = 1/32 wolnej pamięci direct (`sceKernelAvailableDirectMemorySize` na konsoli
   w buildzie GPU, w testach `DrawVkConfig.direct_free`) w granicach 32–96 MiB, 64 MiB gdy nieznana
   (host); jawne `texture_budget` wygrywa. Nie usuwa tekstur użytych w ostatnich 2 klatkach; gdy brak
   miejsca lub stagingu — obraz pominięty w tej klatce (licznik `texture_misses`), jak brak tekstury
   w `draw_cpu`. Brak pamięci w sterowniku przy tworzeniu tekstury (`VK_ERROR_OUT_OF_*_MEMORY`):
   budżet spada do połowy bajtów trzymanych w pamięci podręcznej (nie niżej niż 8 MiB, nigdy w górę),
   LRU zwalnia do niego, tekstura jest ponawiana raz; `ui.renderer 13` z `error` = −nowy budżet w MiB
   (najwyżej raz na klatkę; ujemny, bo dodatni kod 13 z `ui_render` liczy brakujące tekstury);
   `DrawVkStats.texture_budget/direct_free/texture_oom`.
   Zmiana treści pod tym samym id wymaga `draw_vk_texture_forget` lub nowego id (zasada `dl_damage`).
   O16 przygotowuje tekstury widoczne na liście po odzyskaniu slotu klatki. Odczyt pikseli,
   utworzenie obrazu, pamięci i deskryptora oraz kopiowanie wierszy do stagingu kończą się przed
   `vkBeginCommandBuffer`. W buforze poleceń pozostają bariery i kopie GPU przed rysowaniem.
   Zostaje limit 8 MiB stagingu na klatkę i jedna wysyłka ze zwykłą synchronizacją slotu.
   Obraz odłożony przez limit stagingu powoduje kolejną klatkę także na statycznym ekranie.
   Przy nieudanej wysyłce nowe tekstury są usuwane z LRU i mogą być przygotowane ponownie.
5. „Raster CPU, prezentacja Vulkan”: `draw_vk_frame_pixels` wgrywa bufor w formacie `renderer.c`
   (bajty R,G,B,A) do tekstury i rysuje jeden czworokąt z próbnikiem najbliższym → wynik bit w bit
   (lavapipe: max różnica 0).
   Od 1.4.6 VideoOut rezerwuje 8 294 400 B na raster przed uruchomieniem wątków biblioteki.
   Przy odmowie alokacji podczas rysowania usuwa z RAM miniatury i ponawia próbę.
   Vulkan rezerwuje raster na żądanie. Przy odmowie pożycza bufor tekstur bieżącej klatki po
   zakończeniu pracy GPU (`ui.renderer 29`). Każdą taką klatkę i pierwszą po odzyskaniu pamięci
   rysuje w całości. Brak obu buforów kończy pętlę z `DIAG_VIDEO_MEMORY_FAILED`.
6. Błąd po akwizycji obrazu: pusta wysyłka konsumuje semafor i obraz wraca przez `present`, więc
   swapchain i semafory pozostają spójne dla następnej klatki lub trybu CPU. Nieudane
   `vkQueuePresentKHR` (także w tej ścieżce) albo nieudana pusta wysyłka mogą zostawić semafor
   zasygnalizowany: po `vkDeviceWaitIdle` jest on niszczony i tworzony od nowa (przy błędzie tworzenia
   `begin_frame` ponawia je przed akwizycją). Test `recover` sprawdza, że po każdym pojedynczym błędzie
   w fazie klatek kolejne klatki przechodzą.
7. `draw_vk_shutdown` z klatką narysowaną, ale niezaprezentowaną, najpierw ją prezentuje (obraz
   i semafor nie są niszczone w trakcie użycia).

Pamięć: księgowość hosta przez `memory_budget` (struktura, tablica tekstur, tablica zestawów
przebiegów ≈ 200 KiB); pamięć Vulkan/sterownika jest poza budżetem zarządzanym (64–512 MiB) i raportowana w
`DrawVkStats.device_bytes` (lavapipe, 1080p offscreen: ≈ 51 MiB z buforem odczytu i stagingiem 2 × 8 MiB; na konsoli dochodzi
swapchain 5 × 10 MiB z raportu). Wątki: jeden właściciel (wątek UI).

## Próba GPU (`gpu_probe`)

`gpu_probe_run(config, report)`: atlas → `draw_vk_init` (autotest) → `draw_vk_attach_display` →
animowana scena (`gpu_probe_scene`: gradient tła, tytuł i pangram po polsku, karty z cieniem i
powiększeniem fokusu, okładka syntetyczna z zaokrągleniem, spinner-łuk, symbole pada ✕ ○ △ □, gwiazda,
obrócony prostokąt, ścięty prostokąt, pasek postępu, poświata z przycięciem i kryciem, licznik klatek,
build) przez `seconds` sekund → `cpu_frames` klatek trybu „raster CPU, prezentacja Vulkan” → statystyki →
zamknięcie. Po pierwszej prezentacji `sceSystemServiceHideSplashScreen()` i `ui.renderer` (1).
Wynik: 0 — klatki GPU pokazane; −1 — porażka przed punktem bez powrotu (aplikacja przechodzi na CPU);
1 — porażka po zajęciu VideoOut (zwykły renderer CPU nie może już otworzyć VideoOut, aplikacja kończy
się kodem 1). Błąd klatki GPU po podłączeniu wyświetlacza nie przerywa próby: faza „raster CPU,
prezentacja Vulkan” (`cpu_frames`) i tak się wykonuje i jest raportowana (kody 44/45; jeśli żadna
klatka GPU nie została pokazana — ukrycie splasha i `ui.renderer` 2), dopiero potem wynik 1. To jest
dokładnie ścieżka zapasowa, której WP-J użyje w tej sytuacji.

### Kody diagnostyczne

`gpu.stage`: `result` = kod, `error` = wartość. `gpu.failed`: `result` = etap, `error` = `VkResult`
(ujemny) albo `-errno`. Zdarzenie `ui.renderer`: `result` 1 = GPU, 0 = powrót do CPU (`error` = etap),
2 = raster CPU z prezentacją Vulkan po błędzie GPU (`error` = etap błędu).

| Kod | Etap / znaczenie | `error` |
| --- | --- | --- |
| 1 | ładowanie punktów wejścia (`vk_icdGetInstanceProcAddr`) | — |
| 2 | instancja (rozszerzenia display) | VkResult |
| 3 | urządzenie fizyczne (Vulkan ≥ 1.3, kolejka grafiki) | VkResult |
| 4 | urządzenie logiczne, swapchain ext. | VkResult |
| 5 | potok, próbniki, deskryptory, shadery | VkResult |
| 6 | zasoby klatek | VkResult |
| 7 | atlas glifów | VkResult |
| 8 | autotest offscreen vs `draw_cpu` | `-EIO` przy niezgodności |
| 9 | właściwości wyświetlacza (przed punktem bez powrotu) | VkResult |
| 10 | tryby (VideoOut otwarty) — brak 1080p | VkResult |
| 11 | powierzchnia płaszczyzny | VkResult |
| 12 | swapchain i widoki | VkResult |
| 13 | klatka (akwizycja, wysyłka) | VkResult |
| 14 | prezentacja | VkResult |
| 15 | tekstura | VkResult |
| 16 | odczyt offscreen | VkResult |
| 17 | klatka CPU (raster CPU, prezentacja Vulkan) | VkResult/-errno |
| 30 | start próby | 0 |
| 31 | atlas gotowy | KiB |
| 32 | `draw_vk_init` zakończone | ms |
| 33 / 34 | autotest: maks. różnica / średnia ×1000 | poziomy |
| 35 | wyświetlacz podłączony (punkt bez powrotu minięty) | ms |
| 36 | pierwsza prezentacja (od startu próby) | ms |
| 37 / 38 / 39 | klatki GPU / p95 / maks. odstępu klatek | liczba / µs / µs |
| 40 / 41 | dostępna pamięć direct przed / po | MiB |
| 42 | sterta sterownika RADV (`radv_ps5_winsys_heap_usage`) | MiB |
| 43 | pamięć Vulkan zaalokowana przez `draw_vk` | KiB |
| 44 / 45 | klatki CPU-raster / p95 | liczba / µs |
| 46 | powrót do renderera CPU | etap błędu |
| 47 | koniec próby | 0 ok, 1 błąd |
| 48 | obrazy swapchainu | liczba |
| 49 | wgrane tekstury | liczba |
| 50 | p95 rastra CPU w zwykłej pamięci | µs |
| 51 | klatki pokazane z bufora przejściowego | liczba |
| 52 | p95 rastra CPU w buforze przejściowym | µs |
| 53 / 54 | cała klatka z buforem przejściowym, p95 / maksimum | µs |

Dla O15 osobna sonda `--gpu-probe` powtarza te same 120 klatek w zwykłym buforze i w buforze przejściowym Vulkana.
Przed drugim przebiegiem zwalnia zwykły bufor. Dzięki temu do próby nie trzeba wyczerpywać pamięci konsoli.
Porównaj 50 z 52 dla czyszczenia i rysowania, potem 45 z 53 dla całej klatki wraz z oczekiwaniem na bufor, wysyłką i prezentacją.
Kody 44 i 51 powinny mieć wartość 120, a 47 wartość 0. P95 ma rozdzielczość 100 µs i górną granicę 1 s. Kod 54 podaje czas najdłuższej klatki.
Zwykła aplikacja GPU nie wykonuje tej próby. Pomiar na konsoli pozostaje do wykonania.

## Pozycja 60: 60 kl./s, przejścia ekranów, budżet pamięci GPU

Stan 2026-10-30: **zrobione i sprawdzone na hoście, niewgrane**; kryterium „wszystkie ekrany na GPU w 60 kl./s”
potwierdza dopiero próba PS5 (lista niżej, dowody hosta w GPU_RENDERER_VERIFICATION.md §8).
Wcześniejsze kroki (pomiar 18/19, budżet tekstur, porównanie widoków na lavapipe) — research/GPU_RENDERER_60_PLAN.md.

### Co już było (atlas, obrazy, zaokrąglenia, wspólna scena)

Atlas glifów z polskimi znakami (`font_atlas`, R8, wgrywany raz), obrazy/okładki z zaokrągleniem i LRU tekstur, 9 kształtów SDF
(zaokrąglone prostokąty, cienie, kapsuły, łuki…), wspólny opis sceny `DrawList` rysowany przez `draw_cpu` (raster referencyjny)
i `draw_vk` (RADV). Wszystkie widoki UI 2.0 (dziś 139, w tym 4 klatki przejść) są porównywane GPU↔CPU na lavapipe (obie klatki
każdego widoku, max ≤ 16, średnio ≤ 1 poziom na kanał).

### Taktowanie (wariant `--gpu`)

Dotąd pętla `video_ps5.c` rysowała najwyżej co 32 ms (sufit ~31 kl./s), a od nocy 2026-10-29 na Vulkanie co 17 ms
(≤ 58,8 kl./s — co ok. sekundę jedna klatka powtórzona). Teraz (`ui_render_frame_due/_wait_us/_done`, zegar mikrosekundowy):

- **Ruch na Vulkanie** (przewijanie, zoom fokusu, przejścia; `UI_ANIMATING_MOTION`) idzie według **stałego harmonogramu
  o okresie trybu ekranu**: `draw_vk` wybiera tryb 1920×1080 najbliższy 59,94 Hz (przyjmuje ±1 Hz) i zapisuje jego
  `refreshRate` w `DrawVkStats.refresh_mhz`; `ui_render_attach` liczy z niego okres (`ui_render_period_us`: 59,94 Hz → 16 683 µs,
  60,000 Hz → 16 667 µs; nieznany → `UI_RENDER_VK_PERIOD_US` = 16 683 µs). Kolejna klatka w `due_us += okres`; spóźniona klatka
  nie przesuwa siatki, spóźniona o cały okres (lub pierwsza) zakotwicza ją na nowo. Gdy ekran naprawdę ma częstotliwość trybu,
  pętla produkuje tyle klatek, ile ekran pokazuje, a kolejka FIFO trzyma najwyżej jedną klatkę naprzód (opóźnienie 1–2 vblanki).
- **Pełna kolejka**: płot klatki czeka na GPU, nie na flip, więc `draw_vk` mierzy czas `vkAcquireNextImageKHR`
  (`DrawVkStats.last_acquire_us`). Akwizycja ≥ 2 ms (`UI_RENDER_QUEUE_WAIT_US`) = wszystkie obrazy poza wyświetlanym w kolejce
  (ekran wolniejszy niż harmonogram: dryf zegarów). Widać to dopiero przy (obrazy − 1) klatkach w kolejce, więc **granica
  opóźnienia to (obrazy − 1) vblanków** (3 obrazy: 2, czyli ≤ 36 ms przy 59,0 Hz; 5 obrazów: 4, w modelu ≤ 70 ms). Po wykryciu
  harmonogram pomija po jednym miejscu w kolejnych `ui_render_drain_slots` = max(obrazy − 2, 1) klatkach, co opróżnia kolejkę
  do jednej klatki bez pustego vblanku (5 obrazów przy 59,0 Hz: opóźnienie średnio 44 ms zamiast ~49 ms). Wgrywanie tekstur ani
  długie nagrywanie listy nie liczą się jako pełna kolejka. Węższa granica przy 5 obrazach wymagałaby licznika vblanków/flipów
  (np. `VK_KHR_present_wait`, `vkGetSwapchainCounterEXT`) — dopiero gdy próba P1 pokaże więcej niż 3 obrazy.
- **Pojedyncze wejście po bezczynności**: najwcześniej okres po poprzedniej klatce. **Animacje „w tle”** (kursor, spinner, pasek
  nieokreślony; `UI_ANIMATING_AMBIENT`) — co 32 ms jak dotąd. Ponowienie (`EAGAIN`) — odstępy 4…64 ms jak dotąd.
- **Build CPU bez zmian**: CPU, `VULKAN_CPU` i stare ekrany rysują co 32 ms (te same progi, tylko w µs); przejścia na CPU są
  wyłączone. Test wydajności `test_ui_screens` (20 000 pozycji) bez zmian (stosunek do sceny WP-H 1,03).
- Pad jest odpytywany przed każdą klatką; pętla śpi najwyżej 4 ms (`UI_RENDER_POLL_US`), krócej, gdy klatka wypada wcześniej.

### Pętla UI przy bezczynności i ~31 kl./s w oknach (PEERS O7, 1.4.5)

Pad i klawiatura są odpytywane w każdej iteracji (w bezczynności co około 4 ms). Gdy pad zgłasza przycisk lub wychylenie
drążka, albo klawiatura zgłasza zdarzenie, `video_ps5.c` synchronizuje model przed obsługą wejścia. Nawigacja dostaje z tej
migawki liczbę pozycji i aktualne wiersze menu. Jeżeli pozycja nadal istnieje pod innym indeksem, fokus zostaje na niej.
Jeżeli skrócenie biblioteki przytnie fokus poza pobranym oknem, pętla pobiera nowe okno w tym samym odpytywaniu.
Przed rysowaniem pętla ponownie wyznacza żądanie widoku. `UI_SYNC_DRAW` używa synchronizacji z danej iteracji, jeżeli pasuje
ona do aktualnego żądania, stanu sieci, języka i zmian wykonanych przez most. Po synchronizacji pętla odświeża wiersze i
fokus z modelu używanego do tej samej klatki. Kolejność kroków (pad, bramka, klawiatura, nawigacja, synchronizacja przed
rysowaniem, potwierdzenie klatki) jest w `src/ui_poll.c` i ma test na hoście (`tests/test_ui_poll.py`).

| Źródło stanu | Kiedy pętla odświeża model lub klatkę |
| --- | --- |
| Zmiany w wątku UI | Pierwsza synchronizacja, nowe `UiViewRequest` (okno biblioteki, szczegóły, nośniki, aktualizacje gier, CDN), generacja i18n, intencje, tekst edytora, komunikaty, zmiana widoku lub renderera. |
| Sieć i konta | Zmiana rewizji lub licznika ponowień Steam. Każda iteracja podczas logowania, wylogowania i synchronizacji biblioteki. Oczekiwanie na kod Epic i stronę LAN GOG liczy się również w fazie `IDLE`. „Graj” sprawdza jeszcze raz opublikowaną sesję Epic przy przyjęciu. |
| Pobieranie i instalacja | Aktywny lub zatrzymywany wpis kolejki, odliczanie ponowienia, skan instalacji i nośników, instalatory offline, opcje i lista DLC, zapytanie o rozmiar Steam. Migawka menedżera obejmuje sprawdzanie aktualizacji i testy CDN również poza ich ekranami. |
| Cloud, start gry, runtime i aplikacja | Synchronizacja Cloud, wysyłka po sesji, późniejsze ponowienia oczekujących wysyłek, przygotowanie i start gry, sprawdzenie, pobranie lub naprawa runtime’u oraz sprawdzenie, instalacja lub wycofanie aktualizacji aplikacji. |
| Dane gier i okładki | Skan biblioteki lokalnej, wyszukiwanie i dopasowanie metadanych, opisy krótkie i pełne, czyszczenie danych i cache, pobieranie zbiorcze okładek, lista i podglądy w selektorze, zapis i przywrócenie okładki. Zwykłe i duże okładki, stan ustawień oraz kod QR zgłoszenia są sprawdzane osobno w każdej iteracji. |
| Wątek mostu | Zlecone lub trwające zadanie oraz wynik od ostatniej synchronizacji. Obejmuje ulubione i preferencje, ustawienia języka, nośniki, nazwy i profile gier, edytor profilu, pliki i języki gry, presety, kafelki Home, klucz SteamGridDB, „Resetuj Windows” oraz przygotowanie, odzyskanie wyniku i prace porządkowe startu gry. |
| Terminy i zegar | Wygaśnięcie powiadomienia i paska końca zadania runtime’u, okresowy odczyt nośników w oknie instalacji, terminy pierwszego sprawdzenia systemu i ponowień, nazwa w wyniku sesji. Zmiana sekundy zegara ściennego odświeża widoczne odliczania QR Steam, Epic i GOG. |
| Animacje i pozostałe zmiany asynchroniczne | Animacje ruchu i tła budzą klatki zgodnie z harmonogramem renderera. Zmiany bez rewizji lub jeszcze niewidoczne w migawce trafiają do modelu przy odczycie rezerwowym po 16 ms, sprawdzanym przy każdym odpytywaniu. |

Wynik ręcznego Cloud trafia do powiadomienia przed ponownym użyciem miejsca na stan Cloud przez ponowienie lub start gry.
Jeżeli operacja nadal trwała przy odczycie, następna próba może użyć miejsca dopiero po odczytaniu wyniku. Ponowienie po
odczycie wyniku może ruszyć od razu. Jego zakończenie ma własne powiadomienie, nawet gdy oba odczytane wyniki to błąd.
Pętla potwierdza pokazanie wyniku po każdej pokazanej klatce, także z błędem listy rysowania. Gdy renderer nie zgłosi
żadnej, most sam zwalnia blokadę po `UI_NOTICE_MS`, więc kolejne powiadomienia i Cloud nie mogą utknąć.

| Pomiar na hoście (katalog 20 000 pozycji, okno 64) | Przed | Po |
| --- | --- | --- |
| Synchronizacje w symulowanej sekundzie bezczynności (250 iteracji) | 250 | 62 |
| Synchronizacje z animacją w tle co 32 ms | 250 | 62 |
| Synchronizacje w teście trwającego pobierania runtime’u (1,5 s) | 375 | 375 |

`idle_cost` mierzy średnio około 6 µs na synchronizację modelu bez zmian i 1,5 µs na iterację z bramką (host,
`-O2`). `sync_review` daje 41 identycznych klatek postępu pobierania runtime’u (czas i wartość, pierwsza po 20 ms).
W wariancie bez sygnału aktywności zmiana próbkowana rezerwowo była narysowana do 12 ms później. Kod `ui.renderer` 27
zapisuje liczbę synchronizacji co około 5 s. Kod 28 zapisuje czas CPU wątku UI w µs, gdy system udostępnia ten pomiar.

Testy hosta O7 objęły reakcję na wejście po bezczynności, postęp pobierania runtime’u i ponowienie ręcznej synchronizacji
Cloud. Próby na PS5 mają sprawdzić te zachowania i zmierzyć czas CPU wątku UI podczas bezczynności.

Animacja w tle w oknie Cloud lub instalacji używa odstępu 32 ms (`UI_RENDER_CPU_FRAME_MS`). Kod 18 mierzy odstępy
ciągłego rysowania (p50 około 32,1 ms), a kod 24 uwzględnia także klatki wywołane zmianą postępu bajtów. W obserwowanym
oknie dawało to 31,7–41,5 kl./s. Ruch na Vulkanie nadal używa okresu wyświetlacza.

### Przejścia ekranów

`ui_screen_draw` zapamiętuje ostatnio narysowany widok (`UiViewState.shown_view/shown_parent`); zmiana widoku rozpoczyna przejście
w chwili pierwszej klatki nowego widoku (`UiFrameInput.now` — czas wstrzykiwany, więc testy są deterministyczne):

| Zmiana | Przejście | Czas |
| --- | --- | --- |
| nowy ekran (Start → Biblioteka, Biblioteka → szczegóły, powrót) | krycie 0,35 → 1 i przesunięcie 24 → 0 px w górę | `UI_TRANSITION_SCREEN_MS` = 180 ms |
| otwarcie nakładki (menu, okno pytania, Cloud, klawisze) | krycie 0 → 1 (z przyciemnieniem) i 16 → 0 px, rodzic pod spodem bez zmian | `UI_TRANSITION_OVERLAY_MS` = 140 ms |
| zamknięcie nakładki (powrót do widoku pod nią) | bez przejścia (rodzic był widoczny cały czas) | — |

Krzywa: sześcienna ease-out (`ui_ease_out`, ta sama co przewijanie). Przesunięcia w całych pikselach (glify lądują na całych
pikselach), **bez skalowania** (ostry tekst na obu backendach). Przejście zgłasza `UI_ANIMATING_MOTION`, więc na Vulkanie idzie
w 60 kl./s; na końcu obraz jest bit w bit taki sam jak bez przejścia. Włącza je tylko `UiFrameInput.transitions`
(`video_ps5.c`: backend `UI_BACKEND_VULKAN`); build CPU i tryb `VULKAN_CPU` przełączają widoki natychmiast jak dotąd (pełna klatka
rastra CPU to 20–30 ms, przejście dałoby 5–6 klatek i opóźniło reakcję). Złote obrazy: `transition-library`, `transition-details`,
`transition-context`, `transition-confirm` (środek przejścia, raster CPU tej samej listy).

### Budżet pamięci GPU

| Zasób | Limit | Przy braku pamięci |
| --- | --- | --- |
| Tekstury (okładki, tła) | 1/32 wolnej pamięci direct w granicach 32–96 MiB (64 MiB gdy nieznana), maks. 1024 tekstur; LRU bez tekstur 2 klatek w locie | OOM sterownika: budżet → połowa bajtów w pamięci podręcznej (≥ 8 MiB), zwolnienie LRU, jedna ponowna próba; potem 30 klatek bez nowych tekstur; po 600 klatkach bez OOM budżet ×2 do wartości startowej; obraz pominięty = brak tekstury (jak w `draw_cpu`), nigdy błąd klatki |
| Staging tekstur | `DRAW_VK_UPLOAD_LIMIT` 8 MiB na slot (2 sloty) | większy obraz pominięty |
| Instancje | `max_instances` × 96 B na slot (domyślnie 8192 = 768 KiB) | nadmiar obcięty i policzony (`dropped_instances`, kod 10) |
| Swapchain | FIFO, `max(minImageCount, 3)` obrazów 1080p (na PS5 niepotwierdzone — kod 26 w próbie P1; sonda 59 kod 48) | — |
| Struktury hosta | `memory_budget` (atlas 2 MiB, 2 listy 1,6 MiB, tablice `draw_vk` ≈ 200 KiB) | błąd tworzenia → renderer CPU |

`draw_vk_shutdown` zwalnia wszystko (fałszywy sterownik: 0 żywych obiektów i bajtów; `memory_budget` wraca do 0 — testy `oom`,
`gpu_memory`, wszystkie scenariusze `draw_vk_harness`).

### Pomiar klatek i pamięci (diagnostyka)

`ui.renderer` (`result` = kod, `error` = wartość; same agregaty, bez danych użytkownika), co ≥ 5 s przy rysowaniu:

| Kod | `error` | Oczekiwane na `--gpu` przy przewijaniu |
| --- | --- | --- |
| 16 | klatki narysowane w oknie | ~300 w 5 s ciągłego ruchu |
| 18 | `PPPQQQMMM`: p50 i p95 odstępu prezentacji w 0,1 ms, najdłuższy w ms (tylko odstępy ciągłego rysowania) | `167167017` (p95 ≤ 175 = 17,5 ms) |
| 19 | `RRIIIPPPT`: p95 nagrania listy (0,1 ms), maks. instancji/10, maks. przebiegów, brakujące tekstury | R ≤ 20 (2 ms), T = 0 |
| 24 | `RRRRLLLWW`: kl./s × 100 ciągłego rysowania, odstępy > 25 ms (vblank bez nowej klatki; odstęp po celowo pominiętym miejscu harmonogramu liczy się dopiero powyżej 25 ms + okres), akwizycje z pełną kolejką | R ≥ 5900, L ≤ 3 (≤ 1 %), W małe |
| 26 | `HHHHHII` (raz, przy `ui_render_attach`): częstotliwość wybranego trybu w 0,01 Hz, liczba obrazów swapchainu | `599403` (59,94 Hz, 3 obrazy) |
| 25 | `BBBTTTDDD`: budżet tekstur, bajty tekstur, cała pamięć `draw_vk` (MiB; tylko przy zmianie) | B 32–96, D stabilne po kilku minutach |
| 13 | ujemne: nowy budżet tekstur po OOM (MiB) | brak |

Na buildzie CPU kod 24 pokaże ~3125 (32 ms), a L = wszystkie odstępy (> 25 ms) — to oczekiwane. L widzi tylko odstępy
prezentacji: powtórzenie klatki przez ekran szybszy niż tryb (którego harmonogram nie zna) w L się nie pojawi — stąd kod 26.

### Próby PS5 (rano, z użytkownikiem)

Build: `python3 scripts/native_app.py build --gpu --log-host <Mac>` → `update --gpu --host <PS5>` (aktualizator ~33 MB przez
pldmgr, potwierdzony w 59); logi `make capture` (UDP :9022). Powrót: `update` buildem CPU (bez `--gpu`) albo „Renderer: Procesor
(CPU)” w Ustawieniach + restart.

| # | Kontrola | Zaliczenie |
| --- | --- | --- |
| P1 | Start kafelka | `ui.renderer 1`, brak czarnego ekranu; zapisać kod 26 (tryb i liczba obrazów swapchainu, por. sonda 59 kod 48 = liczba obrazów): `599403` oczekiwane, inna częstotliwość lub > 3 obrazy → odnotować (granica opóźnienia = obrazy − 1 vblanków) |
| P2 | Biblioteka: krzyżak przytrzymany 10 s (przewijanie siatki) | kod 18: QQQ ≤ 175, MMM ≤ 34; kod 24: RRRR ≥ 5900, LLL ≤ 3; wizualnie płynnie |
| P3 | Każdy ekran: Start/karuzela, szczegóły (Informacje/Opis), wyszukiwanie, pobieranie, Ustawienia, Konta, QR Steam/Epic/GOG, „Profil gry” i „Sterowanie”, okno Cloud, ekran uruchamiania | poprawny obraz (polskie znaki, okładki, zaokrąglenia); przy ruchu kody 18/24 jak w P2 |
| P4 | Przejścia: Start → Biblioteka → szczegóły → menu (□) → okno pytania → wstecz | płynne przenikanie z przesunięciem, bez migotania i „pustej” klatki; zamknięcie nakładki natychmiastowe |
| P5 | 5 min przewijania dużej biblioteki | kod 25: D bez wzrostu > 10 MiB między 2. a 5. minutą; kod 19 T = 0 przy stałym widoku; brak kodu 13 |
| P6 | „Renderer: Procesor (CPU)” → restart | `ui.renderer 3 error 2`, zachowanie jak build CPU (przejścia wyłączone, kod 24 ≈ 3125) |
| P7 | Gra start → wyjście → ponowny start aplikacji | kafelek startuje, VideoOut przejęty ponownie (`ui.renderer 1`) |
| P8 | Build CPU (domyślny) po powrocie | bez zmian względem `14d66c40c5c0` (przejść brak, kod 18 ≈ 330) |

Odznaczenie 60 w `PROGRESS.md`: P1–P7 zaliczone z dowodem (build, data, wartości kodów 18/24/25).

## Decyzje (WP-I)

- Ubuntu 24.04 arm64 zamiast Arch amd64: natywna szybkość na Macu, pakiety LLVM 18/libclc/translator
  dostępne; wersja kompilatora archiwum = nasza (18). Zapisane w `PROVENANCE.txt`/`packages.txt`.
- Własny skrypt kontenera zamiast uruchamiania `build-radv.sh` upstream: przypięcia pochodzą wyłącznie
  z naszego locka (upstream przypina inny commit SDK forka).
- Fork SDK `611893fc` (wybór raportu) — tylko do budowy archiwum i `libps5platform.a`; nasze obiekty
  pozostają na SDK v0.44.
- Lock RADV w `third_party/radv/UPSTREAM.json` (nie w `toolchain.lock.json`, który nie należy do WP-I;
  integrator może przenieść wpis).
- glslang budowany na Macu z przypiętego źródła (14.0.0 = wersja w obrazie), bez CMake i bez
  uruchamiania skryptów z archiwum; tablice SPIR-V są w repozytorium, build ich nie generuje.
- Brak sanitizerów w teście lavapipe (obraz nie ma `libclang-rt-18-dev`); ASan/UBSan pokrywa harness
  z fałszywym sterownikiem na hoście.
- Cache shaderów RADV wyłączony (2 shadery, autotest na starcie i tak je kompiluje).

## Odbiór pozycji 60 (2026-11-01)

Próby PS5 G1–G5 zaliczone na buildzie `9e2b6b94551e` (59,9 kl./s przy nawigacji, p95 16,9 ms, 59,94 Hz / 3 obrazy). Od tego dnia `scripts/native_app.py build|update|install` buduje domyślnie wariant GPU; `--cpu` — wariant zapasowy bez Vulkan. Obserwacja do zbadania: przy pracy w tle (Cloud, instalacja) okna ~31 kl./s. Szczegóły: `PROGRESS.md` pozycja 60. Wyjaśnione 2026-12-15 (1.4.4): to taktowanie animacji „w tle” co 32 ms — sekcja „Pętla UI przy bezczynności i ~31 kl./s w oknach”.
