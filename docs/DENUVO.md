# Denuvo: bezpośrednie wywołania systemowe i rdzenie CPU (1.4.5, runtime 0.2.0-ps5pcgl.39)

[English version](en/DENUVO.md)

Dwie opcje gry w „Profil gry → Opcje runtime”, obie domyślnie wyłączone:

- **„Denuvo: bezpośrednie wywołania”** (Wyłączone / Włączone) — dla gier z Denuvo Anti-Tamper, które na PS5 zamykają się zaraz
  po starcie (CE-108255-1). Wymaga **kstuff-ng z Syscall User Dispatch (SUD)** załadowanego zamiast zwykłego kstuff.
- **„Rdzenie CPU”** (Automatycznie / 4 / 6 / 8) — ile procesorów widzi gra.

Odbiór na konsoli: `DENUVO_VERIFICATION.md` (niepublikowane). Zapis w profilu: [GAME_PROFILES.md](GAME_PROFILES.md).

## 1. Dlaczego gry z Denuvo się zamykają

Denuvo nie woła części funkcji przez eksporty `ntdll.dll`. Odczytuje numer wywołania systemowego NT z kodu `ntdll`
(`mov r10,rcx; mov eax,N; …`) i wykonuje własną instrukcję `syscall` z własnej sekcji programu (zwykle RWX, bez nazwy).
W Windowsie to zwykłe wywołanie NT. Wine na Linuksie przechwytuje je mechanizmem jądra Syscall User Dispatch: `syscall` spoza
kodu Wine kończy się sygnałem SIGSYS, a Wine wykonuje funkcję NT. Jądro PS5 (FreeBSD/Prospero) takiego mechanizmu nie ma
i odrzuca każdy `syscall` spoza `libkernel`, więc tytuł kończy się błędem CE-108255-1. Tak wygląda zgłoszenie DEATHLOOP
(issue #4, Epic): crash zaraz po tym, jak gra przełącza własną sekcję `.rdata` na tylko do odczytu, czyli gdy Denuvo kończy
rozpakowywanie i wykonuje pierwsze bezpośrednie wywołanie. Playden opisuje ten sam kod dla gry Maneater bez SUD. Potwierdziła
to próba na konsoli: z SUD gra działa (§6).

## 2. kstuff-ng z SUD

Wywołanie jądra `kekcall #8` z [PR #9 kstuff-ng](https://github.com/EchoStretch/kstuff-ng/pull/9) (niescalony; użytkownicy
ładują build testowy zamiast zwykłego kstuff):

| Element | Znaczenie |
| --- | --- |
| wywołanie | `getppid` przez instrukcję `syscall` z `libkernel`, `rax = 39 \| 8 << 32` |
| `rdi` | tryb: 0 OFF, 1 ON, 2 QUERY |
| `rsi`, `rdx` | dozwolony zakres (kod `libkernel`) |
| `r8` | bajt selektora wątku: 0 przepuszcza, 1 przekierowuje |
| `r9` | adres procedury obsługi w procesie |
| wynik QUERY | 0 albo 1 z kstuff-ng z SUD; jądro bez niego wykonuje zwykły `getppid` i zwraca pid rodzica |

Po pierwszym ON kstuff przenosi cały proces na własną tablicę wywołań, w której każdy niepusty wpis poniżej 0x200 przechodzi
przez kstuff. Dlatego wszystkie wywołania procesu, gry i Wine, są wolniejsze. Playden zmierzył w Cyberpunk 2077 9 kl./s
z SUD i 35 kl./s bez, a PC5 od 2.6.2-test2 włącza SUD tylko dla wybranej gry. Wpisy NULL tablicy PS5 nie są przekierowywane
(ENOSYS). PC5 znalazł na FW 13.60 osiem takich numerów, na które trafiały funkcje NT Wine.

## 3. Jak to działa u nas

| Część | Co robi |
| --- | --- |
| aplikacja | opcja włączona → `[debug] env PW_SUD=1`; gra, którą wykrywanie (`PE_HINT_DENUVO`) odrzucało jako Denuvo, startuje — tylko z runtime'em `0.2.0-ps5pcgl.39` lub nowszym (po wersji, słowo możliwości jest pełne) i tylko gdy w końcowym `[debug] env` naprawdę jest `PW_SUD=1` (nie własny `PW_SUD=0` profilu, nie przy braku wolnego wiersza); notatka wiersza mówi wprost, że bez kstuff-ng z SUD gra zamknie się po starcie |
| Wine 1290 (fork 0122) | z `PW_SUD=1` raz na proces, po sprawdzeniu ramki sygnału, próbuje jądra: QUERY daje 0/1 różne od pid rodzica, a dopiero potem nieznany tryb kończy się EINVAL — wzór odpowiedzi sprawdzonego builda kstuff-ng (`c1dc126`), bo nie ma zapytania o wersję ani możliwości SUD; dopiero wtedy każdy wątek Windows rejestruje się (ON) z zakresem `libkernel`, selektorem `syscall_dispatch` i procedurą obsługi, która wchodzi do dyspozytora wywołań Wine (z `RESTORE_FLAGS_INSTRUMENTATION`, gdy działa wywołanie zwrotne instrumentacji, jak na Linuksie) |
| Wine 1291 | osiem funkcji NT przeniesionych z pustych wpisów tablicy PS5 (0x0d, 0x11, 0x43, 0x48, 0x8b, 0x9d, 0xbb, 0xe4) na sąsiednie numery |
| Wine 1292 | `PW_CPU_CORES=4\|6\|8` obniża liczbę procesorów jak `WINE_CPU_TOPOLOGY` (Wine 1034); niezależnie od `PW_SUD` („Rdzenie CPU” działa też bez opcji Denuvo i bez kstuff-ng) |
| `pw_sud.h` | czyste reguły: kekcall, werdykt zapytania, zakres kodu `libkernel`, trasa numeru, puste wpisy, wartości rdzeni (test `test_pw_sud`) |

Trasa numeru jest taka sama jak dla każdego wywołania gry przez Wine: tabela `(eax >> 12) & 3`, wpis `eax & 0xfff` poniżej
`ServiceLimit`, każdy inny numer zwraca `STATUS_INVALID_SYSTEM_SERVICE`. Numery są numerami Wine, czyli tymi, które Denuvo
odczytało z naszego `ntdll`, więc tabela konkretnego builda Windows nie jest potrzebna.

**Bezpieczeństwo (fail closed).** Bez opcji nic nie wywołuje kstuff. Z opcją, ale bez kstuff-ng z SUD (inny kstuff, zła
odpowiedź, proces pomocniczy, nieudowodniona instrukcja `syscall` w `libkernel`, brak zakresu kodu) Wine nie włącza niczego
i gra startuje jak w `.39` bez opcji. Odmowa rejestracji **pierwszego** wątku, którą kstuff-ng zwraca przed przełączeniem
procesu (EINVAL, EPERM, EOPNOTSUPP, ENOMEM), też wyłącza SUD (powód 5). Gdy proces jest już przełączony (tablica wywołań
i reguła pochodzenia zostają do końca procesu), wątek, który nie może się zarejestrować, nie wchodzi do kodu gry: Wine kończy
proces z kodem 93 i stałą linią, a szczegóły gry pokazują „Ostatnia sesja: zamknięta — kstuff-ng odmówił wątkowi gry
bezpośrednich wywołań” (`session_reason` `sud-refused`). Wątki Wine bez TEB nie wykonują kodu gry.

**Zakończenie bez okna na natywne wywołania.** kstuff-ng czyści wszystkie sloty procesu w swoim przechwyceniu wywołania
`exit` (i `execve`), zanim jądro zatrzyma pozostałe wątki. Dlatego **każde** wyjście przełączonego procesu
(`exit_process`, `abort_process`) najpierw oznacza wątek wywołujący jako wychodzący i czeka (najwyżej 5 s), aż każdy
zarejestrowany wątek dojdzie do swojego wyjścia (`pthread_exit_wrapper` → `ps5_sud_thread_gone`) albo sam wejdzie do
wyjścia procesu (dwa wątki kończące proces naraz nie czekają na siebie), a jeśli nie dojdzie — kończy proces SIGKILL (bez wywołania `exit`
kstuff-ng zostawia sloty, a jądro zatrzymuje pozostałe wątki na najbliższym wejściu do jądra; wtedy linia logu może
przepaść). Odrzucony wątek zapisuje swoją linię jednym nieblokującym `send` na fd 2, uruchamia strażnika z własnym terminem
(żądanie do serwera może się zablokować; bez strażnika — SIGKILL od razu), każe serwerowi
zakończyć wszystkie inne wątki (`NtTerminateProcess( 0 )`; wątek obsługuje sygnał zakończenia przed kolejną instrukcją
gry) i kończy proces zwykłą drogą `exit_process`: procedura wyjścia tytułu zapisuje log sesji i wraca do launchera.
Aplikacja traktuje sesję z linią odmowy jako awarię, nigdy jako czystą (`runtime_launch.c`), i pokazuje `sud-refused` —
tylko dla dokładnie tego rekordu Wine (`REC … WINESERVER wine-ps5: sud: a thread could not be registered (errno N), the game
is closed (exit code 93)`, cały wiersz); wyjście gry (`STDOUT`) ani tekst w środku wiersza się nie liczą.

**Flagi i sygnały w trampolinie.** IRET kstuff-ng zostawia flagę TF gry, a ABI kstuff-ng nie pozwala jej zgasić. Rama
zachowuje flagi gry na powrót (z TF powrót przez `CONTEXT_CONTROL`, jak na Linuksie); przed dyspozytorem zawsze jest `cld`,
a trampolina nie dotyka stosu. Krok gry pułapkuje po pierwszej instrukcji trampoliny: `trap_handler` bierze tylko dokładnie
tę pułapkę (RIP = `ps5_sud_handler_step`, TF żywe i w zapisanych flagach gry, `si_code` `TRAP_TRACE`) i gasi tylko TF; każdy
inny SIGTRAP idzie dalej po staremu. `TRAP_TRACE` obejmuje we FreeBSD też inne zdarzenia debugowania, ale tu nie mogą
się zbiec: DR6 nie da się odczytać z trybu użytkownika na PS5, a procesowi nigdy nie są uzbrajane sprzętowe pułapki
(brak ptrace; Wine 1108: rejestry debugowania gry są tylko zapamiętywane). Od trampoliny aż do przełączenia stosu we wspólnym prologu dyspozytora
(`sud_entry`, etykiety w prologu bez zmiany instrukcji) SIGUSR1 (wstrzymanie, GetThreadContext) i SIGQUIT cofają wątek do
jego instrukcji `syscall` z rejestrami gry (z kontekstu kstuff-ng, z rejestrów albo z ramy dla tych, których prolog używa),
z RCX = adres powrotu i R11 = flagi gry, więc kontekst jest spójny, a wznowione wywołanie przechodzi przez SUD ponownie
(usługa NT jeszcze nie ruszyła); RAX w pełnej szerokości pochodzi z `frame->rax`, który zapisuje trampolina. Gdy sygnał
wraca do innego kodu Windows niż przerwany (`setup_raise_exception`: dyspozytor wyjątków albo wywołanie zwrotne
instrumentacji), selektor dostaje 1, a rozpoczęte wejście jest porzucane. Poza tym procedury sygnałów nie zmieniają selektora: kod Uniksowy Wine na PS5 nie wykonuje
instrukcji `syscall` poza `libkernel`, więc selektor zachowuje wartość przerwanego kodu przy każdym zagnieżdżeniu; zmieniają
go tylko dyspozytor (wejście 0, powrót 1), trampolina (0) i cofnięcie (1).

Log sesji (`session-N.log`, stałe teksty, bez ścieżek i nazw):

| Linia | Znaczenie |
| --- | --- |
| `wine-ps5: sud: asked, kstuff-ng with SUD answered the probe; libkernel code 0x… bytes` | próba udana (to nie jest gotowość) |
| `wine-ps5: sud: asked, off (reason N): the game runs without direct system calls` | 1 proces pomocniczy, 2 brak instrukcji `syscall` `libkernel`, 3 brak zakresu kodu, 4 brak kstuff-ng z SUD, 5 pierwszy wątek odrzucony przed przełączeniem procesu |
| `wine-ps5: sud: on, the game's direct system calls go to Wine` | pierwszy zarejestrowany wątek: SUD działa |
| `wine-ps5: sud: a thread could not be registered (errno E), the game is closed (exit code 93)` | proces przełączony, wątek odrzucony: gra zamknięta |
| `wine-ps5: sud: registered threads still running after N ms, the process is killed` | rzadki przypadek: SIGKILL zamiast zwykłego wyjścia |
| `wine-ps5: PW_CPU_CORES=N: C of T processors` | „Rdzenie CPU” |

Diagnostyka aplikacji: `runtime.stage 897` bity 512 (`PW_SUD=1`), 1024 (`PW_CPU_CORES`), 2048 (brak wolnego wiersza `[debug] env`).

## 4. Ograniczenia

- Steam: Denuvo z aktywacją online (Planet Coaster) potrzebuje tokenu własności Steam, którego emulacja `gbe_fork` offline nie
  daje. Oczekiwany wynik: gra startuje dalej niż dotąd i zatrzymuje się na aktywacji. Epic (DEATHLOOP) dostaje token
  z uruchomienia Epic.
- Denuvo **Anti-Cheat** (sterownik jądra Windows) nie zadziała nigdy.
- Lista pustych wpisów pochodzi z prób PC5 na FW 13.60; inne numery NT trafiające na puste wpisy dostaną ENOSYS.
- Wine 1291 zmienia numery ośmiu funkcji NT dla każdej gry (także bez opcji). Program, który woła przez `ntdll`, nie widzi
  różnicy; kod z wpisanymi na sztywno numerami `.39` trafiłby w inną usługę. Stara kopia `ntdll.dll`/`wow64.dll` obok nowego
  dyspozytora nie jest możliwa: `ntdll` (64- i 32-bitowy) ładuje się zawsze z katalogu bibliotek runtime'u
  (`load_ntdll`, `load_wow64_ntdll` → `find_builtin_dll`), a pliki w `system32`/`syswow64` szablonu, warstwy bazowej
  i prefiksu gry to wbudowane biblioteki Wine albo atrapy, dla których loader i tak bierze wersję z runtime'u (`load_builtin`).
- Przyjęte (decyzja użytkownika): 1291 przenosi na puste wpisy tablicy PS5 osiem rzadkich usług w zamian za potrzebne
  Denuvo (np. `NtFlushBuffersFile` ma teraz 0x48, także `NtFindAtom`, `NtOpenTimer`, `NtReplyPort`, `NtAcceptConnectPort`,
  `NtCommitTransaction`, `NtCreateSymbolicLinkObject`, `NtMapUserPhysicalPagesScatter`), więc ich bezpośrednie wywołanie
  pod SUD dostaje ENOSYS (wywołanie przez `ntdll` działa).
- kstuff-ng nie ma wersjonowanego zapytania o SUD. Bramka to wzór odpowiedzi sprawdzonego builda (`c1dc126`). Zapytanie,
  które by to zastąpiło, musiałoby być tylko do odczytu i zwracać: wersję ABI, rozmiar i układ `struct kstuff_sud_context`,
  zakres przechwytywanych numerów (dziś 0–0x1ff) i politykę pustych wpisów, obsługę firmware'u (dziś EOPNOTSUPP dopiero przy
  ON), liczbę wolnych slotów wątków (dziś 128) oraz zachowanie przy `exit`/`execve` (czyszczenie slotów).
- Opcja jest **eksperymentalna**. Znane granice: ścieżki awaryjne `_exit(127)` z inicjalizacji sygnałów Wine nie czekają na
  wątki (zachodzą przed rejestracją); po SIGKILL linia odmowy może nie trafić do logu (wtedy zwykła awaria); wzór odpowiedzi
  kstuff-ng nie potwierdza układu kontekstu ani zakresu przechwytywanych numerów. Dalej: wyjątek obsłużony przez debuger
  (`restore_context`) wraca z selektorem przerwanego kodu; `_exit(127)` przy starcie nowego wątku roboczego (błąd ustawienia
  FS/GS) nie czeka na pozostałe wątki; warunek pułapki kroku nie jest sprawdzony na konsoli (zbieżne zdarzenie sprzętowe
  uznane za niemożliwe); wątek przekazujący stderr tytułu może nie zdążyć z linią odmowy przed zamknięciem logu.
- Gry 32-bitowe: SUD obejmuje tylko kod 64-bitowy.
- „Rdzenie CPU” zmienia to, co gra widzi (liczba procesorów i maski powinowactwa), a nie przypięcie wątków tytułu do rdzeni.

## 5. Źródła

- kstuff-ng PR #9 (youss17x, `include/kstuff_sud.h`, `src/uelf/sud.c`), stan `c1dc126`.
- PC5 (bornaradusin/PC5 `1c8b40c`, GPL-3.0): fork 0190/0202 (Wine 1058/1069), 0196/0207/0210/0219 (Wine 1064/1072/1075/1083),
  notatki wydania 2.6.2-test…test8 (opcje „Direct system calls” i „CPU cores”).
- Playden (`COMPATIBILITY.md`: Maneater, Hi-Fi RUSH, Mad Max i inne z SUD; `src/runtime/game_settings.cpp`: „DRM system calls”).

## 6. DEATHLOOP (od aplikacji 1.5.1 i runtime 0.2.0-ps5pcgl.46)

Sprawdzone na konsoli 2026-12-29, wersja Epic, firmware 13.60. Pomiary: [RUNTIME_46.md](RUNTIME_46.md).

1. Załaduj kstuff-ng z SUD zamiast zwykłego kstuff.
2. W profilu gry włącz „Denuvo: bezpośrednie wywołania”.
3. Na runtime `.46` włącz też „Planowanie wątków”. Od `.47` jest dla tej gry włączone domyślnie. Bez niego gra potrafi zawisnąć
   na czarnym ekranie przed menu.

**Sprostowanie (2026-12-30).** Wcześniej ostrzegaliśmy przed payloadem klogsrv, bo gra zawiesiła się z nim w czterech próbach
z czterech. Potem zawisła w tym samym miejscu także bez niego, a z planowaniem wątków już nie. Klogsrv najpewniej nie był przyczyną.
Z planowaniem wątków go jednak nie sprawdzaliśmy, więc przy kłopotach ze startem spróbuj bez niego.

Resztę ustawień runtime dobiera sam: osobny sterownik graficzny, limit pamięci karty (6144 MB w `.46`, 4096 MB od `.47`) i szybsze
ładowanie. Na `.46` pamięć może się skończyć przy przejściu na kolejny poziom, `.47` zużywa jej wyraźnie mniej ([RUNTIME_47.md](RUNTIME_47.md)). Własna wartość w profilu gry ma pierwszeństwo.

Marvel's Midnight Suns nadal się nie uruchamia, także z SUD.
