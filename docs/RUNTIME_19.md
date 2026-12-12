# Runtime `0.2.0-ps5steam.19` — ochrona pamięci, dźwięk 5.1/7.1, 120 Hz (i kolejne pozycje toru A)

[English version](en/RUNTIME_19.md)

Stan: 2026-11-15/16 (noc, **tylko host**), budowa w toku nocy (NIGHT_PLAN_2026-11-15.md).
Wcześniej: `0.2.0-ps5steam.18` ([RUNTIME_18.md](RUNTIME_18.md)). Pakiet buduje agent wydania; próby na konsoli:
RUNTIME_19_VERIFICATION.md.

| Łatka | Co |
| --- | --- |
| fork **0054** (A1: M2 + P2) | tytuł: ochrona pamięci i klatek (`[guard]`, plik stanu sesji), dźwięk 5.1/7.1 (`[audio] speakers`, PC5 0116), wyjście 120 Hz (`[display] refresh = 120`, część tytułu PC5 0096); Wine **1078** (PC5 0949: mmdevapi bierze głośniki sterownika), **1079**/**1080** (MihawkOS 0924/1188 przez PC5 0946/0947: tryby 120 Hz w win32u); `mmdevapi` w `PE_MODULES` |
| fork **0055** (A2: L1) | tytuł: do 4 kontrolerów — pady innych zalogowanych użytkowników PS5/gości jako kontrolery XInput 1–3 (`[input] players`, sink `pw_wine_pad_at`, port z Playdena d9c00be / upstream #713/#714); tryb `[input] mode = playstation` — kontroler jako DualShock 4; Wine **1081** (urządzenie DualSense z 0475 jako 054c:09cc, raporty wg Playden 0990) |
| fork **0056** (A3: M3) | tytuł: nakładka w grze na krótkie Options + Create (`[overlay] menu`, teksty `text_<klucz>` z aplikacji): Wyjście, Statystyki (FPS, czas klatki, obciążenie GPU z RADV 0002 przez eksport `pw_gpu_busy_ns`, pamięć), Tryb pada (`input_switch`), Mysz, klawiatura ekranowa znak po znaku, Zamknij; rysuje HUD DXVK 2.6.2-prospero3 (element `menu`); Wine **1082** (`ProcessWineTitleMenu`, port upstream 0973/#705); deskryptor `ntdll.prx` uzupełniony o wywołania kontrolerów 1–3 z 0055 |
| fork **0057** (A4: M1) | tytuł: `[prefix] base` (1–4 warstwy bazowe tylko do odczytu, lustra `C:\windows`) → `PW_BASE_DIRS`, układ prefiksu ze stempla (`thin/1:<wersja>`); Wine **1083** (rozszerza 1049/1050 = PC5 0985/0986 z własnego folderu Wine na warstwy: szukanie w każdym folderze `C:\windows`, listy, kopia przed zmianą, `FILE_OPEN_IF`); szablon: Visual C++ 2010–2013 w rejestrze, czcionki Liberation jako Arial/Times New Roman/Courier New, opis `thin` w `template.json` |
| RADV **0010** (nasza) | 119,88 Hz, o które poprosił gracz (`PW_PC5_HIGH_REFRESH=1`), zostaje pomimo dłuższego okresu vblank w spoczynku (VRR) |

Nowe możliwości w manifeście: **`memory_guard`**, **`audio_surround`**, **`refresh_120`**, **`players4`**, **`pad_playstation`**, **`overlay`**, **`base_layers`**.

## 0. Kontrakt aplikacja ↔ runtime

Każda pozycja toru A dopisuje tu swoją część. Starszy runtime (`.18`) **odrzuca** nieznane sekcje i klucze profilu
(„literówka nigdy nie gra z domyślnymi”), więc aplikacja zapisuje nowe wiersze **tylko przy możliwości z manifestu**.
Aplikacja 1.0.20 ignoruje nieznane nazwy możliwości — wycofanie runtime’u nie psuje jej.

### 0.1 M2 — ochrona pamięci i klatek (możliwość `memory_guard`)

Sekcja profilu `[guard]` (opcjonalna, raz; każdy klucz raz; wszystkie opcjonalne):

| Klucz | Wartości | Domyślnie | Znaczenie |
| --- | --- | --- | --- |
| `memory` | `on`/`off` (`true`/`false`, `1`/`0`) | `on` | `off` wyłącza progi pamięci; czujka klatek zostaje |
| `model` | `auto`, `ps5`, `pro` | `auto` | czyje progi domyślne; `auto`: Pro, gdy pamięć bezpośrednia aplikacji > 12288 MiB (jak MihawkOS) |
| `resident_warn_mib` / `resident_stop_mib` | 0–65535 (0 = wył.) | PS5: 1750 / 0; Pro: 850 / 950 | rezydentna pamięć elastyczna tytułu (`sceKernelGetResidentFmemCount`) **osiąga** próg; wartości z MihawkOS v5.0.0-alpha-5 dla tego licznika |
| `direct_warn_mib` / `direct_stop_mib` | 0–65535 | 512 / 128 | największy wolny blok pamięci bezpośredniej **spada** do progu |
| `flexible_warn_mib` / `flexible_stop_mib` | 0–65535 | 32 / 4 | wolna pamięć elastyczna (`sceKernelAvailableFlexibleMemorySize`) spada do progu |
| `stop_after_s` | 1–600 | 10 | jak długo próg krytyczny musi trwać, zanim gra zostanie zamknięta |
| `no_frame_s` | 0–3600 (0 = wył.) | 180 | brak klatki przez tyle sekund zamyka grę |
| `state` | ścieżka bezwzględna: litery, cyfry, `_ - . /`; bez `..`, `//`, końcowego `/`; ≤ 187 B | brak | plik stanu sesji (niżej); bez klucza pliku nie ma |
| `warn_text`, `close_text`, `stall_text` | UTF-8 bez znaków sterujących, 1–159 B | angielski tytułu | teksty powiadomień: ostrzeżenie, zamknięcie z powodu pamięci, zamknięcie z powodu braku klatek — aplikacja wpisuje je w języku aplikacji z katalogu i18n |

Działanie (tytuł, `src/pw_memory_guard.c`, co ~1 s od startu gry):

- **Ostrzeżenie**: pula osiąga próg ostrzeżenia → powiadomienie konsoli (`sceKernelSendNotificationRequest`), raz; ponownie
  dopiero po powrocie poniżej progu o histerezę (64 MiB; elastyczna 8 MiB).
- **Zamknięcie**: próg krytyczny przez `stop_after_s` albo brak klatki przez `no_frame_s` → powiadomienie i **czyste
  zamknięcie** jak Options + Create (Alt+F4, po 5 s tytuł opuszcza grę jak dotąd: `close-timeout`). Raz na sesję.
- **Klatka** = flip łańcucha wymiany (licznik RADV 0009) albo, przed pierwszą klatką, dowolna klatka. Gra GDI po pierwszej
  klatce nie jest pilnowana (nieruchomy ekran GDI nie wysyła klatek).
- **Uśpienie**: przerwa > 5 s między próbkami (tryb spoczynku, tytuł w tle) zeruje zegary klatek i progu krytycznego.
- Liczniki jądra `sceKernelGetResidentFmemCount` i `sceKernelAvailableDirectMemorySize` są szukane w libkernel
  (`sceKernelDlsym(0x2001, …)`, jak Playden); bez nich dana pula jest „nieznana” i niczego nie rozstrzyga.
- Tablic stron w tytule odczytać się nie da (MihawkOS bierze je ze spisu jądra) — **nie ma** progu tablic stron.

Plik stanu sesji (`native/pw_session_state.h`), ASCII, wiersze `klucz=wartość` w tej kolejności, ≤ 640 B, zastępowany
w całości (zapis do `<state>.tmp` + `rename`) przy starcie gry, przy ostrzeżeniu, przy zamknięciu przez ochronę i na końcu:

```
format=ps5pcgl-session-state/1
session=<uuid z argv session=, albo ->
state=running|closing|ended
reason=none|memory_resident|memory_direct|memory_flexible|no_frame
warning=none|memory_resident|memory_direct|memory_flexible
end=-|wine-exit|close-timeout|start-failed|refused
model=ps5|pro
resident_peak_mib=<n>|-
direct_free_min_mib=<n>|-
flexible_free_min_mib=<n>|-
warnings=<n>
suspensions=<n>
longest_frame_gap_s=<n>
frames=<n>
uptime_s=<n>
```

- `reason` — dlaczego ochrona zamknęła grę (`none`: nie zamknęła); `warning` — ostatnie ostrzeżenie; `end` — jak tytuł
  wyszedł (słowo `reason=` z argv powrotu). `state=running` po powrocie = tytuł skończył bez słowa (awaria, zatrzymanie
  przez konsolę). Brak nazw gier, ścieżek, sekretów; w logu tylko kody i liczby (`PW_WINE64 guard …`).
- Proponowana ścieżka (decyzja integracji): `/data/ps5pcgamelauncher/launch/<session>.state` obok dziennika uruchomienia.
- `argv reason=` się nie zmienia (aplikacja 1.0.20 zna tylko 4 słowa) — przyczynę niesie plik stanu.

### 0.2 P2 — dźwięk 5.1/7.1 (możliwość `audio_surround`)

Sekcja `[audio]`, klucz `speakers` = `stereo` (domyślnie) | `5.1` | `7.1` (także `2`, `6`, `8`). Tytuł otwiera port
`sceAudioOut` w 8 kanałach w kolejności Windows (format 6, głośność 8 kanałów), ustawia `WINE_PS5_SPEAKERS` (6 lub 8),
sterownik Wine podaje grze format mieszania i `PhysicalSpeakers` 5.1/7.1, mikser kieruje każdy kanał na swój głośnik
(tylny parę 5.1 bez bocznych na boczne), Wine 1078 odświeża głośniki w rejestrze przy każdym starcie (DirectSound).
Konsola odmówi 7.1 → stereo jak dotąd (log `PW_WINE64 audio surround refused`). Log: `PW_WINE64 audio … speakers=… channels=…`.

### 0.3 P2 — wyjście 120 Hz (możliwość `refresh_120`)

`[display] refresh = 120` (klucz istniał, był ignorowany): tytuł ustawia `PW_PC5_HIGH_REFRESH=1` (RADV prosi VideoOut
o 119,88 Hz, RADV 0010 utrzymuje je pod VRR), a gdy wyjście przyjmuje tryb wysokiej częstotliwości —
`WINE_PS5_REFRESH=120` (win32u podaje tryby 120 Hz, także na pulpicie wirtualnym). `refresh = 60` → `PW_PC5_HIGH_REFRESH=0`.
Brak klucza → jak dotąd. Wiersz `[debug] env = PW_PC5_HIGH_REFRESH=…` ma pierwszeństwo. Ustawienie „globalne” to po
stronie aplikacji ten sam wiersz w każdym profilu. Log: `PW_WINE64 120hz wanted=… from=profile|env|- output=supported|not-supported|unknown`
i RADV `wsi/videoout: presenting at 119.88 Hz …`. Na starszym runtime aplikacja **nie musi** bramkować `refresh` (klucz był
przyjmowany), ale bez `refresh_120` nic on nie robi.

**Otwarte (VRR):** Playden kit 0.20 ustawia też bit VRR w `param.json` tytułu (`attribute3` 0x40000), by system prowadził
ekran VRR do 120 Hz bez „Zastosuj w nieobsługiwanych grach”. U nas `param.json` pochodzi z wydania PPSA99995 i zmiana
wymagałaby ponownej rejestracji tytułu — nie w nocy. Do tego czasu: przy włączonym VRR wyłączyć „Zastosuj w
nieobsługiwanych grach” (jak radzą PC5 i Playden).

### 0.4 L1 — do 4 graczy (możliwość `players4`) i pad PlayStation (możliwość `pad_playstation`)

Dwa nowe klucze sekcji `[input]` (profil gry **i** preset sterowania; każdy raz; profil nadpisuje preset):

| Klucz | Wartości | Domyślnie | Możliwość | Znaczenie |
| --- | --- | --- | --- | --- |
| `players` | `1`–`4` (inne → profil odrzucony) | `1` | `players4` | ilu kontrolerów dostaje gra: własny pad tytułu (użytkownik na pierwszym planie) + do 3 padów **innych zalogowanych użytkowników PS5 lub gości** |
| `mode` | dotychczasowe + **`playstation`** | jak dotąd | `pad_playstation` | jak `dualsense`, ale gra widzi przewodowy **DualShock 4** (054c:09cc, „Wireless Controller”) — gry z podpowiedziami z kontrolera (SDL HIDAPI, Unity Input System) pokazują przyciski PlayStation |

Zasady zapisu (integracja): `players` tylko przy `players4` i tylko gdy > 1 (`players = 1` ≡ brak wiersza);
`mode = playstation` tylko przy `pad_playstation` (inaczej `xinput`). Runtime `.18` odrzuca oba.

**`players` — działanie (tytuł, `native/pw_pad_ps5.c` `pw_pad_players_*`, port z Playdena d9c00be / upstream #713/#714):**

- Lista zalogowanych (`sceUserServiceGetLoginUserIdList`, 4 miejsca) przy starcie gry i co 2 s; każdy inny użytkownik
  dostaje pierwszy wolny slot (1–3 = kontroler XInput 1–3) i trzyma go, dopóki jest zalogowany; wylogowanie zamyka pad
  i zwalnia slot. Pad otwierany `scePadOpen(user)` w trybie wibracji zgodnym (jak pad gracza 1). Pad, który się nie
  otworzył, nie jest ponawiany, dopóki użytkownik się nie wyloguje i nie zaloguje.
- Co klatkę stan każdego padu trafia do sinka (`pw_wine_set_pad_at`) z martwymi strefami profilu; wibracje, o które gra
  prosi kontroler N (`pw_wine_rumble_at`), idą na pad N z siłą `rumble` profilu. Wine 1073–1076 (już w `.15`) widzą
  kontrolery 0–3 w **XInput**, **DirectInput/winmm** i **Windows.Gaming.Input** (ten ostatni tylko przy starcie gry).
- Gracza 1 dotyczą wyłącznie: przypisania klawiszy, wskaźnik, przełącznik trybu (Create + △), zamykanie (Options +
  Create), pasek świetlny i efekty spustów profilu, nakładka. W trybach `dualsense`/`playstation` gracz 1 jest
  urządzeniem HID (DualSense/DualShock 4), a gracze 2–4 kontrolerami XInput 1–3 (podpowiedzi Xbox).
- **Regresja jednego pada:** `players` 1 lub brak — lista zalogowanych nie jest czytana, nic innego się nie otwiera,
  a wywołania sinka dla kontrolera 0 są wywołaniami indeksu 0 (te same odpowiedzi, ten sam licznik odczytów). Wine 1074
  na `.18` (bez `pw_wine_pad_at`) dawało to samo: kontroler 0 z `pw_wine_pad`, 1–3 odłączone.
- Log (tylko liczby, bez identyfikatorów użytkowników): `PW_WINE64 input tuning … players=N`,
  `PW_WINE64 players asked=N sink=1 pad=ok at_start=K login_users_us=…`, `PW_WINE64 players open=K opens=… closes=…
  open_errors=… wanted=0x…` (przy zmianie), `PW_WINE64 players rumble controller=N status=…` (pierwsza wibracja),
  `PW_WINE64 players summary limit=… open=… opens=… closes=… open_errors=… list_errors=… scans=…` (koniec gry).
  `sink=0` = Wine bez `pw_wine_set_pad_at` (starszy pakiet) → jeden kontroler.

**`mode = playstation` — działanie (Wine 1081 + `wine/ps5/input/pw_dualsense.h`):**

- Tytuł ustawia `PW_DUALSENSE=1` i `PW_DUALSENSE_PAD=dualshock4`; xinput tworzy urządzenie HID z 0475 jako DualShock 4:
  deskryptor i raport wejściowy 1 (wszystkie przyciski; Create = Share, klik touchpada, oba palce touchpada — oś Y
  przeskalowana do 943, żyroskop/akcelerometr w jednostkach kalibracji, przewodowa pełna bateria), raporty cech 2/0x12/
  0x81/0xa3, raport wyjściowy 5 (silniki i pasek świetlny → jak raport 2 DualSense, z siłą `rumble`). Przycisk PS zostaje
  konsoli. Brak kontrolera XInput 0 i brak przełącznika trybu — jak w `dualsense`. Bez efektów adaptacyjnych spustów
  z gry (DualShock 4 ich nie ma); `trigger_rumble`/`trigger_resistance` profilu działają jak w `dualsense`.
- Log: `PW_WINE64 profile … mode=playstation`, `PW_WINE64 pad identity=dualshock4 sink=1`, Wine
  `xinput: the controller is a DualShock 4 (054c:09cc, 64-byte reports, … bytes of preparsed data)`.
- Gry czytające wyłącznie XInput nie widzą w tym trybie kontrolera (jak na PC z samym DualShock 4) — domyślnym trybem
  zostaje `xinput`; tryb do wyboru per gra.

Brak nowych plików stanu i zmiennych, które ustawia aplikacja. Proponowane UI (integracja, teksty z katalogu i18n):
ustawienie gry „Gracze: 1/2/3/4” i pozycja „PlayStation (DualShock 4)” w trybie kontrolera.

### 0.5 M3 — nakładka w grze (możliwość `overlay`)

Sekcja profilu `[overlay]` (opcjonalna, raz; każdy klucz raz; **tylko profil gry**, nie preset sterowania):

| Klucz | Wartości | Domyślnie | Znaczenie |
| --- | --- | --- | --- |
| `menu` | `on`/`off` (`true`/`false`, `1`/`0`) | `off` | włącza nakładkę na Options + Create |
| `text_<klucz>` | UTF-8 bez znaków sterujących, 1–95 B | angielski tytułu | jedno słowo/wiersz nakładki (tabela niżej) |

**Działanie (tytuł, `native/pw_overlay.c`, pętla `native/wine64_main.c`):**

- **Options + Create naciśnięte razem i puszczone przed upływem 1 s** otwierają nakładkę (i ją zamykają).
  **Przytrzymane 1 s** — jak dotąd: Alt+F4 i po 5 s wyjście tytułu (`close-timeout`); otwarta nakładka znika.
- Nakładka otwiera się **tylko, gdy coś ją rysuje**: HUD DXVK 2.6.2-prospero3 (element `menu`, mamy go od `.15`) pyta
  ntdll o migawkę co klatkę (Wine **1082**, klasa `ProcessWineTitleMenu` 0x50574D01, port upstream #705), a sink liczy
  pytania (`pw_wine_menu_queries`). Licznik rósł w ostatnich 2 s → menu się otwiera; inaczej (Direct3D 12 przez
  VKD3D-Proton, OpenGL przez Zink, GDI, starszy Wine bez 1082) krótkie naciśnięcie nic nie otwiera (log `overlay
  unavailable`), a przytrzymanie zamyka grę — **zachowanie zapasowe = dzisiejsze**.
- Z `menu = on` tytuł dopisuje element `menu` do `DXVK_HUD` (`fps,menu` przy `show_fps`, inaczej `menu`). Wiersz
  `[debug] env = DXVK_HUD=…` jest wtedy odrzucany (profil nie startuje), **chyba że** `show_fps = false`, a lista
  elementów zawiera `menu` (np. rozszerzony licznik aplikacji `DXVK_HUD=fps,frametimes,memory,gpuload,menu`) — wtedy
  to on jest zmienną HUD. HUD rysuje menu na środku obrazu (tytuł czerwony, wybrany wiersz żółty z `>`), bez tła.
- Gdy nakładka jest otwarta, gra widzi **bezczynny pad**: żadnych przycisków, gałki na środku, spusty puszczone (w trybie
  `dualsense`/`playstation` także urządzenie HID); klawisze z przypisań zostają puszczone. Options i Create, póki oba są
  wciśnięte, nie trafiają do gry; przycisk trzymany w chwili zamknięcia menu wraca do gry dopiero po puszczeniu (jak
  `pw_game_menu_tick` upstream #708). Bez `menu = on` nic z tego nie działa (test regresji w łatce).
- Sterowanie w menu: krzyżak góra/dół (na klawiaturze też lewo/prawo), **✕** wybiera, **○** wstecz (na stronie głównej
  zamyka).

**Pozycje** (strona główna; numer = kolejność):

1. **Wyjście z gry** — to samo co przytrzymanie Options + Create (log `close requested by=overlay`).
2. **Statystyki** — strona z wartościami odświeżanymi co 0,5 s: liczba klatek na sekundę i średni czas klatki (flipy
   RADV, licznik 0009; gra GDI — jej klatki), **obciążenie GPU** (czas GPU na pracy gry z RADV **0002** przez nowy eksport
   `libvulkan.prx` `pw_gpu_busy_ns`; brak → `-`), **pamięć gry** (pamięć bezpośrednia Wine, `__wine_ps5_memory_stats`;
   bez niej rezydentna elastyczna z ochrony M2) i **wolna pamięć** (największy wolny blok pamięci bezpośredniej z próbki
   ochrony M2, A1). Brak danych = `-`, nigdy zero.
3. **Tryb pada: <tryb>** — lista trybów przełączanych w locie: **Xbox / mieszany / klawiatura** (mechanizm `input_switch`,
   potwierdzenie paskiem świetlnym i wibracją jak Create + △), **tylko gdy profil ma `[input] switch`** (wymaga przypisań
   klawiszy). Bez niego oraz zawsze w trybie `dualsense`/`playstation` strona pokazuje tekst `mode_locked` i „Wstecz”:
   **DualSense/DualShock 4 w locie — zablokowane** (urządzenie HID powstaje tylko przy starcie, brak hotplugu w Wine
   tytułu; MihawkOS α8 przełącza, bo ma własny pulpit i proces — opis blokady: `docs/research/INGAME_OVERLAY.md` §3.3).
4. **Mysz: wł./wył.** — wyłączona: wskaźnik z gałki (`[input] mouse`) i mysz USB (ruch, kółka, naciśnięcia; puszczenia
   przechodzą, żeby nic nie zostało wciśnięte) nie trafiają do gry. Klawiatura USB działa zawsze.
5. **Klawiatura ekranowa** — pisze **do gry znak po znaku** (klawisze wirtualne Windows przez sink, układ US): siatka
   `1–0`, `Q–P`, `A–L -`, `Z–M , . /`, wiersz `Shift Spacja Backspace Enter`; ✕ — klawisz pod kursorem, **□ — Backspace**,
   △ — spacja, L1 — Shift (dla następnej litery), R1 — Enter; ○ — wstecz. Wiersz `> …_` pokazuje końcówkę wpisanego tekstu
   (tylko na ekranie; do logu nie trafia nic z wpisanego).
6. **Zamknij**.

**Teksty** (`text_<klucz>`; aplikacja wpisuje je w języku aplikacji z katalogu i18n, proponowane klucze `overlay.<klucz>`
w `lang/*.lang`; brak wiersza → angielski tytułu). Tytuł **składa je do ASCII** (czcionka HUD nie ma innych znaków):
litery łacińskie tracą znaki diakrytyczne (`Wyjdź` → `Wyjdz`, `ß` → `ss`), cudzysłowy/myślniki typograficzne → proste,
inne znaki → `?`; wiersz przycinany do 47 kolumn (etykieta + wartość w jednym wierszu: krótko, ≤ ~30 znaków).
Symbole przycisków w podpowiedzi zapisywać ASCII: `X` (✕), `[]` (□), `/\` (△), `O` (○).

| `text_…` | Angielski tytułu (wbudowany) | Gdzie |
| --- | --- | --- |
| `text_title` | Game menu | tytuł strony głównej |
| `text_exit` | Exit game | pozycja 1 |
| `text_statistics` | Statistics | pozycja 2, tytuł strony |
| `text_controller` | Controller | pozycja 3 („<tekst>: <tryb>”), tytuł strony |
| `text_mouse` | Mouse | pozycja 4 („<tekst>: <on/off>”) |
| `text_keyboard` | On-screen keyboard | pozycja 5, tytuł strony |
| `text_close` | Close | pozycja 6 |
| `text_on` / `text_off` | on / off | stan myszy |
| `text_fps` | Frame rate | statystyki |
| `text_frame_time` | Frame time | statystyki (wartość `16.7 ms`) |
| `text_gpu` | GPU load | statystyki (`63 %`) |
| `text_memory` | Game memory | statystyki (`1234 MiB`) |
| `text_free` | Free memory | statystyki (`512 MiB`) |
| `text_mode_xinput` | Xbox controller | tryb |
| `text_mode_mixed` | Controller and keys | tryb |
| `text_mode_keyboard` | Keyboard and mouse | tryb |
| `text_mode_dualsense` | DualSense | tryb (tylko pokazywany) |
| `text_mode_playstation` | PlayStation (DualShock 4) | tryb (tylko pokazywany) |
| `text_mode_locked` | Change it in the game's settings | strona trybu bez przełączania |
| `text_back` | Back | ostatni wiersz stron |
| `text_key_shift` / `text_key_space` / `text_key_backspace` / `text_key_enter` | Shift / Space / Backspace / Enter | wiersz specjalny klawiatury |
| `text_keyboard_hint` | `X type  [] delete  /\ space  O back` | podpowiedź pod klawiaturą |

Przykład (aplikacja po polsku):

```ini
[overlay]
menu = on
text_title = Menu gry
text_exit = Wyjdź z gry
text_controller = Tryb pada
text_mode_locked = Zmień w ustawieniach gry
text_keyboard_hint = X pisz  [] usuń  /\ spacja  O wstecz
```

**Zasady zapisu (integracja):** `[overlay]` tylko przy możliwości `overlay` (runtime `.18` odrzuca nieznaną sekcję);
ustawienie gry „Nakładka w grze (Options + Create)” — proponowane domyślnie **wł.** dla gier DXVK (D3D8–11), dla
pozostałych opis „krótkie naciśnięcie nic nie robi, przytrzymanie zamyka grę”; przy włączonej nakładce i rozszerzonym
liczniku FPS aplikacja dopisuje `menu` do swojej linii `DXVK_HUD` (patrz wyżej) albo nie łączy obu. Teksty — wszystkie
26 kluczy w języku aplikacji (dla angielskiego można pominąć). Pomoc „W grze”: krótkie Options + Create = nakładka,
przytrzymanie = wyjście.

**Logi** (tylko kody i liczby): `PW_WINE64 overlay menu=options+create sink=1 readers=1 mode=<0–4> switchable=<0/1>
texts=<n>` przy starcie, `overlay open|closed by=menu|hold tick=…`, `overlay unavailable sink=… readers=…` (do 20
wierszy), `overlay mouse=0/1`, `input switch mode=… by=overlay|combo`, `close requested by=overlay`, na końcu
`overlay summary opens=… unavailable=… exits=… modes=… mouse_changes=… keys=… readers=…`; `vulkan frames … gpu_busy=1`.

**Poprawka A2 przy okazji:** deskryptor eksportów `ntdll.prx` nie zawierał wywołań sinka dla kontrolerów 1–3
(`pw_wine_set_pad_at`, `pw_wine_rumble_at`, `pw_wine_pad_at`, `pw_wine_set_rumble_at`, `pw_wine_pads_wanted`) — tytuł
(`pw_prx_lookup`) i Wine (`dlsym`) znajdują tylko nazwy z listy, więc `players4` logowałby `sink=0`. 0056 dopisuje je
(kontrola w `build-wine-ps5.sh` szuka teraz nazw w samym `ntdll.prx`).

**Nie zrobione w tej nocy (BACKLOG):** uniwersalne rysowanie na płaszczyźnie kursora VideoOut (PC5 0008/0052) dla gier
bez DXVK — wymaga przeniesienia HUD PC5 do `libvulkan.prx` i czcionki 5×7 dla kursora 64×64 (128×128 z powiększeniem);
trwała ramka statystyk w rogu (jak MihawkOS) — dziś strona w menu albo `show_fps`/rozszerzony licznik DXVK;
DualSense w locie (blokada wyżej).

### 0.6 M1 — gruby runtime, cienki prefiks: warstwy bazowe (możliwość `base_layers`)

Strona runtime’u M1 (fork **0057**, Wine **1083**). Cienki prefiks ma tylko to, co należy do gry (rejestr,
`dosdevices`, katalogi użytkowników, foldery `drive_c/windows`), a pliki wspólne dla wszystkich gier Wine podaje
z **warstw bazowych** tylko do odczytu. Dotyczy **tylko nowych gier** (i „Resetuj Windows”, P3) — decyzja użytkownika;
istniejące gry zostają grube.

**Profil** — nowa sekcja `[prefix]` (opcjonalna, raz; **tylko profil gry**, nie preset sterowania):

| Klucz | Wartości | Znaczenie |
| --- | --- | --- |
| `base` | ścieżka bezwzględna: litery, cyfry, `_ - . /`; bez `..`, `.` jako elementu, `//`, końcowego `/`; < 192 B; 1–4 wiersze, każdy inny (piąty → `PW_ERR_LIMIT`, powtórzony/zniekształcony → profil odrzucony) | folder będący **lustrem `C:\windows`** (jego `system32`, `syswow64`, `Fonts`, `Microsoft.NET`, …); kolejność wierszy = kolejność szukania |

Tytuł (`native/pw_wine_prefix.c` `pw_wine_prefix_base_dirs`) zostawia te wiersze, które są folderami, skleja je `:`
w zmienną **`PW_BASE_DIRS`** (środowisko tytułu, które Wine przejmuje); brak folderu → pominięty i policzony w logu.
Wiersz `[debug] env = PW_BASE_DIRS=…` jest odrzucany (zmienną ustawia tylko tytuł). Bez `[prefix]` nic się nie zmienia
(brak `PW_BASE_DIRS`, Wine 1083 robi to, co 1049/1050).

**Wine 1083** (`dlls/ntdll/unix/file.c`, logika w `wine/ps5/files/pw_base_dirs.h` — ten sam kod testuje host):

- **Szukanie nazwy** w `C:\windows\<rel>\<nazwa>` (dowolny folder pod `C:\windows`; otwarcie `FILE_OPEN`/`FILE_OVERWRITE`,
  atrybuty, `LoadLibrary`): (1) plik prefiksu — **zawsze wygrywa** (kopia gry albo instalatora); (2) warstwy w kolejności:
  `<warstwa><rel>/<nazwa>` jako zwykły plik — nazwa dokładna, małymi literami, potem dowolna pisownia z listy folderu;
  (3) dla `system32`/`syswow64` własny folder Wine (1049). Tylko nazwy ASCII ≤ 255 B; **foldery nie są podawane**.
- **Lista folderu** (`FindFirstFile`, ładowarka czcionek win32u dla `C:\windows\Fonts`): nazwy prefiksu, potem zwykłe
  pliki warstw, których jeszcze nie ma, potem własne pliki Wine (system32/syswow64) — każdy z własnym rozmiarem i czasem.
- **Zmiana** (zapis, zmiana nazwy, atrybuty, usunięcie przy zamknięciu, nadpisanie): plik warstwy jest **najpierw
  kopiowany do prefiksu** (jak 1050 dla plików Wine; log „copied into the game's Windows before it changes it”, raz) —
  warstwy nigdy nie są zapisywane. `NtDeleteFile` podanego pliku: sukces, plik zostaje (w tym Windows nie ma kopii).
- **`FILE_OPEN_IF`** (`OPEN_ALWAYS`) nazwy, której prefiks nie ma, a podaje ją warstwa lub Wine: otwiera ten plik (odczyt)
  albo kopię gry (zapis) — wcześniej powstawał pusty plik (dotyczy też plików Wine z 1049).
- `PW_BASE_DIRS` czytane raz: ≤ 4 warstwy, ścieżka < 256 B, te same reguły co tytuł (inne wpisy pominięte, licznik
  `refused`).

**Ścieżki na konsoli (propozycja dla integracji):**

| Co | Ścieżka | Kto pisze | Uwagi |
| --- | --- | --- | --- |
| warstwa runtime’u | `/data/prospero-win/base/<wersja runtime>/windows/` | aplikacja, raz na wersję | pliki szablonu z `drive_c/windows/` wg `template.json` `thin` (niżej), z kontrolą SHA-256 z `template.json`; pliki 0666, katalogi 0777 (jak prefiksy — czyta inny tytuł); znacznik `/data/prospero-win/base/<wersja>/.ps5pcgl-base` = `ps5pcgl-base/1 <wersja> <pliki> <bajty>` zapisany **na końcu** (bez znacznika = niekompletna, dokończyć); trzymać bieżącą i poprzednią wersję (wycofanie) |
| pula redystrybucji | `/data/prospero-win/redist/windows/system32/` (x64), `…/syswow64/` (x86) | aplikacja (`vc_redist.c`, `physx_redist.c`) | DLL Visual C++/MFC i PhysX (`physxcudart_20.dll`, `PhysXDevice.dll`) **wyciągnięte z instalatorów posiadanych gier**, nazwa małymi literami, zapis atomowy (tymczasowy + `rename`), istniejący plik zostaje; tylko nazwy, których Wine nie ma jako wbudowanych (reguła `vc_redist.c`), bo dla wbudowanych z `system32` Wine i tak wybiera swoją; **żadnych binariów Microsoftu w pakiecie** |

Korzeń prywatny aplikacji (`/data/ps5pcgamelauncher`, 0700) nie nadaje się na warstwy — tytuł runtime’u to inny tytuł;
dlatego wspólny obszar `/data/prospero-win` (jak `prefixes/`, `profiles/`).

Przykład profilu nowej gry (cienki prefiks):

```ini
[prefix]
base = /data/prospero-win/base/0.2.0-ps5steam.19/windows
base = /data/prospero-win/redist/windows
```

Gra z grubym prefiksem może dostać sam wiersz puli (MFC/PhysX z puli dla każdej gry). Zasada zapisu: `[prefix]` **tylko
przy możliwości `base_layers`** (runtime `.18` odrzuca nieznaną sekcję) i tylko z warstwami, które aplikacja przygotowała.

**Układ cienkiego prefiksu `ps5pcgl-thin/1`** (opisany też w `template.json` → `"thin"`; `scripts/runtime_build.py`
`THIN_LAYOUT`/`thin_split`):

- **wszystkie foldery** szablonu (`template.json` `dirs` + foldery nadrzędne każdego pliku) — Wine nie podaje folderów;
- pliki **własne**: wszystko poza `drive_c/windows/` (`*.reg`, `.update-timestamp`, `dosdevices/.pw-symlinks`,
  `drive_c/users/**`, `drive_c/ProgramData/**`, `drive_c/Program Files*/**`) oraz z `drive_c/windows/`: `keep`
  (`win.ini`, `system.ini`) i pliki o nazwach `keep_names` (`.ps5steam-keep`);
- pliki **warstwy**: pozostałe pliki `drive_c/windows/**` — do prefiksu **nie** trafiają (w warstwie runtime’u);
- stempel `drive_c/.ps5steam-template` = **`thin/1:<wersja>`** (np. `thin/1:0.2.0-ps5steam.19`), zapisany na końcu.
  Tytuł czyta go (`pw_wine_prefix_layout`) i loguje układ; cienki bez warstwy → ostrzeżenie w logu. Aplikacja 1.0.20
  (wycofanie) widzi inny stempel niż wersja → odświeża `drive_c/windows/**` i brakujące pliki z szablonu, czyli
  **zamienia prefiks w gruby** — bezpieczne wycofanie;
- `template.json` → `"thin"`: `format`, `base_root`, `stamp`, `keep`, `keep_names`, `own_files`, `base_files`, `base_bytes`;
- nowa wersja runtime’u dla cienkiego prefiksu: najpierw warstwa nowej wersji, potem odświeżenie plików własnych z
  `drive_c/windows` (`keep`), nowych folderów i stempla; reszta prefiksu zostaje;
- pliki, które tytuł kopiuje przy starcie (`wow64native.dll` natywnego CPU, Zink) dalej trafiają do `system32` prefiksu.

**Szablon `.19`** (`runtime_build.py template-overlay`, wspólny dla grubych i cienkich):

- `prefix-vcredist.reg` → `system.reg`: **Visual C++ 2010, 2012, 2013** jako zainstalowane (`VisualStudio\10.0\VC\VCRedist`,
  `11.0`/`12.0\VC\Runtimes`, `Installed=1`, wersje wbudowanych msvcr100/110/120 Wine; obie gałęzie rejestru, x64 i x86 —
  wartości z PC5 2.2.6). **2015–2022** (`VisualStudio\14.0\VC\Runtimes`) ma już `wine.inf` Wine. **2005/2008** nie mają
  takiego wpisu (produkty MSI i WinSxS; Wine ma wbudowane msvcr80/90) — nie udajemy ich; znaczniki Steam
  `CommonRedist\vcredist\<rok>` zostają po stronie aplikacji (`installscript.vdf`).
- `prefix-fonts.reg` → `user.reg`: `HKCU\Software\Wine\Fonts\Replacements` — Arial, Helvetica → Liberation Sans; Times New
  Roman, Times → Liberation Serif; Courier New → Liberation Mono.
- **Czcionki Liberation 2.1.5** (SIL OFL 1.1) w `drive_c/windows/Fonts/` pod nazwami Windows (`arial.ttf`, `arialbd.ttf`,
  `ariali.ttf`, `arialbi.ttf`, `times*.ttf`, `cour*.ttf` — 12 plików, ok. 4,3 MB) — gry otwierające `arial.ttf` po nazwie
  też je znajdą. Źródło przypięte: pakiet Ubuntu `fonts-liberation_2.1.5-3_all.deb` (`065c2ab1…`) i licencja
  (`93fed460…`) — te same sumy co w PC5 `tools/build.sh`; suma każdej czcionki w `UPSTREAM.json`
  `components.liberation_fonts`; licencja w pakiecie: `win/wine/share/wine/licenses/liberation-fonts/LICENSE`.
- Oba fragmenty są też w pakiecie runtime’u: `<runtime>/prefix-vcredist.reg` (do `system.reg`) i `<runtime>/prefix-fonts.reg`
  (do **`user.reg`**) — jak `prefix-media.reg`/`prefix-dotnet.reg`; integracja może je scalić z prefiksem, który tworzy
  lub resetuje (P3), niezależnie od wersji szablonu. Format: rejestr Wine, bez nagłówka regedit.
- Nowe gry (cienkie i grube) dostają to z szablonu; istniejące grube prefiksy dostaną czcionki przy odświeżeniu
  `drive_c/windows/**` po aktualizacji runtime’u, ale nie wpisy rejestru (rejestr gry zostaje).

**Logi** (liczby i słowa, bez nazw gier): `PW_WINE64 base layers=N asked=N missing=N layout=thin|thick|none`,
`PW_WINE64 base warning: a thin prefix without a base layer, …`; Wine: `wine-ps5: base layers=N missing=M refused=R`,
`wine-ps5: base layer K serves C:\windows\<rel>\<plik> (later ones are not logged)` (pierwszy plik każdej warstwy),
kopia przed zmianą jak w 1050.

**Ograniczenia:** foldery nie są podawane (cienki prefiks musi mieć wszystkie foldery szablonu); nazwy spoza ASCII nie są
podawane; lista dużego folderu (`system32`, ~860 plików) porównuje nazwy kwadratowo — jak 1050; plik warstwy o nazwie DLL
wbudowanej w Wine ładuje się tylko z nadpisaniem `=n` (jak DXVK — profil już je ma).

## 1. Próby i wycofanie

Próby: RUNTIME_19_VERIFICATION.md. Wycofanie do `.18`:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.18/UPSTREAM-0.2.0-ps5steam.18.json
```

## 2. Budowa (A1)

- `runtime_build.py title`: `eboot.bin` `cf6dfdef71e8ce8f343337167e43acecb77d17209191246452f67977102a6972` (fork 0042–0054,
  PW_BUILD_ID `0b2135b03e5f…`); testy forka w kontenerze, w tym nowe `test_pw_memory_guard`, `test_pw_session_state`,
  `test_pw_audio_ps5`, rozszerzone `test_pw_game_profile`, `test_pw_audio_mix`. Nowy import statyczny tytułu:
  `sceVideoOutIsOutputSupported` (importuje go też `libvulkan.prx`); powiadomienie i liczniki pamięci — dynamicznie.
- RADV 0010 (`runtime_build.py radv`, powtórzone) i `wine-ps5` (zmienione: `win32u.prx`, `wineps5.prx`, `libvulkan.prx`, nowe `mmdevapi.dll` x64/x86): §3.
- Testy hosta: `tests/test_runtime19.py`.

## 2a. Budowa (A2: L1)

- `runtime_build.py title`: `eboot.bin` `3e25be0569e53e6e930e1e5fc44ab3dfe069ac56d6a8af850de98e5a65a87cda` (fork 0042–0055,
  PW_BUILD_ID `6f4274deca3d…`), dwie budowy identyczne; zastępuje eboot A1 (`cf6dfdef…`). Testy forka w kontenerze
  rozszerzone: `test_pw_pad_ps5` (sloty graczy, logowanie/wylogowanie, odmowa otwarcia, limit), `test_pw_wine_sink`
  (kontrolery 1–3, ich wibracje, raport 5 DualShock 4), `test_pw_dualsense` (deskryptor i raporty DualShock 4),
  `test_pw_game_profile` (`players`, `mode = playstation`). Nowy import statyczny tytułu: `sceUserServiceGetLoginUserIdList`.
- `wine-ps5` (191 łatek): zmienione `ntdll.prx` (sink), `xinput1_3` (.prx, .dll x64/x86) oraz `dinput`, `dinput8`,
  `windows.gaming.input` (x64/x86 — budują `unixlib.h` xinputa, kod bez zmian); kontrole `build-wine-ps5.sh`: symbole
  `pw_wine_pad_at`… w ntdll, napis „the controller is a DualShock 4” i `PW_DUALSENSE_PAD` w obu `xinput1_3.dll`.
- Testy hosta: `tests/test_runtime19.py` (klasa `Patch0055`), poprawione przypięcia w `tests/test_runtime_build.py`.

## 2b. Budowa (A3: M3)

- `runtime_build.py title`: `eboot.bin` `4e6d97266b8ddc6f0f4510cc56aebe4da0c3b10db70e51898e9414469b28cd5b` (fork 0042–0056,
  PW_BUILD_ID `e6fa817f7a50…`), dwie budowy identyczne; zastępuje eboot A2 (`3e25be05…`). Nowe testy forka w kontenerze:
  `test_pw_overlay` (krótkie naciśnięcie i przytrzymanie, widok pada dla gry, wszystkie pozycje, klawiatura, składanie do
  ASCII); rozszerzone `test_pw_wine_sink` (migawka menu, licznik pytań), `test_pw_game_profile` (`[overlay]`, `DXVK_HUD`),
  `test_pw_wine_display` (`pw_input_switch_select`). Moduł nakładki w `native/` (rdzeń `src/` nie formatuje tekstu —
  `test_native_contract`). Brak nowych importów statycznych tytułu.
- `wine-ps5` (192 łatki): zmienione **tylko** `ntdll.prx` (klasa 1082 i sink menu; deskryptor z wywołaniami kontrolerów
  1–3), `libvulkan.prx` (eksport `pw_gpu_busy_ns`) i `x86_64-windows/wow64.dll` (przepuszcza klasę). Klasa jest stałą
  wspólnego nagłówka, nie nową nazwą w `winternl.h` — pierwsza wersja z nazwą w `winternl.h` zmieniała informacje
  debugowe ~50 modułów PE. Kontrole `build-wine-ps5.sh`: nazwy `pw_wine_set_menu`, `pw_wine_menu`, `pw_wine_menu_queries`
  i `pw_wine_set_pad_at`… w samym `ntdll.prx`, `pw_gpu_busy_ns` w `libvulkan.prx`. Druga budowa dała te same moduły (§3).
- Testy hosta: `tests/test_runtime19.py` (klasa `Patch0056`, kompiluje i uruchamia `test_pw_overlay` z łatki),
  przypięcia w `tests/test_runtime_build.py` (seria 0056, możliwość `overlay`, `pw_overlay_text.h` w teście parserów).

## 2c. Budowa (A4: M1)

- `runtime_build.py title`: `eboot.bin` `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` (fork 0042–0057,
  PW_BUILD_ID `cb331ec67014…`), dwie budowy identyczne; zastępuje eboot A3 (`4e6d9726…`). Nowy test forka w kontenerze
  `test_pw_base_layers` (parsowanie `PW_BASE_DIRS`, ścieżka pod `C:\windows`, plik warstwy w dowolnej pisowni, kolejność
  warstw, właściciel ścieżki, `pw_wine_prefix_base_dirs`, `pw_wine_prefix_layout`); rozszerzony `test_pw_game_profile`
  (`[prefix] base`, odmowy, `PW_BASE_DIRS` w `[debug] env`). Brak nowych importów statycznych tytułu.
- `wine-ps5` (193 łatki, seria `12250bd4…`): zmienia się **tylko** `x86_64-unix/ntdll.prx` (Wine 1083 w `file.c`; dwie budowy dały ten sam moduł);
  nagłówek `wine/ps5/files/pw_base_dirs.h` kopiowany do `dlls/ntdll/unix` (i do odcisku konfiguracji). Kontrola
  `build-wine-ps5.sh`: `PW_BASE_DIRS` i komunikat `wine-ps5: base layers=…` w `ntdll.prx`.
- `runtime_build.py components` + `template-overlay`: szablon `.19` `c11ebcda…` (1932 pliki = 1920 z `.15`–`.18` + 12 czcionek;
  `prefix-vcredist.reg` w `system.reg`, `prefix-fonts.reg` w `user.reg`; `template.json` → `thin`: 73 pliki własne,
  1859 plików warstwy, 375 712 784 B), dwa przebiegi dały ten sam zip. Nowe pobrania: `fonts-liberation_2.1.5-3_all.deb`,
  `liberation-fonts-2.1.5-LICENSE` (`runtime_build.py fetch`). `runtime_build.py` czyta `data.tar.zst` pakietu przez
  `compression.zstd` (Python 3.14).
- Testy hosta: `tests/test_runtime19.py` (klasy `Patch0057`, `Template19`), przypięcia w `tests/test_runtime_build.py`
  (seria 0057, możliwość `base_layers`, rejestry szablonu).

## 3. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0054-ps5steam-a-memory-and-frame-guard-5.1-7.1-sound-and-.patch` | `6d4ebe72d3dd11affa682a7cad687690218fa28230f794e5f3d490e4fea810b6` | Wine 1078–1080 |
| RADV `0010-wsi-videoout-120-Hz-output-the-player-asked-for-stay.patch` | `b4d5808c734fc5bd9f79c11f9928b44606f0fd953483ab390015f07b9182c29d` | PS5_Mesa `01d7057` + 10 → `ddb399b`, archiwum `6326cd45…` |
| `eboot.bin` | `cf6dfdef71e8ce8f343337167e43acecb77d17209191246452f67977102a6972` | fork 0042–0054, dwie budowy identyczne |
| `x86_64-unix/win32u.prx` | `accfeab9e40f6eb045ca8272025c4b3b5ed27b5edc0770b2fc57ce986ca72d2e` | Wine 1079/1080 |
| `x86_64-unix/wineps5.prx` | `aca9c3399ebf031a35bb3920038015cb9362e6119274bd05a5d359d4f277737c` | 7.1 w sterowniku |
| `x86_64-unix/libvulkan.prx` | `da70f0276acce4f4ee19544a1fc7520a0a0b0791b774cd3c46fdac4ad6572a71` | RADV 0010 |
| `x86_64-windows/mmdevapi.dll` | `368b9fec9a4f596a82f3dc42a3066f3f65a60b0b7c5edf4981c42fb24761425c` | Wine 1078, nowy w pakiecie |
| `i386-windows/mmdevapi.dll` | `fb8917527b4f00ce1177048883cc0e6c704117d65d360b2d1979de349fbb6db1` | Wine 1078, nowy w pakiecie |
| łatka `0055-ps5steam-up-to-four-controllers-and-the-controller-a.patch` | `6f67783d1858e48d312380e0ab1d0b43696cc4e8a35730ca0c2daaf04988935d` | Wine 1081 |
| `eboot.bin` (A2) | `3e25be0569e53e6e930e1e5fc44ab3dfe069ac56d6a8af850de98e5a65a87cda` | fork 0042–0055, dwie budowy identyczne |
| `x86_64-unix/ntdll.prx` | `3d4b80b97cca03fa704feacf39ac01f4bb14c6c4e1b8f4d9c1ffb37587a91f56` | sink: kontrolery 1–3 (0055) |
| `x86_64-unix/xinput1_3.prx` | `ed46fcf7af994e2098f45490d9ca0ee2fba5c140ad047a04e0eb0478a462b2b7` | raporty DualShock 4 (1081) |
| `x86_64-windows/xinput1_3.dll` | `b673b3f09cb23f79e5625d106bc6a3c0a21232ee1ffcb9f6c4c2cd5319ce4c40` | urządzenie DualShock 4 (1081) |
| `i386-windows/xinput1_3.dll` | `5ab35fce78345fe04467703cc24736c048fe3938cc67823eb4788357413c9823` | urządzenie DualShock 4 (1081) |
| `x86_64-windows/dinput.dll` | `6332f4c2f1c37116c1437b040a5415c3c525f49a842e92371bdb6f203250bd45` | buduje `unixlib.h` xinputa (A2) |
| `i386-windows/dinput.dll` | `b8e343ecf5327cb3791396db78acac80e5d1738ab510f1b37a9d839247e520cd` | buduje `unixlib.h` xinputa (A2) |
| `x86_64-windows/dinput8.dll` | `791b9396eb68d9a24cc4cd07ef3af7edb4c070db75027dca3551e01a50d858f1` | buduje `unixlib.h` xinputa (A2) |
| `i386-windows/dinput8.dll` | `22c851f11992caa3abf5a3a35230b2fe1a54ebb4bb0b95c1ddf705b3c1e585d7` | buduje `unixlib.h` xinputa (A2) |
| `x86_64-windows/windows.gaming.input.dll` | `bb7ee4241d5617085bbe235af21df652cfb8df1e15bc2112e4ac97e73b1c0224` | buduje `unixlib.h` xinputa (A2) |
| `i386-windows/windows.gaming.input.dll` | `37d7b2b707c8a47b5d09300d2885cf9f45a5ae8cab8d7e3801b17fc2b6ac2f72` | buduje `unixlib.h` xinputa (A2) |
| łatka `0056-ps5steam-an-in-game-menu-on-Options-Create-drawn-by-.patch` | `167520b89147cfc3c49e1117a0d9fb17ba1654428c116db052f6537f2412b8fa` | Wine 1082 |
| `eboot.bin` (A3) | `4e6d97266b8ddc6f0f4510cc56aebe4da0c3b10db70e51898e9414469b28cd5b` | fork 0042–0056, dwie budowy identyczne |
| `x86_64-unix/ntdll.prx` (A3) | `43330ee16837b2b1c2215505cd6187dc96c964e3961dbde553a541bcfe70b844` | 1082, sink menu, deskryptor |
| `x86_64-unix/libvulkan.prx` (A3) | `cebb64f923bb16a38ad8a76eb5ecb2132bd9d6126c480c7bd20583e8692bd888` | `pw_gpu_busy_ns` |
| `x86_64-windows/wow64.dll` | `f60d653da5c8a6b96805b55c4dc01665685c7f42a466fe91b6124da864b99dba` | 1082 |
| łatka `0057-ps5steam-read-only-Windows-base-layers-for-a-thin-pr.patch` | `8c620c2f4c31beb0c66e21c6bd2e60b5d14bca56b6f043abe325bdd6e1873715` | Wine 1083 |
| `eboot.bin` (A4) | `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` | fork 0042–0057, dwie budowy identyczne |
| `x86_64-unix/ntdll.prx` (A4) | `c2d461fd9d152975e88b75bcfe6c768c3a6b1a41e2056bf511a9463d6041f560` | 1083: warstwy bazowe |
| `ps5steam-template-0.2.0-ps5steam.19.zip` | `c11ebcda6741458ef3b1448718bb2333b37c32b057bd1964b90809d97b3b0d65` | 1932 pliki; `.18`: `a5294bc6…` |
| `fonts-liberation_2.1.5-3_all.deb` | `065c2ab1abc9108b17d401016dc594b79750904390f095845c93bb06e1153acc` | czcionki Liberation 2.1.5 (OFL-1.1) |

Seria Wine: 190 łatek, `c18bb77266eea8b1d1ee7120d98b083f538c64b233ab09cfb95c306968e0875b`; dwie budowy `wine-ps5` dały te same moduły.
Po A2: 191 łatek, `681afe0c4150d6494a290698e2940e3d4ce71ed8d60cd201cb84e95ca17bce53` (moduły A2 w tabeli wyżej).
Po A3: 192 łatki, `70abfc987cec45543ab171f7ef80449397db5328f199098fd8621ad446a4456f` (moduły A3 w tabeli wyżej).
Po A4: 193 łatki, `12250bd4d72aab0c73819fcad3cbfc8f1cec13366a6312f6354955574112e752` (moduł A4 w tabeli wyżej).
Pozostałe moduły bez zmian względem `.18`.

### 3a. Pakiet wydania `.19` (agent wydania, 2026-11-15)

Kolejność: `title` (ponownie, `31aef331…` = zamek) → `wine-ps5` (ponownie, seria `12250bd4…`, te same moduły) → `package`
(dwa przebiegi, ten sam zip). RADV (`ddb399b`), komponenty i szablon `.19` — z budów toru A (A1, A4), bez zmian.

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.19.zip` | `25138959dfc1c54e91e101dc5c8ec7bca7a888ddb4d7452542971267b5a29ee8` | 2395 plików, 786 804 133 B (zip 292 315 156 B); 544 pliki komponentów; dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `413b9409e4c89ea4dcebccba4534276bc0ca8d64da6679ad5bbd342cdda0e583` | 22 możliwości (`…vkd3d_env`, `memory_guard`, `audio_surround`, `refresh_120`, `players4`, `pad_playstation`, `overlay`, `base_layers`) |
| `eboot.bin` (wydanie) | `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` | fork 0042–0057 (= A4) |
| szablon `ps5steam-template-0.2.0-ps5steam.19.zip` | `c11ebcda6741458ef3b1448718bb2333b37c32b057bd1964b90809d97b3b0d65` | 1932 pliki |
| zamek `UPSTREAM-0.2.0-ps5steam.19.json` | `ec0765c71b1b2edaf6d43337b78b1e38ceab8c4000420e7865f2d627e3c3b768` | kopia `third_party/prospero-win/UPSTREAM.json` w `.toolchain/runtime/package/0.2.0-ps5steam.19/` |

Wdrożenie (rano, za zgodą; najpierw `--dry-run`):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST
```

Wycofanie do `.18` przez zamek (pakiet `93a14ed1…` i szablon `a5294bc6…` sprawdzone lokalnie przez `runtime_deploy.sources`):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.18/UPSTREAM-0.2.0-ps5steam.18.json
```
