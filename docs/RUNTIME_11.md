# Runtime `0.2.0-ps5steam.11` — nakładka „gra nie pokazuje obrazu”, zrzut wątków i zapytania okluzji (Beyond: Two Souls)

[English version](en/RUNTIME_11.md)

Stan: 2026-11-01, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.10`
([RUNTIME_10.md](RUNTIME_10.md)). Kontrakt aplikacja ↔ runtime **bez zmian**: nie ma nowej możliwości w manifeście,
aplikacja nic nowego nie pisze, a nowe linie logu są tylko dodatkowe. Wycofanie do `.10` opisuje §6.

| Łatka forka | Co | Moduł |
| --- | --- | --- |
| 0033 | nakładka na ekranie po 10 s bez klatki; linie `stall`; zrzut wątków po 20 s | `eboot.bin` |
| 0034 = łatka Wine **0995** | `__wine_ps5_thread_dump`: gdzie jest każdy wątek Wine | `ntdll.prx` |
| 0035 = łatka Wine **0996** | zapytania okluzji, które nigdy się nie kończą (**kandydat na poprawkę Beyond, włączony domyślnie**) | `win32u.prx` |

Autor wszystkich trzech łatek: sysophelper. Seria Wine ma teraz **106** łatek (104 z `.10` + 0995 + 0996).

## 1. Nakładka (część A, 0033)

Zgłoszenie: „gra nie daje znaku życia, skąd użytkownik ma wiedzieć, że trzeba czekać, zanim się zirytuje”.

**Co liczy się jako klatka.** Tytuł uznaje za klatkę dwa zdarzenia:
- ramkę GDI, którą gra oddała przez `present_sink` (licznik `frames_put` w linii `alive`);
- prezentację swapchainu Vulkan (DXVK/VKD3D).

Klatek swapchainu tytuł nie widzi bezpośrednio, bo idą przez WSI VideoOut w RADV. Sprawdziłem więc w kodzie RADV
wydania (`libvulkan.prx`, deasemblacja), co oznacza `pw_videoout_idle()`. Zwraca 1, gdy jednocześnie:
- wyjście jest otwarte;
- kolejka prezentacji jest pusta;
- od ostatniego flipu swapchainu minęło ≥ **150 ms** (`0x8f0d180` ns).

Znacznik czasu zapisuje tylko wątek prezentera swapchainu. Własne flipy tytułu (`pw_videoout_show_tiled`) go nie zmieniają.
Dlatego `!idle()` oznacza, że gra prezentuje, a nakładka tytułu nie maskuje zawieszenia.

**Rodzaje przestoju** (`native/pw_stall.c`, testy `tests/test_pw_stall.c`):

| Rodzaj | Kiedy | Co widać | Kiedy znika |
| --- | --- | --- | --- |
| `first` | ≥ 10 s od startu, a gra jeszcze nic nie pokazała (reguła spinnera ładowania) | Pod spinnerem: „**Przygotowywanie gry… M:SS**” (czas od startu) i „(pierwsze uruchomienie może potrwać kilka minut)” | Przy pierwszej treści |
| `frozen` | Swapchain już prezentował, a od ≥ 10 s nie ma ani prezentacji, ani ramki GDI | Czarny ekran z „**Gra nie odpowiada od M:SS**” (czas od ostatniej klatki), rysowany co 250 ms przez WSI RADV, gdy jest bezczynne | Przy pierwszym flipie swapchainu, który nakrywa obraz |

- W obu przypadkach jest też linia „**Options + Create (1 s) — zamknij grę**”.
- Gra wyłącznie GDI odświeża tylko to, co się zmieniło. Nieruchomy ekran jest u niej normalny, więc nigdy nie dostaje
  stanu `frozen`.
- Gdy gra wyświetla obraz, zachowanie się nie zmienia: nakładka powstaje tylko wtedy, gdy przez 10 s nie było żadnej klatki.

**Sposób rysowania.** Nakładka używa tych samych dróg co spinner ładowania z wydania (VideoOut tytułu przed przekazaniem
ekranu, potem `pw_videoout_show_tiled`, tylko gdy WSI jest bezczynne). Żadna klatka gry nie jest zastępowana ani zmieniana.
Obraz ma 960×540 i jest skalowany 2× jak spinner. Tekst siedzi na ciemnym pasie pod pierścieniem spinnera.

**Polskie znaki.** Tytuł miał tylko czcionkę 5×7 z wielkimi literami ASCII (`pw_launcher_render.c`). Dodałem więc mały,
własny atlas 5×10 (bez zależności):
- ASCII: wielkie i małe litery, cyfry, `: ( ) + - . , / ? !`;
- **ą ć ę ł ń ó ś ź ż**;
- wielokropek „…” i pauza „—”.

Test sprawdza, że każdy znak tekstu ma własny glif, a nie „?”. Rozmiar `eboot.bin` rośnie o ~10 KB. Importy dynamiczne
tytułu się nie zmieniają.

**Wyłączanie:** `[debug] env = PW_STALL_OVERLAY=0` (linie logu zostają).

**Log:**
```
PW_WINE64 stall watch overlay=<0|1> dump=<0|1> threads=<0|1> after_ms=10000
PW_WINE64 stall start kind=first|frozen after_ms=… overlay=… vk_presenting=… frames_put=… vk_shown=…
PW_WINE64 stall end kind=first|frozen after_ms=…
PW_WINE64 vk presenting=0|1 at_ms=…        (pierwsze 40 zmian: czy swapchain prezentuje)
```

## 2. Zrzut wątków (część B, 0034 = Wine 0995)

Gdy jeden przestój trwa ≥ **20 s**, osobny, odłączony wątek tytułu robi zrzut. Robi to raz na sesję, a drugi zrzut powstaje
**5 s** później, do porównania. Pętla główna dalej czyta pada, więc Options + Create działa.

**Wybrana metoda: sygnał.** Rozważone możliwości:
- `SuspendThread` / `NtGetContextThread` wymagają wywołania z wątku Wine (TEB) i serwera Wine (SIGUSR1 + `wait_suspend`).
  Tytuł nie jest wątkiem Wine, a zawieszenie wątku, który trzyma blokadę, mogłoby zatrzymać grę.
- `ptrace` nie istnieje dla tytułu.
- `sysctl kern.proc` zwraca w `.10` `errno=2`.

Jak działa zrzut:
1. Łatka Wine 0995 eksportuje z `ntdll.prx` funkcję `__wine_ps5_thread_dump`.
2. Funkcja bierze listę wątków Wine (lista TEB). Blokadę `virtual_mutex` tylko **próbuje** wziąć, przez maks. 0,5 s, bo
   zawieszona gra może ją trzymać. Gdy się nie uda, zapisuje `status=1`.
3. Do każdego wątku po kolei wysyła **SIGUSR2**. Wine używał go tylko raz przy starcie, do sprawdzenia ramki sygnału.
4. Handler działa na stosie sygnałowym wątku, przez to samo wejście „raw” co handlery Wine (najpierw ustawia FS hosta).
   Tylko kopiuje:
   - przerwany `rip` i `rsp`;
   - `pc` po stronie Windows: w wywołaniu systemowym jest to `rip` ramki syscall, czyli miejsce, z którego kod Windows
     wołał Wine;
   - do 192 słów stosu Windows między `rsp` a `StackBase` z TEB;
   - czas CPU wątku (`clock_gettime(CLOCK_THREAD_CPUTIME_ID)`).
5. Handler nie bierze blokad i nic w wątku nie zmienia.
6. SIGUSR2 jest w `server_block_set`, więc wątek w środku wywołania serwera odpowie po jego zakończeniu albo wcale (czekamy
   20 ms na wątek). Wtedy wpisujemy `at=none`.
7. Przerwane wywołania systemowe: Wine obsługuje `EINTR` (`server.c`, `sync.c`), tak jak przy SIGUSR1.

Nazywanie kodu:
- Moduł to widok `SEC_IMAGE`, w którym leży adres, z nazwą z katalogu eksportów, np. `d3d11.dll+0x1234`. Obraz bez nazwy
  ma postać `0x140000000+0x7c45e` (tak wygląda exe gry).
- Ramki to do 6 adresów powrotu ze skopiowanego stosu. Każdy musi stać za instrukcją `call` w wykonywalnych stronach obrazu.
  Stosu nie przechodzimy po RBP ani przez `.pdata`, bo kod MSVC x64 rzadko ma ramki RBP. `RtlVirtualUnwind` działa po
  stronie PE, a nie w wątku tytułu.
- Bazy obrazów odpowiadają liniom `trace:loaddll … at 0000…` w tym samym logu.

**Wyłączanie:** `[debug] env = PW_STALL_DUMP=0`.

**Log:**
```
PW_WINE64 stall threads n=<zapytane> total=<wątki Wine> answered=<n> round=1|2 status=<0 ok|1 lista zajęta|2 brak SIGUSR2|3 obrazy zajęte>
PW_WINE64 stall thread tid=00d4 cpu_ms=<łącznie> dcpu_ms=<od rundy 1|-> at=win|syscall|handler|none pc=<obraz>+0x<rva> [rip=0x<host>] frames=<obraz>+0x<rva>,…
PW_WINE64 stall image base=0x… size=0x… name=<nazwa eksportu|->
```
- `dcpu_ms` w rundzie 2 pokazuje, które wątki się kręcą: przy pełnym obciążeniu rdzenia ok. 5000 na 5 s.
- Gdy `ntdll.prx` nie ma funkcji (np. wycofanie samego `ntdll`), log ma `threads=0` w linii `stall watch` i nie ma zrzutu.

## 3. Beyond: Two Souls — analiza statyczna (bez konsoli)

Materiały:
- logi `logs/beyond/run2-session-5.log` i `session-4.log`;
- `BeyondTwoSouls_Steam.exe` (SteamStub 3.1) zdjęty harnessem z bieżącego `src/steamstub.c` (stary `ssh` odrzucał 3.1),
  deasemblowany przez `llvm-objdump`;
- źródła DXVK v2.6.2 i Mesy PS5 (wolumen `ps5steam-radv-work`, `PS5_Mesa` `1ba9874f`).

Adresy podaję przy bazie obrazu `0x140000000`.

**Obraz z logu.** W `.10` linia `alive` ma `vk_shown` = 21 i `frames_put` = 6. Obie to klatki **tytułu** (spinner) i ramki
GDI. Klatek swapchainu linia `alive` nie liczy. Wiadomo jeszcze, że:
- `loading done by=vulkan` po 3,3 s oznacza, że swapchain DXVK prezentował nieprzerwanie ≥ 1 s;
- potem `cpu_ms` rośnie o ~2,9 s/s, dźwięk gra (`audible` rośnie), a `faults` stoi na 196.

**Fakty z kodu gry:**

1. **Zapytania okluzji — jedyna pętla „do skutku”.**
   - Gra tworzy 4 zestawy po 512 zapytań `D3D11_QUERY_OCCLUSION` (`0x140c7fb19…`).
   - Po każdym `Present` (`0x140cbc460`) odczytuje najstarszy zestaw (`0x140c7c380`).
   - Pętla w `0x140c7c420`:
     `GetData(..., 8, flags = DONOTFLUSH gdy bajt this+0xc6)` → `cmp eax, 1` (S_FALSE) → skok z powrotem.
   - Pętla nie ma limitu, `Sleep` ani `pause`. To jedyna pętla `GetData` do `S_OK` w exe. Znaczniki czasu i statystyki
     potoku nie zapętlają się.
   - W DXVK 2.6.2 `GetData` ignoruje `DONOTFLUSH` (przy S_FALSE robi `ConsiderFlush`). Zapytanie zostaje S_FALSE, dopóki
     `vkGetQueryPoolResults` zwraca `VK_NOT_READY`.
   - RADV (`radv_query.c`) zgłasza okluzję jako dostępną dopiero wtedy, gdy **każde** RB z `enabled_rb_mask` ma ustawiony
     bit 63 w początku i końcu.
   - Winsys PS5 zakłada `enabled_rb_pipes_mask = 0xffff`, `num_rb_pipes = 16` „tymczasowo, do S6” (`radv_ps5_winsys.c`).
   - Wniosek: jedno nigdy niezapisane gniazdo albo zgłoszenie GPU, które się nie kończy, daje nieskończone kręcenie wątku
     renderującego przy działającym dźwięku. Dokładnie to widać.
2. **`libScePad.dll`**:
   - Importy: `scePadInit`, `scePadOpen`, `scePadReadState`, `scePadSetVibration`, `scePadResetOrientation`, `scePadClose`.
   - `scePadInit` (`0x140bffde2`): wynik jest ignorowany.
   - `scePadOpen(1..4, 0, 0, 0)` wywoływane jest raz na pad (`0x140c08f23`), bez ponawiania. Uchwyt jest zapamiętany tylko
     przy wyniku > 0.
   - `scePadReadState` co klatkę (`0x140c08f8c`): każdy błąd oznacza „pad odłączony”.
   - **Nie ma pętli oczekiwania na urządzenie ani `Sleep`.**
   - `libpad.dll` (importy po numerach 1, 2, 3, 7, 17, 18, 19) to osobna, równoległa ścieżka (XInput/DirectInput).
   - Eksportów `libScePad.dll` nie znamy, bo pliku nie mamy. Exe używa tylko 6 funkcji wymienionych wyżej.
3. **`amd_ags_x64.dll`**:
   - Importy: `agsInit`, `agsDeInit`, `agsDriverExtensionsDX11_Init` / `_DeInit` / `_SetDepthBounds`.
   - Każde z nich jest wywoływane raz, a wynik ustawia tylko flagi. Pętli nie ma.
4. **DXGI:**
   - Gra używa `CreateSwapChainForHwnd`: FLIP_SEQUENTIAL, 3 bufory, **Flags = 0**.
   - **Nie** używa `IDXGISwapChain2`, `GetFrameLatencyWaitableObject` ani `SetMaximumFrameLatency`. IID `IDXGISwapChain2`
     nie występuje w pliku.
   - Obiekt opóźnienia klatek nie gra więc roli.
5. **Wątki gry:**
   - 11 robotników czeka na `WaitForSingleObject(INFINITE)`.
   - Oczekiwania zadań to `SwitchToThread` w pętli, a spinlocki to `lock cmpxchg` + `Sleep(0)`.
   - W całym exe jest jedna instrukcja `pause`.
6. **`fault_top pc=0x1406750e8`** to `__chkstk` (`0x1406750b0`), `movb $0,(%r11)`. Sonda stosu dotyka kolejnych stron poniżej
   `StackLimit`, czyli strony ochronne stosów wątków:
   - `vprot=0x23` oznacza R|W|COMMITTED;
   - strona hosta 16 KiB ma `GUARD` (`host_vprot=0x33`).

   Błędy są rozwiązane (`result=1`), a ich liczba stoi na 196 przez całe zawieszenie. **Nie są przyczyną.**
7. **Bink:** `BinkDoFrameAsyncWait` blokuje, a nie kręci się. Dźwięk Bink idzie przez XAudio2, co zgadza się z „dźwięk gra”.
8. **W sieci:**
   - Proton [#4372](https://github.com/ValveSoftware/Proton/issues/4372) (Beyond, zgłosił minionprocyk): trzaski i
     zawieszenie przy wyjściu, naprawione w Protonie 6.3-7/7.0-4.
     - Pojawia się tam obejście `WINEDLLOVERRIDES="xaudio2_7=n,b"` (SimpliFly03). Nie dotyczy naszego objawu.
   - ProtonDB: Platinum.
   - Detroit (ten sam silnik): [#4003](https://github.com/ValveSoftware/Proton/issues/4003) mówi o zawieszeniach GPU RADV na
     Navi10 w 2020 r.
     - Profil Mesy „Quantic Dream Engine” w drirc dotyczy silnika Vulkan Detroit, nie Beyond (DX11).
   - Zgłoszeń o zawieszeniu przez libScePad albo okluzję nie znalazłem.

**Hipotezy (to nie są fakty), od najbardziej prawdopodobnej:**
1. Zapytania okluzji nigdy nie stają się dostępne na RADV PS5, przez maskę RB albo przez zapis ZPASS_DONE, który nie trafia
   do wszystkich 16 gniazd. Gra kręci się wtedy w `0x140c7c420`.
   - Słabość tej hipotezy: według `radv_ps5_winsys.c` pomiar „pełnoekranowa okluzja = 1/16 próbek” został odczytany.
     Zapytanie było więc wtedy dostępne, ale nie wiemy, z jakimi flagami je czytano.
2. Zgłoszenie GPU, które się nie kończy (zawieszenie GPU albo WSI): każde zapytanie zostaje oczekujące, a objaw jest ten sam.
   Poprawka z §4 odblokuje wtedy CPU, ale klatki nie wrócą.
3. Oczekiwanie systemu zadań na zablokowanego robotnika. Mało prawdopodobne, bo robotnicy blokują się na zdarzeniach.
4. Pad (`libScePad`) albo AGS. Bardzo mało prawdopodobne: nie ma tam pętli, a każdy wynik jest tolerowany.

Zrzut z §2 rozstrzygnie między nimi:
- przy (1)/(2) wątek z `dcpu_ms` ≈ 5000 ma `pc` albo `frames` w `0x140000000+0xc7c4xx` i/lub w `d3d11.dll`;
- przy (3) kręcą się wątki z `SwitchToThread`.

## 4. Kandydaci na poprawkę — kroki próby (od najbardziej prawdopodobnego)

Każdego włącza się albo wyłącza w profilu gry (`[debug] env = …`, do 5 linii), bez przebudowy. Profil Beyond to
`steam-960990` w bibliotece tytułu pod `/data/prospero-win`. Linie `[debug]` wpisuje się ręcznie, tak jak przy `.10`.

| # | Linia w profilu | Co robi | Co ma się zmienić w logu |
| --- | --- | --- | --- |
| K1 | *(nic — domyślnie włączone)* | 0996: pula okluzji, która przez **500 ms** nie dała pełnego wyniku i jest odpytywana bez `WAIT`, odczytuje niegotowe zapytania z `VK_QUERY_RESULT_PARTIAL_BIT` (próbki RB, które zapisały) i zgłasza je jako dostępne. Trwa to do pierwszego pełnego wyniku. | `WINESERVER wine-ps5: occlusion queries watched timeout_ms=500` przy pierwszej puli. Gdy obejście działa: `… occlusion queries partial=1/2/4/8… not_ready=…` (potęgi 2) i dalej `vk presenting=1`, `stall end kind=frozen`, gra idzie dalej. |
| K2 | `env = PW_VK_OCCLUSION_TIMEOUT_MS=100` | Krótszy próg (mniej przycięć, gdy gra często na to trafia). | Jak K1, `timeout_ms=100`. |
| K3 | `env = PW_VK_OCCLUSION_TIMEOUT_MS=0` | Wyłącza 0996 (stan `.10`), do porównania. | `occlusion queries not watched`. Przy hipotezie 1: zawieszenie wraca, a zrzut pokazuje `0x140000000+0xc7c4…`. |
| K4 | `[input] mode = xinput` zamiast `dualsense` (linia `[input]`, nie `[debug]`) | DualSense nie jest widoczny jako HID, więc `libScePad` nie znajduje pada, a gra używa `libpad`/XInput. Słaby kandydat (brak pętli w kodzie), ale tani. | `dualsense=0` w linii `display`, brak `xinput: the controller is a DualSense`. |
| K5 | `env = PW_STALL_DUMP=0` / `PW_STALL_OVERLAY=0` | Tylko gdyby zrzut albo nakładka przeszkadzały. | `stall watch overlay=0` / `dump=0`. |

Odrzucone, z uzasadnieniem:
- **Obiekt opóźnienia DXGI** (`dxgi.maxFrameLatency`, `DXVK_CONFIG`): gra go nie używa, a DXVK sygnalizuje go samo, bez
  udziału naszego ujścia.
- **„Flush” zapytań w DXVK:** `GetData` w DXVK 2.6.2 i tak robi `ConsiderFlush`.
- **Pusty `amd_ags_x64.dll`:** gra niczego na AGS nie powtarza. Wyłączenie DLL (`=d`) zepsułoby import statyczny i exe by
  się nie załadował.

**Dlaczego K1 jest włączony domyślnie:**
- Działa tylko w jednej sytuacji: pula okluzji przez pół sekundy nie oddała żadnego pełnego wyniku, a gra mimo to ją
  odpytuje. Bez obejścia gra w takiej sytuacji kręci się w nieskończoność.
- Pula, która kończy zapytania (każda inna gra, każda zdrowa klatka), nigdy tam nie trafia. Licznik `partial` w logu pokaże
  każde użycie.
- Ryzyko to chwilowo zaniżony wynik okluzji, gdy GPU naprawdę spóźnia się o > 500 ms. Skutkiem byłoby np. mignięcie flary.

## 5. Artefakty i sumy (2026-11-01)

| Łatka forka | SHA-256 |
| --- | --- |
| `0033-ps5steam-a-game-that-shows-nothing-says-so-on-the-sc.patch` | `892a9495b241abb91b9c1f8d9bc6629efdaa5e35494eef6551bb9c76d0f978ff` |
| `0034-ps5steam-where-each-Wine-thread-is-for-a-stalled-gam.patch` | `4c68dfed6aece28754edc8df4d30a8393bfc91491cdc4a974cddb718c7ac859b` |
| `0035-ps5steam-occlusion-queries-that-never-complete-Wine-.patch` | `a3020f3ebbe46445289349b486a898c29dec708629ae8e7af850e050829abf4d` |

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `d150922a0ccd1a523c9a2c64e4ed9135e94f0c657bbf9a790579f342267a26b5` | 184 329 B, build id `37053eb832786ad57f6d2e2f11183b3d9236b6af` (`.10`: `91e1eb74…c033`); importy dynamiczne jak w `.10` |
| `x86_64-unix/ntdll.prx` | `477aa2c37368100e9a2237c6395e0aa6f662b9b7e8ed4aaf51eb0288c34fbf05` | 0995 |
| `x86_64-unix/win32u.prx` | `13f8a40af3422558134977d8976edbddea5769fbad544202ad88c2336a56d48a` | 0996 |
| pozostałe moduły Wine (35) | jak w `.10` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.11.zip` | `004413caf2f4b889018dcce641b9ba7a8ccd0b53122e987e7278a3c2515e2bd0` | 243 371 273 B (628 963 630 B rozpakowane, 2 357 plików); manifest `20ed957836f5c7e244f886732ab5a83043426a60b0c43557583af4f1b9dd5eae` |
| szablon `ps5steam-template-0.2.0-ps5steam.11.zip` | `35fecb70b8500309d113df4a12d722bf0eca733857c824ef054ef0626d75c335` | 1 918 plików (treść jak `.10`) |
| lock `UPSTREAM-0.2.0-ps5steam.11.json` (w katalogu pakietu) | `4d65c198f8df0baa8a76c0d2c998038318f326b3b9d3714feff5d39cb6cf2733` | |

Seria Wine: 106 łatek, SHA-256 `36298a73f08e6e638e5039ac9d41e543ca4765aad70236968a12fa26193e8b76`.

**Powtarzalność:** po dwie budowy tytułu, `wine-ps5`, `template-overlay` i `package`; sumy w obu budowach identyczne (§7).

**Wycofanie:** artefakty `.10` i starsze są nietknięte. Wejścia budowy `.10` są w
`.toolchain/runtime/archive/0.2.0-ps5steam.10-build/` (`title`, `wine-ps5-patched`).

## 6. Wdrożenie i wycofanie

1. Za zgodą użytkownika, z zamkniętą aplikacją i przez `/usr/bin/python3`:
   - najpierw `make deploy-runtime DEPLOY_ARGS=--dry-run`;
   - potem `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa).

   Wysyłane są `eboot.bin`, `ntdll.prx`, `win32u.prx`, manifest i źródła łatek. Szablon `.11` to nowy katalog.
2. **Wycofanie do `.10`:**
   ```
   /usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.10/UPSTREAM-0.2.0-ps5steam.10.json
   ```
   Najpierw z `--dry-run`. Wycofanie zapisać w `PROGRESS.md`. Linie `PW_STALL_*` i `PW_VK_OCCLUSION_TIMEOUT_MS` w
   profilach są dla `.10` nieszkodliwe (nieznane zmienne).
3. Do porównania bez wycofania wystarczą przełączniki: K3 (`PW_VK_OCCLUSION_TIMEOUT_MS=0`), `PW_STALL_OVERLAY=0` i
   `PW_STALL_DUMP=0`.

## 7. Próby na hoście

- `tests/test_pw_stall.c` (Mac, clang + ASan/UBSan, i w budowie tytułu w Dockerze) sprawdza:
  - stany `first`/`frozen`, początek i koniec;
  - zrzut raz;
  - tekst M:SS;
  - każdy znak tekstu ma własny glif, a zła sekwencja UTF-8 daje „?”;
  - przycinanie;
  - nakładka pod pierścieniem spinnera;
  - linie zrzutu i układ struktury zgodny z 0995 (88/48/7192 B).
- `test_native_contract` (pierwsza wersja z `src/pw_stall.c` z `snprintf` nie przeszła kontraktu rdzenia, więc plik
  przeniesiono do `native/`) i `test_title_identity` przechodzą.
- Budowa Wine PS5: ``wine ps5 patch series passed: 106 patch(es)`, testy dmem/DualSense/sink/display/pad OK; raport PRX bez nierozwiązanych importów (`win32u.prx` importuje teraz dane `__stderrp`, jak `ntdll`, `opengl32`, `winedmo`); `ntdll.prx` eksportuje `__wine_ps5_thread_dump`; dwie budowy — 37 modułów bajt w bajt, zmienione względem `.10` tylko `ntdll.prx` i `win32u.prx``.
- Testy projektu (wyniki w raporcie):
  - `tests.test_runtime11`: lock, autorzy, linie, 0995/0996, test hosta `pw_stall` zbudowany z łatki, dokumenty, artefakty;
  - `tests.test_runtime10` (`.10` jako pin wycofania);
  - `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero`.
- `runtime_deploy.py --dry-run` dla `.11` i z lockiem `.10`.
- Nie da się sprawdzić na hoście (próby PS5):
  - SIGUSR2 i `CLOCK_THREAD_CPUTIME_ID` na konsoli;
  - rzeczywista semantyka `idle()` w trakcie gry;
  - działanie 0996 w Beyond.

## 8. Próby PS5 (jedno pytanie = jedna kontrola)

Beyond: Two Souls (domyślnie K1)
- B1. Czy gra przechodzi dalej niż przy `.10` (logo, menu, obraz trwa)? Czy log ma `occlusion queries partial=…`?
- B2. Jeśli dalej wisi: czy po ~10 s widać „Gra nie odpowiada od 0:1x” i czy log ma `stall start kind=frozen`?
- B3. Po 20 s: przepisać `stall threads … round=1/2` oraz linie wątków z największym `dcpu_ms` (`pc=`, `frames=`) i linie
  `stall image`.
- B4. Czy Options + Create (1 s) zamyka grę przy nakładce?
- B5. Z K3 (`PW_VK_OCCLUSION_TIMEOUT_MS=0`): czy zawieszenie wraca, a zrzut wskazuje `0x140000000+0xc7c4…` (potwierdzenie
  hipotezy 1)?
- B6. Jeśli K1 nie pomaga: K4 (`[input] mode = xinput`).

Nakładka
- N1. Pierwsze uruchomienie gry z długą kompilacją (np. nowa gra DXVK albo Beyond po wyczyszczeniu
  `<dane>/cache/radv`): czy po 10 s pod spinnerem jest „Przygotowywanie gry… 0:10” z rosnącym czasem? Czy polskie znaki są
  czytelne?
- N2. Czy nakładka znika przy pierwszym obrazie gry (`stall end kind=first`)?

Regresja (jak na `.10`)
- R1. GRIP (cały wyścig), Batman: Arkham Origins (gra, wczytanie zapisu), A.D. 2044 (film intro, gra): czy nie ma nakładki
  w trakcie zwykłej gry i czy log nie ma `stall start` poza ekranami ładowania?
- R2. Czy log ma `occlusion queries watched` w grach DX11, ale **bez** `partial=` (pule kończą zapytania)?
- R3. Czy klawiatura/mysz, DualSense i blokada zrzutów działają jak na `.10`?

## 9. Pewność i ryzyka

- **K1 dla Beyond: średnia.**
  - Pętla w grze jest pewna (deasemblacja).
  - Nie wiadomo, czy zapytania nie kończą się przez RB (wtedy K1 pomaga), czy przez zawieszone zgłoszenie GPU (wtedy K1
    tylko zamienia kręcenie się na brak obrazu). Zrzut i K3 to rozstrzygną.
- **K1 dla innych gier: niskie ryzyko.** Działa wyłącznie przy puli bez postępu przez 500 ms.
- **Zrzut:** sygnał przerywa wywołania systemowe (`EINTR`, Wine je ponawia) i trwa ≤ 20 ms na wątek. Robi się raz na sesję
  i tylko po 20 s przestoju. Może jednak trafić w długie, ale zdrowe ładowanie (`kind=first`).
  - Gdyby SIGUSR2 nie dochodził na konsoli: `answered=0` i `at=none`, a gra działa dalej.
  - Gdyby handler zawiódł: wyłączyć przez `PW_STALL_DUMP=0` (próba B3).
- **Nakładka `frozen`:**
  - Gra DX, która ładuje się dłużej niż 10 s bez żadnej prezentacji, pokaże „Gra nie odpowiada” do pierwszej klatki. To
    zamierzone, bo czas rośnie.
  - Gra GDI nigdy nie dostaje `frozen`.
