# Nakładka wydajności i limit klatek (runtime `0.2.0-ps5pcgl.37`)

[English version](en/PERF_OVERLAY.md)

Stan: 2026-12-13, wersja aplikacji 1.4.2 (zadanie T4). Runtime: [RUNTIME_37.md](RUNTIME_37.md) (kontrakt §0), odbiór:
`PERF_OVERLAY_VERIFICATION.md` (niepublikowane). Rozpoznanie: `docs/research/INGAME_OVERLAY.md` §1.2–1.3, §2.1, §4.4
(wariant A — kursor 1 VideoOut, jak HUD PC5).

## 1. Co widzi gracz

- **Opcje runtime gry → „Nakładka wydajności”**: Wyłączona / **Włączona (każde API)** / Rozszerzona.
  - **Włączona** (runtime z możliwością `hud`): tytuł rysuje nakładkę na **drugim sprzętowym kursorze VideoOut**. Wyświetlacz
    składa ją nad obrazem gry, więc działa z każdym API — DXVK (Direct3D 8–11), VKD3D-Proton (Direct3D 12), Zink (OpenGL),
    WineD3D i GDI — i nic nie kosztuje GPU gry. Licznik DXVK (`show_fps`) jest wtedy wyłączony.
  - **Rozszerzona**: jak dotąd HUD DXVK (`DXVK_HUD=fps,frametimes,memory,gpuload`) dla gier rysujących przez DXVK; inne API
    dostają nakładkę z kursora (runtime z `hud`) albo licznik runtime'u (starszy runtime).
  - Runtime bez `hud` (`.36` i starsze): zachowanie bez zmian (licznik DXVK/Mesa).
- **Opcje runtime gry → „Limit klatek”** (tylko runtime z `hud`, wiersz za „Wyjście 120 Hz”): Domyślny (wartość z Ustawień) /
  Bez limitu / 30 kl./s / **40 kl./s — tylko przy włączonym wyjściu 120 Hz tej gry** (od 1.4.4 wartość efektywna: wybór gry albo
  Domyślne z Ustawień, [GAME_PROFILES.md](GAME_PROFILES.md) „Wyjście 120 Hz”) / 60 kl./s.
- **Ustawienia → Domyślne ustawienia gier** (od 1.4.3 grupa Ustawień): „Limit klatek (domyślny)” (Bez limitu / 30 / 40 / 60; 40 działa tylko w grach z wyjściem 120 Hz, w pozostałych
  gra działa bez limitu), „Nakładka wydajności: róg” (lewy/prawy górny/dolny), „Nakładka wydajności: rozmiar” (Duży 128 px —
  domyślny — Mały 64 px lub Bardzo duży).

Od 1.4.6 rozmiar „Bardzo duży” daje cyfrom FPS 42 piksele wysokości na tej samej płaszczyźnie 128×128.
Pokazuje zaokrąglone FPS, czas klatki w ms i obciążenie CPU i GPU. Mały i Duży pokazują wszystkie siedem wierszy.
Aplikacja zapisuje wybór XL w bicie 1 pliku `ui-ext.bin`, dzięki czemu po wycofaniu do 1.4.5 można odczytać poprzedni rozmiar i ustawienia chmury.
Tylko manifest z `hud` i `hud_xl` dostaje `[hud] size = 3`. Z samym `hud` wybór XL wysyła 2.
Próba na TV przy 1440p i 4K obejmuje cztery rogi, zmianę rozmiaru, ponowny start i powrót do runtime’u .39.

## 2. Zawartość nakładki

Obraz 64×64 ARGB (siedem wierszy po dziesięć znaków czcionki 5×7, wielkie litery ASCII), powiększany przez wyświetlacz 2× do
128×128 przy rozmiarze „Duży”. Odświeżany raz na sekundę. Wartość, której tytuł nie odczytał, to kreska „—”, nigdy zero.

| Wiersz | Znaczenie | Źródło na PS5 | Kiedy „—” |
| --- | --- | --- | --- |
| `FPS` | klatki na sekundę (z dokładnością 0,1) | flipy RADV (`pw_videoout_stats`), dla GDI klatki oddane tytułowi (`frames.sequence`) | pierwsza sekunda; licznik flipów cofnął się (nowy łańcuch wymiany) |
| `MS` | średni czas między klatkami | to samo co FPS | brak klatek w tej sekundzie |
| `CPU` | czas CPU procesu gry (`getrusage`, użytkownik + system) względem wszystkich rdzeni (`sysctl hw.ncpu`) | libc tytułu | `hw.ncpu` nieodczytane |
| `GPU` | udział czasu GPU na pracy gry | RADV 0002 (`pw_gpu_busy_ns`, znaczniki czasu kolejki) | gra GDI (tytuł nie zna czasu GPU), stary `libvulkan.prx` |
| `MEM` | pamięć gry | pamięć bezpośrednia Wine (`__wine_ps5_memory_stats`), inaczej rezydentna z ochrony pamięci M2 | żadne źródło |
| `TCPU` | temperatura CPU (°C) | `sceKernelGetCpuTemperature` (libkernel, szukana przez `sceKernelDlsym`, nie importowana) | brak symbolu, błąd albo wartość poza 1–150 |
| `TSOC` | temperatura czujnika SoC (°C) | `sceKernelGetSocSensorTemperature(0, …)` (jw.) | jw. |

Czego **nie ma** na PS5 jako liczby: zegarów CPU/GPU i obciążenia GPU gry GDI — nie pokazujemy ich wcale albo jako „—”.
Temperatury pochodzą z tych samych wywołań, których używa PC5 (`title/pc5_game_ps5.c`); na FW 13.60 wymagają próby na konsoli
(lista prób w `PERF_OVERLAY_VERIFICATION.md` (niepublikowane)).

## 3. Jak to działa (runtime)

- **Kursor 1 VideoOut** (fork 0107; `libvulkan.prx`, `wine/ps5/pw_vulkan_radv.c`, eksport `pw_videoout_overlay` z `.20`): obrazy 3–4 pamięci
  kursora, zapisywane naprzemiennie (wyświetlacz nie czyta obrazu w trakcie zapisu). Od `.37` przyjmuje cztery rogi
  (`PW_VIDEOOUT_OVERLAY_TOP_LEFT/BOTTOM_LEFT/BOTTOM_RIGHT`, dotąd prawy górny i środek); margines 1/24 wysokości obrazu.
- **Ścieżka GDI** (wariant A′): dopóki tytuł sam ma wyjście, ten sam obraz idzie na jego kursor 1
  (`pw_videoout_ps5_overlay`, 64 KiB pamięci bezpośredniej). Pamięć wraca dopiero, gdy wyświetlacz jej już nie czyta: po udanym
  wyłączeniu kursora albo po zamknięciu wyjścia; nieudane wyłączenie, odmapowanie czy zwolnienie zostawia stan do kolejnej próby.
- Kod QR adresu WWW (`[url] open`, `.20`) ma pierwszeństwo: przy jego pokazaniu tytuł najpierw chowa nakładkę (także gdy kod idzie
  pełnym obrazem, bo nie mieści się w kursorze, i na własnym wyjściu tytułu przy GDI), wraca ona po jego zamknięciu.
- **Koniec sesji bez zawieszeń**: tytuł chowa nakładkę po zakończeniu wątków gry przez Wine; blokada kursora w `libvulkan.prx` jest
  brana najwyżej ~50 ms (inaczej wynik −4 i nic się nie zmienia), liczniki limitu GDI czytane `trylock` (inaczej −1 w logu).
- **Limit klatek**: tytuł ustawia `PW_FPS_LIMIT=<n>` (chyba że wiersz `[debug] env` już go ustawił). Wątek flipów RADV
  (łatka RADV 0016, `wsi_common_videoout_limit.h`) czeka przed flipem: gdy liczba dzieli odświeżanie — co N-ty vblank (30 przy
  59,94 Hz: co drugi; 30/40/60 przy 119,88 Hz: co czwarty/trzeci/drugi), inaczej (40 przy 59,94 Hz) zegarem co 1/fps s. Kolejka
  prezentacji się zapełnia, więc gra czeka przy następnym `vkAcquireNextImageKHR` — dotyczy DXVK, VKD3D-Proton, Zink i WineD3D
  na Vulkanie. Pierwszy flip też czeka na vblank (znana faza od startu); klatka spóźniona idzie od razu, a następna jest liczona
  od vblanku, na którym się pokaże (faza ostatniego vblanku), więc odstęp N vblanków trzyma się od pierwszych klatek i po zacięciu.
  Klatki GDI czekają w `pw_wine_present` ntdll **przed** blokadą ujścia (wywołanie `pw_wine_set_present_pace`), więc czekanie
  wstrzymuje tylko wątek gry, nigdy wejścia i pada tytułu, które biorą tę samą blokadę.
- **Wyjście z gry**: przed zamknięciem tytuł opróżnia flipy VideoOut (`pw_videoout_quiesce`; proces zastąpiony z flipem w drodze
  zostawał na ekranie „Zamykanie”). Każde odpytanie woła `wsi_videoout_stop_flips` (RADV 0016, bez blokad): od tej chwili wątek
  flipów nie wysyła już żadnego flipu (oczekiwanie limitu śpi kawałkami po 2 ms, więc kończy się od razu), a prezentację trzymaną
  między płotem klatki a wysłaniem liczy jako oczekującą, dopóki jej nie puści.
- **Bez podwójnego limitu**: aplikacja nie dopisuje `dxgi.maxFrameRate`/`d3d9.maxFrameRate` DXVK. Gracz, który ustawi go sam
  w `[debug] env DXVK_CONFIG=…`, dostaje niższy z dwóch limitów (oba działają niezależnie, zgodnie).

## 4. Kontrakt aplikacja ↔ runtime

Klucze profilu `.profile` (zapisywane tylko dla runtime'u z możliwością `hud`; starszy parser odrzuciłby profil):

```ini
[display]
fps_limit = 30            ; 1..240 albo off; brak wiersza = bez limitu

[hud]
show = on                 ; on|off
corner = top_left         ; top_left|top_right|bottom_left|bottom_right
size = 2                  ; 1 (64 px), 2 (128 px, domyślnie), 3 (XL, wymaga hud_xl)
```

Szczegóły (wartości, kody logów, wycofanie): [RUNTIME_37.md](RUNTIME_37.md) §0. Bit możliwości `hud` (7) był zarezerwowany
od `.4` („HUD płaszczyzny kursora PC5 0008”) i pierwszy raz ogłasza go `.37`.

## 5. Aplikacja

| Plik | Zmiana |
| --- | --- |
| `src/game_profile.c` | `fps_limit` (`GAME_FPS_LIMIT_*`) w pliku obok rekordu `<stem>.x.bin`, nie w rekordzie (§6) |
| `src/ui_bridge.c` | Ustawienia limitu i nakładki w `ui-perf.bin`, wybór XL w `ui-ext.bin` obok `ui-prefs.bin` (§6); `ops.perf` do uruchamiania |
| `src/game_launch.c` | `[hud]` przy „Włączona” (i „Rozszerzona” poza DXVK), `fps_limit` (40 tylko z 120 Hz), raport `overlay` = 3 |
| `src/runtime_prospero.c` | zapis `fps_limit` i `[hud]` tylko z `RUNTIME_CAP_HUD` |
| `src/app_shell.c`, `src/ui_screens_system.c` | wiersz „Limit klatek”, trzy wiersze Ustawień, opisy |
| `lang/pl.lang`, `lang/en.lang` | klucze `perf.*`, `fps.*` |

Poprawka przy okazji: zapis edytora profilu (`merge_edit`) gubił „Natywny D3DX” (rekord w wersji 15); teraz kopiuje `d3dx` i
`fps_limit`.

## 6. Wycofanie aplikacji („Przywróć”)

Aplikacja 1.4.1 odrzuca rekord profilu w wersji wyższej niż 15 (`ENOTSUP`, gra się nie uruchamia) i każdy dodatkowy bajt, a
`ui-prefs.bin` w wersji wyższej niż 7 traktuje jako tylko do odczytu. Dlatego nowe ustawienia nie trafiają do tych plików:

| Plik | Zawartość | Starsza aplikacja |
| --- | --- | --- |
| `<stem>.bin` (rekord) | jak dotąd, wersja 1–15 | czyta jak zawsze |
| `<stem>.x.bin` | `PS5GPRX\0` (bajty `50 53 35 47 50 52 58 00`), wersja 2, 56 B: appid, CRC rekordu, z którym go zapisano, bajt `fps_limit`, tożsamość pliku rekordu (i-węzeł, czas modyfikacji, rozmiar); od 1.4.3 wersja 4: ten sam nagłówek, bajt flag @29 (cele `.bat` gry lokalnej, chmura „Włączona”) i ścieżki `.bat` po nagłówku; 1.4.3 czyta też wersje 2 i 3 wcześniejszych kompilacji testowych | nie otwiera |
| `ui-prefs.bin` | jak dotąd, wersja 1–7 | czyta jak zawsze |
| `ui-perf.bin` | `PS5UIPF1`, wersja 1, 24 B: limit, róg, rozmiar; wersja 2 (1.4.3, tylko gdy „Zapisy w chmurze” są wyłączone albo „Klawisze po Create + trójkąt” ustawione): + bajt 15 `cloud_off`, bajt 16 `switch_keys` | nie otwiera |

Plik obok rekordu liczy się tylko przy tym samym pliku rekordu (ten sam CRC, i-węzeł, czas modyfikacji i rozmiar): gdy starsza
aplikacja zapisze rekord, limit tej gry wraca do „Domyślny” (ustawienia są tej aplikacji, która zapisała ostatnia). Dotyczy to
też usunięcia profilu w 1.4.1 i utworzenia identycznego (te same bajty i CRC): 1.4.1 zapisuje rekord jako nowy plik
przemianowany na miejsce starego (nowy i-węzeł) i zawsze później niż ta aplikacja (wycofanie wymaga restartu), więc stary
`<stem>.x.bin`, którego 1.4.1 nie usuwa, nie wskrzesza limitu. Kopia katalogu profili (nowe i-węzły) też zrywa to powiązanie. Brak, nowsza wersja albo uszkodzenie któregoś z nowych plików
= wartości domyślne, nigdy błąd ani tryb tylko do odczytu. „Domyślny” usuwa `<stem>.x.bin`, usunięcie profilu usuwa oba pliki.
Presety („Moje presety”) nie niosą limitu klatek (rekord w presecie go nie ma), więc preset go nie zmienia. `ui-perf.bin` jest
czytany niezależnie od `ui-prefs.bin`: brak albo uszkodzenie `ui-prefs.bin` nie gubi limitu i nakładki, także przy
uruchomieniu gry z kafelka, zanim interfejs wczyta ustawienia.
