# Runtime `0.2.0-ps5pcgl.39` — kod QR dla linków z gier Unity, stan VideoOut w logu 120 Hz, triggery i light bar w grze, programy od awarii, powiadomienia o przygotowaniu i zawieszeniu gry, czcionka CJK, Denuvo (eksperymentalnie)

[English version](en/RUNTIME_39.md)

Data: 2026-12-16 (noc 2026-12-15/16, zadania R, T, HP, OV, CJK, D; złożenie integratora, runda 2). Poprzednie wydanie:
[RUNTIME_38.md](RUNTIME_38.md). Zmieniają się tytuł (`eboot.bin`, host w tytule `pw.bin`), `ntdll.prx` / `ntdll.prx.elf`,
`win32u.prx`, moduły PE `ntdll.dll` (x86_64 i i386) i `wow64.dll` (łatki Wine **1267–1270**, **1290–1292**) oraz szablon
prefiksu (czcionka Noto Sans CJK SC i `prefix-cjk.reg`); `pw_child.elf`, RADV (`libvulkan.prx`), DXVK i VKD3D-Proton bez
zmian. Bez nowej możliwości (bitu). Aplikacja 1.4.5 (test) przypina `.39`.

| Łatka | Co |
| --- | --- |
| fork **0115** | łatka Wine **1267**: adres WWW otwierany przez `rundll32.exe url.dll,FileProtocolHandler` (gry Unity), `explorer.exe <adres>` albo `cmd /c start "" <adres>` trafia do kodu QR tytułu tak jak adres `winebrowser.exe` z łatki 1084 (§1) |
| fork **0116** | przy grze, która chce 120 Hz, nowa linia `PW_WINE64 120hz status` z kodami i częstotliwościami odświeżania `sceVideoOutGetOutputStatus` i `sceVideoOutGetResolutionStatus` — dowód do 120 Hz przez HDMI 2.0 (§2) |
| fork **0117** | triggery profilu (`trigger_rumble`/`trigger_resistance`) bez efektu na czas menu w grze i z powrotem po nim; pad, który wraca (ponowne połączenie, menu systemu), dostaje ponownie efekt triggerów i light bar; gra w trybie DualSense/PlayStation, która sama ustawia light bar, ma go na własność — kolor profilu/okładki nigdy go już nie nadpisuje (§2a) |
| fork **0118** | łatka Wine **1270**: program pomocniczy od zgłaszania awarii (np. `breakpad_server.exe` w Detroit: Become Human) albo diagnostyki, który gra uruchamia, kończy się od razu z uchwytami-zdarzeniami zamiast przejąć grę jako przekazanie launchera (§2b) |
| fork **0119** | kursor VideoOut pokazuje „Przygotowywanie gry {czas}”, dopóki gra nie zacznie pokazywać obrazu, i „Gra nie odpowiada” (z zamknięciem przytrzymaniem Options), gdy uruchomiona gra przestaje pokazywać klatki — tylko tytuł (§2c) |
| fork **0120** | łatka Wine **1268**: listowanie katalogów prefiksu z warstwami bazowymi z indeksem widzianych nazw zamiast przeszukiwania kwadratowego (§2d) |
| fork **0121** | łatka Wine **1269**: zastępcza czcionka CJK z szablonu (`PS5Fallback`) zostaje w `SystemLink`, gdy język gry zmienia stronę kodową; szablon ma Noto Sans CJK SC i `prefix-cjk.reg` (§2d) |
| fork **0122** | **eksperymentalnie**, tylko z `PW_SUD=1`: łatki Wine **1290–1292** — bezpośrednie wywołania systemowe Denuvo przez Syscall User Dispatch kstuff-ng (port PC5), osiem funkcji NT poza pustymi miejscami tablicy jądra (1291, dla każdej gry), rdzenie CPU gry (`PW_CPU_CORES`) (§2e) |

Numery: R — fork 0115–0116 z rezerwacji 0115–0119, Wine 1267 z 1267–1272, RADV 0017–0019 nieużyte (§2); T, HP, OV, CJK, D — łatki forka dostały przy eksporcie kolejne numery **0117**–**0122** (seria forka musi być ciągła; zarezerwowane 0120/0123 nieużyte). Łatki Wine: CJK 1268–1269, HP **1270** (u autora 1268 — przenumerowana przy składaniu, bo CJK też użył 1268), D 1290–1292; T i OV bez łatek Wine (zmiana tylko w tytule). Grupa H (przełączanie pada w grze, Wine 1280–1281) **nie weszła** do `.39`.

## 0. Kontrakt aplikacja ↔ runtime

Bez nowego bitu możliwości. Adresy z nowych programów idą tą samą
drogą co z 1084 (`pw_wine_open_url` w `ntdll.prx`), więc działają z każdą aplikacją, która włącza `[url] open` (tytuł woła
`pw_wine_set_url_open`). Nowa linia `120hz status` (tylko przy 120 Hz); aplikacja jej nie czyta.

Fork 0117 nie zmienia kontraktu: działa dla profili, które już mają `trigger_rumble`, `trigger_resistance` albo `light_bar`
(`ds_extras`). Aplikacja 1.4.5 pisze `light_bar = RRGGBB` także dla „Jak konsola” w kolorze okładki gry
([GAME_PAD.md](GAME_PAD.md) §9) — to już istniejący klucz `.5`. Fork 0118 (HP) i 0120–0121 (CJK) bez nowych kluczy; szablon `.39` ma nową czcionkę i `prefix-cjk.reg` w pakiecie
runtime'u — aplikacja 1.4.5 dopisuje go do istniejących prefiksów przy pierwszym starcie gry (część aplikacji). Fork 0119
(OV) czyta istniejące `[stall] text_first`/`text_frozen` i `PW_STALL_OVERLAY`. Fork 0122 (D, eksperymentalnie): zmienne
`PW_SUD=1` i `PW_CPU_CORES=4|6|8` przez `[debug] env`
(starszy runtime je pomija; aplikacja 1.4.5 dopuszcza grę z Denuvo dopiero od `.39`, po numerze wersji — słowo możliwości
jest pełne).

**Wycofanie** na `.38`: aplikacja 1.4.4 z hostem `.38` (§5). Aplikacja 1.4.5 przypina `.39` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`,
`src/runtime_pin_data.h`).

## 1. Kod QR dla adresów z `rundll32`, `explorer` i `cmd` (fork 0115, Wine 1267)

- **Dlaczego.** Próba 5 dokumentu porannego 2026-12-15: Art of Rally i 112 Operator (Unity, Epic) otwierają linki (Discord,
  YouTube) przez `Application.OpenURL`, czyli w Windows `rundll32.exe url.dll,FileProtocolHandler <adres>`. Łatka 1084 (`.20`)
  oddawała tytułowi tylko adres ze startu `winebrowser.exe` (ShellExecute), więc start kończył się odmową („process creation is
  not supported on PS5”), a `url summary` miało `taken=0` — bez kodu QR.
- **Zmiana.** `ps5_open_url` w `dlls/ntdll/unix/process.c` (to samo miejsce co 1084, przed przekazaniem gry i programami
  dozwolonymi 1160) rozpoznaje program po nazwie obrazu i czyta adres z jego wiersza poleceń według
  `wine/ps5/url/pw_url_cmd.h` (sama logika, test hosta `tests/test_pw_url_cmd.c`, kopiowany z `pw_url.h` do `dlls/ntdll/unix`
  przez `tools/build_wine_ps5.sh`):

  | Program | Rozpoznawane | Adres |
  | --- | --- | --- |
  | `winebrowser.exe` | jak 1084, bez zmian | ostatni argument, w cudzysłowie albo bez |
  | `rundll32.exe` | `url.dll` (`FileProtocolHandler`, `OpenURL` i ich nazwy A/W) albo `shell32.dll` (`ShellExec_RunDLL`, A/W); biblioteka z folderem albo bez, z `.dll` albo bez, w cudzysłowie; przecinek albo spacja przed nazwą funkcji; wielkość liter dowolna | reszta wiersza, para cudzysłowów zdjęta |
  | `explorer.exe` | dokładnie jeden argument | ten argument |
  | `cmd.exe` | przełączniki, potem `/c` albo `/k`, `start`, opcjonalny tytuł w cudzysłowie i przełączniki `start`; całe polecenie w cudzysłowie też | jedyny argument po nich; tylko pierwsze polecenie (do `&` albo `\|` poza cudzysłowem), `^x` poza cudzysłowem to `x` |

  Dla `rundll32`, `explorer` i `cmd` adresem jest tylko argument ze schematem (co najmniej 2 znaki przed `:` — nie litera
  dysku), więc `explorer.exe C:\Gry` dalej jest odrzucany po cichu. Adres idzie dalej drogą 1084: reguła ujścia (`pw_url_valid`:
  tylko `http`/`https`, host z liter, cyfr, kropek i myślników, drukowalne ASCII bez spacji, poniżej 512 bajtów — `file:`,
  `javascript:`, `ftp:`, `mailto:` odpadają) i jego liczniki `taken`/`refused` (`url summary` w logu tytułu liczy także te
  adresy). Wywołujący dostaje to samo co z 1084: uchwyty procesu i wątku to zdarzenia już ustawione (czekanie kończy się od
  razu), identyfikator klienta zero — gra nie wisi. Wiersz poleceń, którego UTF-8 mógłby się nie zmieścić w buforze 4 KiB,
  nie daje adresu (nigdy uciętego). Przełączniki `start` z wartością (`/d <folder>`, `/node`, `/affinity`, `/machine`) są
  pomijane razem z wartością. Każdy inny start tych programów jest odrzucany jak dotąd.
- **Logi** (bez adresu): dla `winebrowser.exe` linie 1084 z hostem bez zmian; dla pozostałych tylko stałe słowo programu:
  `wine-ps5: rundll32: a web address went to the title, as a program that started`. Każdy odrzucony start (po przeglądzie
  `.39`) zapisuje jedną stałą linię ze słowem programu (`rundll32`, `explorer`, `cmd`, `winebrowser` albo `program` dla
  każdego innego obrazu — nigdy jego nazwa ani wiersz poleceń) i numerem powodu: `wine-ps5: rundll32: a start refused,
  reason 1` (0 nie program adresów, 1 brak adresu, 2 za długi, 3 adres, którego tytuł nie pokazuje, 4 tytuł nie przyjmuje
  adresów, 5 brak uchwytów) — próba pokaże, którą drogą poszła gra.
  `docker/runtime/build-wine-ps5.sh` sprawdza w `ntdll.prx` napisy `fileprotocolhandler` i linię przyjęcia oraz uruchamia
  `test_pw_url_cmd` razem z innymi testami hosta forka.
- **Testy hosta** (`test_pw_url_cmd`, ASan/UBSan): rozpoznanie programu (ścieżki, wielkość liter, podobne nazwy), wszystkie
  warianty `rundll32` (cudzysłowy, spacje, tabulatory, przecinek ze spacją, `url` bez `.dll`, ścieżka do DLL, A/W), inne
  funkcje i biblioteki (`InetIsOffline`, `Control_RunDLL`, `OpenAs_RunDLL`, `setupapi`), `explorer` (folder, `/select`, dwa
  argumenty, litera dysku), `cmd` (tytuł, przełączniki, przełączniki z wartością, polecenie w cudzysłowie, `&`, `^&`, sam
  tytuł, dodatkowe argumenty),
  reguła 1084 dla `winebrowser`, odrzucone schematy (`file:`, `javascript:`, `ftp:`, `mailto:`, `data:`, `steam:`), najdłuższy
  adres i o bajt za długi, za długi wiersz, mały bufor, `NULL`.

## 2. 120 Hz przy HDMI 2.0: stan wyjścia VideoOut w logu (fork 0116)

> **Wynik próby 2026-12-17 i decyzja:** z deklaracją `attribute3` 0x80040 w `param.json` tytułu PPSA99587 (zip próbny, ponowna rejestracja `reregister --mode meta`) monitor Gigabyte przez HDMI 2.0 dostał **`presenting at 119.88 Hz`** (wcześniej `refused (0x80290016)`); menu zostało przy 59,94 Hz (`res_refresh=3`), licznik FPS w grze do 120. Deklaracja weszła do wydania 1.4.5 (`packaging/sce_sys/param.json`). Istniejące instalacje po aktualizacji mogą wymagać ponownej rejestracji tytułu, żeby konsola przeczytała nowy `param.json`. Automatyczne 1440p/1080p — niepotrzebne w tej próbie, zostaje w backlogu do potwierdzenia na innych wyświetlaczach.

- **Problem.** Próba 4 dokumentu porannego 2026-12-15 (monitor Gigabyte przez HDMI 2.0, bez VRR): tytuł zapisał
  `120hz wanted=1 from=profile output=supported` (`sceVideoOutIsOutputSupported(15)` = 1), a RADV
  `119.88 Hz refused (0x80290016)` — gra została w 59,94 Hz.
- **Co mówią pomiary innych.** PS5_Vulkan (`docs/HARDWARE_FINDINGS.md`, wpis 2026-10-10, zmierzone na konsoli) i model
  AnyPS5 (`libSceVideoOut`, `Output.cpp`): `IsOutputSupported(15)` odpowiada 1 bez względu na deklarację tytułu;
  `ConfigureOutput(15)` daje **`0x80290016`, gdy `param.json` tytułu nie deklaruje 120 Hz** (`attribute3` bez `0x80040`), a
  `0x80290019`, gdy wyjście nie ma formatu 120 Hz (konsola w 1080p: wtedy też `IsOutputSupported` = 0). Z deklaracją, przy
  rozdzielczości konsoli 1440p, konsola sama przełączyła sygnał na 1440p 119,88 Hz i tryb 15 przeszedł (119,9 kl./s) —
  wywołanie zmieniające rozdzielczość nie jest potrzebne (i żadne nie jest znane). `GetResolutionStatus` podaje 3840×2160 przy
  każdej rozdzielczości konsoli; różni się jego identyfikator odświeżania (3 = 59,94 Hz, 13 = 119,88 Hz).
- **Wniosek.** Standardowy `param.json` PPSA99587 ma `"attribute3": 0` (także kafelki, `src/psfwd_tile.c`). RADV 0008 przy
  `PW_PC5_HIGH_REFRESH=1` uznaje tytuł za deklarujący obsługę 120 Hz, więc najbardziej prawdopodobną przyczyną odmowy trybu 15
  jest brak deklaracji tytułu. Automatyczne przełączanie awaryjne na 1440p/1080p odłożono. Rezerwacja łatek RADV 0017–0019
  pozostała wolna. Logika 40 kl./s, `refresh_120` i `PW_FPS_LIMIT` korzysta z faktycznie wybranego odświeżania.
- **Zmiana (tylko diagnostyka, propozycja A).** Gdy gra chce 120 Hz — i tylko wtedy — tytuł czyta
  `sceVideoOutGetOutputStatus` i `sceVideoOutGetResolutionStatus` (tylko odczyt, każde do własnego zerowanego bufora 64 B;
  dekodowanie w `native/pw_videoout_status.h`, test hosta `test_pw_videoout_status`) i zapisuje jedną linię liczb:
  `PW_WINE64 120hz status out_rc=0x00000000 out_resolution=N out_refresh=N res_rc=0x00000000 res_size=3840x2160 res_refresh=N`.
  Odmowa wywołania zostawia swój kod, a jej pola są 0. Start bez 120 Hz nie wywołuje żadnej z tych funkcji.
- **Propozycja B (zatwierdzona do próby).** Pakiet `dist/release/PPSA99587-1.4.5-hz120-test.zip` (build `780d0255ab33`)
  deklaruje 120 Hz przez `"attribute3": 524352` (`0x80040`) w `sce_sys/param.json`. Wartość `0x200` powoduje błąd
  `sceVideoOutOpen` (`0x80290001`). VRR (`0x40000`) wymaga osobnej próby. Zamknij aplikację, zachowaj kopię
  bieżącego folderu tytułu poza `/data/homebrew/`, rozpakuj ZIP i zastąp cały folder `/data/homebrew/PPSA99587/`. Zarejestruj
  tytuł ponownie przez ShadowMountPlus, aby konsola odczytała `param.json` przy instalacji. Dane aplikacji pozostają w
  `/data/ps5pcgamelauncher/`. Wariant standardowy i próbny mają ten sam `contentVersion` (`01.004.005`), więc aktualizator
  w aplikacji nie przełącza między nimi. Powrót do wariantu standardowego wymaga tej samej ręcznej reinstalacji z
  `dist/release/PPSA99587-1.4.5-test.zip`.
  Wynik na konsoli jest jeszcze nieznany. Próba obejmuje monitor HDMI 2.0 w trybach Automatycznie, 1440p i 1080p, ewentualne
  przełączenie sygnału już przy starcie menu, zachowanie z wyłączonym wyjściem 120 Hz oraz menu, nakładkę i klawiaturę
  na telewizorze 60 Hz i 4K@120.

### 2a. Triggery profilu w menu w grze i pad, który wraca (fork 0117)

- **Dlaczego.** Backlog „Light bar z koloru okładki lub obrazu, emulacja triggerów adaptacyjnych w trybie Xbox” (PC5). Opór
  albo wibracja triggerów z profilu (`.5`) zostawały na L2/R2 także w menu w grze (Options + Create), a pad, który połączył się
  ponownie (albo wrócił z menu systemu), tracił efekt i kolor light bara — runtime ustawiał je tylko przy otwarciu pada.
- **Zmiana.** `pw_trigger_extras_pause` zdejmuje efekt przy otwarciu menu i wysyła efekt z tej chwili przy zamknięciu
  (wibracja gry jest w tym czasie śledzona, nie wysyłana); `pw_trigger_extras_again` wysyła go ponownie, gdy pad wraca.
  `pw_pad_extras_back` rozpoznaje powrót (stan „połączony” po „odłączony” albo „system”, nigdy pierwszy odczyt).
  Light bar ma właściciela (`PwLightOwner`, decyzja użytkownika 2026-12-15): gra w trybie `dualsense` albo `playstation`,
  która zapisze light bar w raporcie wyjściowym, zmienia kolory dowolnie, a kolor profilu (także kolor okładki z aplikacji)
  nie jest już wysyłany — ani po powrocie pada (wtedy ostatni kolor gry), ani po menu w grze, przełączeniu czy odtworzeniu
  urządzenia. Do tej chwili i w każdym innym przypadku: kolor profilu od otwarcia pada (widoczny także przed pierwszym
  raportem gry — zaakceptowane). Efektów triggerów gry runtime nie dotyka.
- **Log.** `PW_WINE64 light_bar=set status=…` przy otwarciu pada (od `.39` bez koloru), `PW_WINE64 trigger extras=menu|resume|again` (pierwsze wysłanie albo błąd), `PW_WINE64 light_bar again status=…`
  przy błędzie, przy końcu `PW_WINE64 pad extras backs=<n> menu_pauses=<n> game_light=<n>` (tylko liczby).
- **Testy.** `test_pw_wine_display` (`test_trigger_extras_menu_and_back`, `test_light_owner` — m.in. pięć kolejnych kolorów
  gry bez żadnego naszego pomiędzy) na Macu (clang, ASan/UBSan) i w obrazie Wine
  (clang-18); obiekty `native/wine64_main.c` i `native/pw_wine_display.c` skompilowane kompilatorem PS5 z `-Werror`
  (wolumin `ps5steam-runtime-title-work`, tylko do odczytu). `test_runtime39.py` (klasa `Patch0117`).

### 2b. Programy pomocnicze od awarii nie przejmują gry (fork 0118, Wine 1270)

- **Dlaczego.** Detroit: Become Human (Steam) uruchamia przy starcie `breakpad_server.exe`. Przekazanie launchera (Wine 1069)
  brało go za grę i zastępowało nim właściwą grę; profil zapisywał zły plik wykonywalny, następny start kończył się
  w pomocniku.
- **Zmiana.** `ps5_open_url`/hand-off w `dlls/ntdll/unix/process.c`: po sprawdzeniu pliku przez Wine program o nazwie
  rozpoznanego pomocnika od zgłaszania awarii lub diagnostyki (reguła nazw `wine/ps5/ntdll/pw_handoff_helper.h`, nazwa
  bazowa UTF-16 bez wielkości liter: m.in. breakpad, crashpad, CrashReporter, BugReport, ErrorReporter,
  WargamingErrorMonitor, DxDiag) kończy się od razu jak w 1267: wywołujący dostaje dwa uchwyty-zdarzenia już ustawione,
  gra działa dalej. Instalatory i procesy Chromium zostają przy regułach Wine 1160.
- **Log.** `wine-ps5: helper: count=1` (albo `count=0`, gdy nie udało się zrobić zdarzeń) — bez nazwy programu.
  `build-wine-ps5.sh` sprawdza tę linię w `ntdll.prx` i uruchamia test hosta `test_pw_handoff_helper`.
- **Numer.** U autora łatka Wine 1268; przy składaniu przeniesiona na **1270** (CJK zajął 1268/1269): nazwa pliku i temat
  łatki forka.

### 2c. „Przygotowywanie gry” i „Gra nie odpowiada” na kursorze VideoOut (fork 0119)

- **Dlaczego.** Gry z długim pierwszym wczytaniem (Warcraft III: ok. 25 s czarnego ekranu po pierwszym obrazie) i gry, które
  przestają pokazywać klatki, wyglądały jak zawieszona konsola.
- **Zmiana (tylko tytuł: `native/pw_stall.{c,h}`, `native/wine64_main.c`).** Kursor VideoOut pokazuje licznik przygotowania od
  startu; przy statystykach flipów RADV licznik i kółko czekają na dwa udane flipy łańcucha wymiany albo klatkę GDI gry
  (pojedynczy flip przy tworzeniu urządzenia nie wystarcza). Drugi flip uzbraja ostrzeżenie po 10 s bez klatek; kolejne
  flipy je odsuwają. Teksty z istniejących `[stall] text_first` / `text_frozen` z `{time}` (aplikacja je tłumaczy),
  zapasowo PL/EN; panel 64×64 z marginesem, „Trzymaj Options, by zamknąć” — przytrzymanie Options przez sekundę przy
  widocznym ostrzeżeniu zamyka grę istniejącą drogą Alt+F4. Menu i kod QR mają pierwszeństwo, ostrzeżenie przed HUD-em
  wydajności. `PW_STALL_OVERLAY=0` wyłącza powiadomienia.
- **Log i testy.** `PW_WINE64 stall cursor on=vulkan|title rc=N`. Test hosta `test_pw_stall` (długie wczytanie, wznowienie,
  przejście GDI, język, marginesy, przytrzymanie Options) — w budowie tytułu.

### 2d. Czcionka CJK w szablonie i szybsze listowanie katalogów (fork 0120–0121, Wine 1268–1269)

- **Dlaczego.** Gry chińskie, japońskie i koreańskie pokazywały kwadraty zamiast znaków (brak czcionki CJK w prefiksie).
  Listowanie dużych katalogów w cienkim prefiksie (prefiks + warstwy bazowe, łatki 1050/1083) było kwadratowe.
- **Szablon.** Noto Sans CJK SC Regular 2.004 (OFL-1.1, jeden plik OTF 16 437 364 B, `2c76254f…`, licencja `6a73f954…`;
  `components.cjk_fonts` w locku) w `drive_c/windows/Fonts/`, rejestracja i łącza zastępcze z `docker/runtime/prefix-cjk.reg`
  (`Fonts`, `FontLink\SystemLink` jako `REG_MULTI_SZ`, `FontSubstitutes`: MS Gothic, MS UI Gothic, SimSun, Gulim, Meiryo,
  Microsoft YaHei), wpisane w `system.reg` szablonu (`build.template.registries`); plik `.reg` jedzie w pakiecie runtime'u, a
  aplikacja dopisuje go do istniejących prefiksów (część aplikacji, diagnostyka 855 etapy 12–14). Nota licencyjna:
  `THIRD_PARTY.md`.
- **Wine 1269** (win32u): przy przepisywaniu domyślnych łączy systemowych po zmianie strony kodowej (`LC_ALL` gry) dopisuje
  łącze `SystemLink\PS5Fallback\Link` z szablonu po czcionkach preferowanych dla języka.
- **Wine 1268** (ntdll): przy scalaniu listy katalogu z warstw wspólny indeks nazw (bez wielkości liter) zamiast przeszukiwania
  listy dla każdego kandydata; indeks tylko na czas scalania, przy braku pamięci stara droga. Pomiar na hoście: 12 000 nazw
  5,25 s → 3,9 ms. Nagłówek `wine/ps5/files/pw_dir_name_index.h`, test hosta `test_pw_dir_name_index`.
- **Przy składaniu** zdjęte zmiany `PUBLICATION_ALLOWLIST.txt` forka z obu łatek (lista z wydania v0.2.0; w kolejności
  budowy Wine, po `upstream-patches/`, nie nakładały się, a żadna inna łatka forka jej nie zmienia).

### 2e. Eksperymentalnie: bezpośrednie wywołania systemowe Denuvo przez SUD kstuff-ng, rdzenie CPU (fork 0122, Wine 1290–1292)

**Eksperymentalne** — działa tylko z `PW_SUD=1` (opcja gry, domyślnie wyłączona) i testową wersją kstuff-ng z SUD (PR #9,
niescalony); bez nich `.39` zachowuje się jak bez tej łatki (poza 1291, niżej). Po czwartej rundzie przeglądu: zamknięcie
przy odmowie kstuff-ng po rejestracji wątku (`wine-ps5: sud: a thread could not be registered … (exit code 93)`, w aplikacji
powód sesji `sud-refused`), sonda w dwóch pytaniach (QUERY i nieznany tryb 3), cofanie wątku przerwanego w trampolinie. Piąta i szósta runda (klony `b527375`, `1777fdb`) usuwają ryzyka zawieszenia i niepotrzebnego SIGKILL przy wyjściu procesu i przy odmowie,
wskazane w ostatnich przeglądach Codexa (szósta: zapasowy zapis na stderr bez blokowania, watchdog nie kończy pracy za wcześnie) (szczegóły w [DENUVO.md](DENUVO.md)).

- **Dlaczego.** Denuvo Anti-Tamper czyta numer wywołania z kodu `ntdll` i wykonuje własną instrukcję `syscall`. Jądro PS5
  odrzuca `syscall` spoza `libkernel`, gra kończy się CE-108255-1 około 2 s po starcie (DEATHLOOP, zgłoszenie #4; Maneater
  u Playden). kstuff-ng (PR #9, jeszcze niescalony) ma Syscall User Dispatch: taki `syscall` z zarejestrowanego wątku
  trafia do procedury obsługi w procesie.
- **Zmiana.** **Wine 1290** (port PC5 Wine 1058 + 1069, autor youss17x zachowany, LGPL): tylko z `PW_SUD=1` — raz na proces
  zapytanie QUERY (wykrycie: tylko odpowiedź 0/1 różna od pid rodzica = kstuff-ng z SUD, inaczej nic nie jest włączane,
  jedna linia z powodem); potem każdy wątek Windows rejestruje się z zakresem kodu `libkernel`, selektorem
  `syscall_dispatch` i procedurą, która buduje ramkę jak linuksowy SIGSYS Wine i wchodzi do dyspozytora wywołań Wine
  (numery, granice i `STATUS_INVALID_SYSTEM_SERVICE` — Wine'a; `RESTORE_FLAGS_INSTRUMENTATION` jak na Linuksie).
  **Wine 1291** (PC5 1064/1072/1075/1083): osiem funkcji NT przeniesionych z numerów, które w tablicy jądra PS5 są puste
  (kstuff-ng ich nie przekierowuje) — **dla każdej gry**, nie tylko z opcją; programy wołające przez `ntdll` nie widzą
  różnicy. Zostaje decyzją użytkownika (2026-12-15): bez niej opcja Denuvo byłaby bezużyteczna. Zmieniają się przez nią
  także PE `ntdll.dll` i `wow64.dll`. **Wine 1292** (nasza, pomysł PC5): `PW_CPU_CORES=4|6|8` zmniejsza liczbę rdzeni, którą
  widzi gra (nigdy ponad CPU procesu; maski podążają za liczbą, bez przypinania wątków), gdy `WINE_CPU_TOPOLOGY` nie jest
  ustawione. Reguły: `wine/ps5/sud/pw_sud.h` (test hosta `test_pw_sud`).
- **Kontrakt.** Zmienne z rodziny `PW_` (przekazywane przez każdy tytuł, starszy je pomija) — bez bitu możliwości.
  Aplikacja 1.4.5 pisze je jako `[debug] env` z opcji gry „Denuvo: bezpośrednie wywołania” i „Rdzenie CPU”, a grę
  z Denuvo dopuszcza tylko przy runtime `0.2.0-ps5pcgl.39` lub nowszym — opis: [DENUVO.md](DENUVO.md).
- **Uwaga.** Bez testowego kstuff-ng z SUD (PR #9) opcja daje tylko linię z powodem odmowy (fail closed). Każde wywołanie
  systemowe procesu przechodzi wtedy przez kstuff — spadek wydajności (Playden: Cyberpunk 2077 9 zamiast 35 kl./s), stąd
  opcja na grę, domyślnie wyłączona. Gry z Denuvo w Steam z aktywacją online dalej się zatrzymają (emulacja offline).

## 3. Testy

Testy hosta forka (Mac, clang, ASan/UBSan, z drzewa forka na commicie budowy `2674570f…`, klasa `ForkHostTests`):
`test_pw_url_cmd`, `test_pw_url`, `test_pw_wine_sink`, `test_pw_videoout_status`, `test_pw_wine_display`,
`test_pw_handoff_helper`, `test_pw_stall`, `test_pw_dir_name_index`, `test_pw_sud`. Budowa Wine uruchamia testy hosta Wine
w `host_tests.log` (także `test_pw_handoff_helper`, `test_pw_dir_name_index`, `test_pw_sud`), budowa tytułu — testy hosta
tytułu (m.in. `test_pw_stall`, `test_pw_wine_display`). Testy kopiowania nagłówków forka (`test_build_wine_ps5.py`,
`test_build_host_wine_staging.py`) przez `test_runtime23`. `fork.py check --wine`: 121 łatek, każda się nakłada (także po
`upstream-patches/`). Testy projektu: `tests/test_runtime39.py` i pozostałe `test_runtime*` — wyniki w notatkach weryfikacji.

## 4. Budowy

Złożenie integratora, runda 2 (2026-12-16, 03:00–04:50; D w szóstej rundzie od 04:35): R (0115–0116) + T (0117) + HP (0118) + OV (0119) + CJK (0120–0121)
+ D (0122, eksperymentalnie); bez H. Moduły Wine: ostateczna budowa (D, runda 6) w jednym przebiegu; obie wcześniejsze serie (D runda 4 i 5) dały po dwa przebiegi o identycznych `SHA256SUMS`; tytuł, host w tytule,
szablon, pakiet i wydanie —
jeden przebieg (bez porównania powtarzalności). Szablon zbudowany na nowo (`template-overlay`): ten sam zip
`61054e27…` co w niezależnej budowie hosta grupy CJK.

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| bump | `python3 scripts/runtime_build.py bump` (R), potem wpisy 0117–0122 w locku ręcznie i `unpin` | `0.2.0-ps5pcgl.38` → `0.2.0-ps5pcgl.39`, 121 łatek forka (0115–0122) |
| moduły Wine | `python3 scripts/runtime_build.py wine-ps5` (×1; wcześniejsze serie ×2, identyczne) | seria 288 łatek `1c7cd8103bcdc1aa0eb66f17eab661f0bb89d9de9d7b116a63eada9381ded557` (`.38`: 281, `401d003b…`); 6 modułów zmienionych (tabela niżej; stare pod `previous_modules_sha256["0.2.0-ps5pcgl.38"]`, ręcznie); `libvulkan.prx`, `xinput1_3`, `dinput` i reszta jak w `.38`; testy hosta Wine OK, napisy 1267, 1270, 1290/1292 sprawdzone przez `build-wine-ps5.sh` |
| tytuł | `python3 scripts/runtime_build.py title` | `eboot.bin` `7b94ff02f378bb9d717f41678974f78b98076a3350e87df48f9d078093cf6a7a`, build id `2674570f299a228ea31a86db59fb2c20e05fc822` (121 łatek); `pw_child.elf` bez zmian (`d9f18517…`); testy hosta tytułu OK |
| host w tytule | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `3b6f18e4b20f0a6590464ea20711e9ae7f31599d10da3362053e0f3beccc2c50` (354 751 B) |
| szablon | `python3 scripts/runtime_build.py template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.39.zip` `61054e2735771d800c64f549012422f76ac08ea3b1bd5a0b97c6ec3ae4e93de9` (1934 pliki: te z `.38` + czcionka i licencja CJK; `system.reg` z `prefix-cjk.reg`) |
| przypięcie | `python3 scripts/runtime_build.py pin --derivation … --changed …` | `eboot.bin`, build id, `pw_child.elf`, szablon, `checks.runtime_0.2.0-ps5pcgl.39` (seria 288); kopia locka `.toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json` (ręcznie, jak `.38`) |
| pakiet in-title | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.39.zip` `f2a48e05fd3201d94af6dc2edc255e108597b89903be3face84728f017f1eed5` (2493 pliki, z `prefix-cjk.reg`) |
| wydanie (lokalnie) | `python3 scripts/runtime_build.py publish` | `dist/release/runtime-0.2.0-ps5pcgl.39/` (nie wysłane), tabela niżej; `src/runtime_pin_data.h` wygenerowany na nowo, `src/runtime_prospero.h` przypina `.39` |
| sprawdzenie | `python3 scripts/runtime_build.py verify --locks-only` | OK |

| Moduł | Rozmiar | SHA-256 |
| --- | --- | --- |
| `x86_64-unix/ntdll.prx` | 896 706 B | `18c121554854fceaa38fb390a72f9d7bc72ce7356ce8d7001f3b73a920801fa8` |
| `x86_64-unix/ntdll.prx.elf` | 1 020 516 B | `1a7cf84b238641db4616296ffcdf6e8f67dd223f3f93949d79ff4f03b6ec8947` |
| `x86_64-unix/win32u.prx` | 2 460 722 B | `1fb7a97a340250b3a5e9fe2ee237faaee8326749222b45c5817b81e2f50dcb45` |
| `x86_64-windows/ntdll.dll` | 4 804 521 B | `dfffc67a332410521bd2d6dfb45082c836aa384ebb10e7aec75651e4b0834943` |
| `i386-windows/ntdll.dll` | 3 793 470 B | `aa7215e8d7068dd8654eaae8ed7ccbf193b0dae5220a5217574560299af6e522` |
| `x86_64-windows/wow64.dll` | 1 588 722 B | `2f8abf54f7652ecba216edde2989ca09a1f0845597e5a98049a5a163499b9d1c` |

| Plik | Rozmiar | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.39.zip` (bez `pw.bin`; 2504 wpisy zipu) | 374 205 345 B | `6aa4e8c8b10e1200e36cae679cac483557229f83b376de4fdc1ee7ab3ba06733` |
| `ps5pcgl-template-0.2.0-ps5pcgl.39.zip` (1935 wpisów, 1934 pliki + `template.json`) | 150 526 684 B | `2c428226cd9906a6a3fe73653601cdda11dffdfd73cf590d8eed18d0f0901fcd` |
| `ps5pcgl-runtime.json` (manifest) | 500 700 B | `bff1acba793c94fe51550762a7ea0da2426832dba1d38bf1704f7f01a2966759` |
| `template.json` szablonu | — | `0151b1b39c39d3738f425c33e37f6a8c65d15fba0c9db5e810a140f8e17d5b3f` |
| `pw.bin` (do zipu aplikacji) | 354 751 B | `3b6f18e4b20f0a6590464ea20711e9ae7f31599d10da3362053e0f3beccc2c50` |
| `SOURCES.txt` | 23 275 B | `5ecfe70fc7ba2fed7c674e2fca0dd24bf3b10241a528c82acc21be6c8908e337` |
| `release.json` | 1 532 B | `e7c94da5171ea6cbe320a773271ba524168a5bb2eb3ad2df230a1f1018ef13c5` |
| kopia locka `UPSTREAM-0.2.0-ps5pcgl.39.json` | — | `392d78483532d5634980534bd398daa5a3afc469d95d3914db36a28a5f065464` |

**Przed wydaniem aplikacji 1.4.5 musi być opublikowane wydanie GitHub `runtime-0.2.0-ps5pcgl.39` z 6 zasobami** (folder wyżej
bez `pw.bin`, który idzie do zipu aplikacji).

| Łatka | SHA-256 |
| --- | --- |
| fork 0115 | `9bd7fb2df2cb6cbb77055bf235fe18397b9b253f06ec25db2ee3c7e49fd407d3` |
| fork 0116 | `1449b5614cbcc9c149cebee33491fc33119919b966f5feef13ec6b9f585979ad` |
| fork 0117 | `ac8a2653d5e009a4427ab8d0348af29e84548630b19df691c51fedd1f4ab526c` |
| fork 0118 | `033b004846a8ab600b7dea87b29b4cc457cafb2de2a52aaa2cc864cb5736bdce` |
| fork 0119 | `f4e7395ba834fb484f892c78bd90612fec53a269e72df88b9e1ca8d2fc41daf3` |
| fork 0120 | `1b71ee348db86addec33df540877a6d3a89e1afb2d599e7eb59d115a352da423` |
| fork 0121 | `a65f00e52e62423644cdae626fc12d1cddc81d44696d22693828ac3f54bd9880` |
| fork 0122 | `74ba557adef56278d47886d8bcff8d3294a3c0cd4873be09fd4c3ddc30d57109` |
| Wine 1267 | `09df80c6de1f4235df1585c122e13a36638f5cb6466d462f56fc55d521d794d3` |
| Wine 1268 | `bd4251e4509efb690d049be91b6c205a1ba53ca65e1bcfaf126dadac08b7e879` |
| Wine 1269 | `054f25e50815f4f704d0908d83984a1e2c9df256e4cf92921b8566a9c7002170` |
| Wine 1270 | `99b7c1110f4480bf3ee95c029d0783ae1e3fab549ce07cc14c4c887904e630f8` |
| Wine 1290 | `9aac00d71e9f02ae436245527998f0d7b3b2e968fa61b9e55eb8e106bb1595c2` |
| Wine 1291 | `a4d029065aae991ff282d276cc07ba2cfc8e36c006f2ef714df119ba201a333e` |
| Wine 1292 | `15e35a17660920b5cdb296d78e99bb64db8e828e635f3a62177bbc0f0b9032e8` |

## 5. Próba na konsoli i wycofanie

Próby (prywatne notatki weryfikacji, niepublikowane): link Discord/YouTube w Art of Rally → kod QR (`url summary taken=1`, linia
`wine-ps5: rundll32: a web address went to the title`; inaczej linia `a start refused, reason N` mówi, którą drogą poszła
gra); to samo w 112 Operator; 120 Hz na monitorze HDMI 2.0 (linia `120hz status` przy rozdzielczości konsoli Automatycznie,
1440p i 1080p — kody i identyfikatory odświeżania); 120 Hz na telewizorze 4K@120 bez zmian; regresja menu, nakładki,
klawiatury ekranowej i kodu QR logowania Epic (`winebrowser`). Powtórzyć próby 120 Hz po ręcznej instalacji wariantu B (§2).

Próby T, HP, OV, CJK, D (te same prywatne notatki, osobne dla każdej grupy): gra Xbox z „Triggery: opór” 50 % — menu w grze zdejmuje
opór, zamknięcie go przywraca, pad wyłączony i włączony w grze oraz powrót z menu systemu (PS) przywracają opór i kolor
light bara, gra DualSense ustawiająca light bar zachowuje swoje kolory (linia `pad extras backs=… menu_pauses=…
game_light=…`); Detroit: Become Human z profilem, który zapisał `breakpad_server.exe` — dwa starty do menu (`wine-ps5: helper: count=1`);
Warcraft III (długie pierwsze wczytanie: „Przygotowywanie gry” do drugiego flipu), Beyond: Two Souls PL/EN, zawieszony obraz
i zamknięcie przytrzymaniem Options; gra japońska/chińska/koreańska w nowym prefiksie i w prefiksie z `.38` (znaki zamiast
kwadratów, drugi start, `LC_ALL` inny niż angielski), czas listowania dużego katalogu; opcja Denuvo (eksperymentalna) w zwykłej grze bez wpływu, DEATHLOOP
z opcją i zwykłym kstuff (linia odmowy, powód 4), z testowym kstuff-ng z SUD (linie „answers”/„on”, czy gra mija
`.rdata`), Planet Coaster (zatrzymanie na aktywacji online), rdzenie CPU 4/8 (linia), wycofanie na 1.4.4.

Wycofanie na `.38` to aplikacja **1.4.4** z jej hostem, nie sam runtime: 1.4.5 przypina `.39` i uruchamia `/app0/pw.bin` `.39`.

1. Przywrócić 1.4.4 z jej zipu (`PPSA99587-1.4.4-test.zip`, host `.38` `pw.bin` `b45e44b9…`), potem `package/` i
   `manifest.json` do `.toolchain/deployed/PPSA99587/` (skill `app-change`, „Rollback”).
2. Runtime `.38` zostaje na konsoli (`pw-0.2.0-ps5pcgl.38`, `runtime/template/0.2.0-ps5pcgl.38`). Tylko gdy jego pliki trzeba
   wgrać ponownie — zawsze z `--in-title`:

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json
```

3. Sprawdzić: Ustawienia pokazują runtime `0.2.0-ps5pcgl.38` jako gotowy; uruchomić jedną grę i przejrzeć `session-N.log`.

Poprzedni tytuł `.38`: `eboot.bin` `a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec`. Aplikacja 1.4.4 na `.38`
działa jak przed tą nocą (linki z gier Unity bez kodu QR).
