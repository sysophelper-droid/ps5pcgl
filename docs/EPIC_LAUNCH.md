# Epic B — uruchamianie gier Epic przez prospero-win

[English version](en/EPIC_LAUNCH.md)

Projekt: `docs/research/DESIGN_H.md` §3 „Start”, `docs/research/EPIC_RESEARCH.md` §4 (Legendary `get_launch_parameters`).
Implementacja: 2026-10-26, noc (krok 8 / Epic B). Odbiór: `docs/EPIC_LAUNCH_VERIFICATION.md`.

## Przebieg

`game_launch_prepare` dla identyfikatora z dostawcą Epic (górne 4 bity) wykonuje te same etapy co Steam:

1. runtime (manifest, możliwości), 2. instalacja (rekord INSTALLED + `epic-game.bin`),
3. konto: kopia sesji Epic (`GameLaunchOps.epic_session`). Brak sesji → „Zaloguj się do Epic Games, aby uruchomić tę
   grę.”, chyba że katalog mówi `CanRunOffline=true` (start bez słów konta, jak `legendary --offline`). Gra wydawcy →
   „niewspierane: wymaga launchera wydawcy”.
4. plik wykonywalny: `launch_exe` z manifestu (albo wybór gracza w „Profil gry”; bez `launch_exe` — heurystyka
   plików .exe), katalog roboczy = folder exe (Legendary), analiza PE (architektura, grafika, importy),
5–6. pominięte (bez SteamStub i warstwy Steamworks dla buildów Epic),
7. prefiks z szablonu (`prefixes/epic-<n>`),
8. presety i `epic-<n>.profile` **bez** słów konta (linia offline); długość pełnej linii sprawdzana z kodem zastępczym
   (32 znaki), żeby żaden błąd nie „spalił” jednorazowego kodu.

`game_launch_start` (etap 9, tuż przed startem): kopia sesji → `GET oauth/exchange` (kod ważny ~5 min, jednorazowy) →
`epic_launch_prepare` składa linię:

```
<launch_command> <AdditionalCommandLine> <argumenty profilu?> -AUTH_LOGIN=unused -AUTH_PASSWORD=<kod> -AUTH_TYPE=exchangecode
-epicapp=<appName> -epicenv=Prod [-epicovt="<ścieżka>"] -EpicPortal -epicusername="<nazwa>" -epicuserid=<konto>
-epiclocale=<język> -epicsandboxid=<namespace>
```

(kolejność i limity: `src/epic_launch.h`; 512 B i 31 słów — gdy się nie mieści, `-epicusername` odpada).
`OwnershipToken=true`: `POST ecommerceintegration…/ownershipToken` → plik
`prefixes/epic-<n>/drive_c/users/prospero/AppData/Local/Temp/ps5pcgl-<n>.ovt` i `-epicovt="Z:\…"`.
Profil jest zapisywany ponownie (nowy skrót SHA-256 dla `runtime_launch_start`), `profiles.lst` dostaje
`epic-<n>.profile`, argv runtime `profile=epic-<n>`.

## Nakładka EOS (2026-10-26)

Gry z Epic Online Services (próba PS5: art of rally) pokazywały przed startem okno „Missing overlay DLL”, zamykane
ręcznie myszą. Na PC nakładkę instaluje launcher Epic; Legendary/Heroic mają do tego `eos-overlay install`. Robimy to
samo (`src/epic_overlay.c`, `src/game_launch.c` `epic_overlay_prepare`):

- Nakładka to aplikacja Epic `98bc04bc842e4906993fd6d6644ffb8d`, namespace `302e5ede476149b1bc3e4fe6ae45e50e`,
  catalogItem `cc15684f44d849e89e9bf4cec0508b68`, Windows, etykieta Live — jak `EOSOverlayApp` w Legendary
  ([legendary/lfs/eos.py](https://github.com/derrod/legendary/blob/master/legendary/lfs/eos.py)). Instalacja „jest” wtedy,
  gdy w folderze leży `EOSOVH-Win64-Shipping.dll` (Legendary `is_overlay_install`).
- Pobieramy ją silnikiem gier Epic (`epic_install_assets` → manifest → `epic_install_package`, pakiet 1) tokenem
  launchera do `<katalog prywatny>/epic-overlay` (0777 — czyta ją tytuł runtime). Sprawdzenie aktualizacji najwyżej raz
  na dobę (`.ps5steam/overlay-check`), jak Legendary `check_for_overlay_updates` (24 h).
- Przed każdym startem gry Epic (zalogowanej) etap 7a przygotowania: instalacja/aktualizacja (best effort — błąd nigdy nie
  blokuje startu; nieudane sprawdzenie zostawia działającą starą wersję), potem w `<prefiks>/user.reg` klucz
  `[Software\\Epic Games\\EOS]` z wartością `"OverlayPath"="Z:/data/.../epic-overlay"` (ukośniki jak w Legendary
  `add_registry_entries` dla prefiksów Wine; inne wartości klucza zostają). Brak nakładki usuwa wartość.
  Legendary pod Wine ustawia **tylko** HKCU `OverlayPath` — warstw Vulkan (`SOFTWARE\Khronos\Vulkan\ImplicitLayers`)
  nie, bo „nie działają w Wine”; my też nie.
- Diagnostyka: `runtime.stage 851` (0 gotowa, 1 stara wersja, 2 brak), `runtime.failed 852` (errno zapisu rejestru).
- **Bez nakładki dla wybranych gier** (aplikacja 1.1.11, `eos_overlay_off` w `src/game_launch.c`, po nazwie aplikacji z katalogu
  Epic): Alex Kidd in Miracle World DX. Po logowaniu kodem wymiany Epic wymagał zgody na zakresy („scope consent”), EOS
  chciał ją pokazać w nakładce (renderer to osobny proces — na PS5 nie startuje) i padał (`EOSSDK+0x20b493`). Bez nakładki
  EOS może otworzyć stronę zgody w przeglądarce, a runtime `.20` pokazuje ją jako QR (`url_open`) — **próba**: linia
  `url summary taken=` w logu sesji mówi, czy adres przyszedł. `runtime.stage 851` = **3**.
  Wynik próby 1.1.11: bez nakładki awaria ta sama, adresu brak (`taken=0`) — EOS pada przy obsłudze odpowiedzi na kod
  wymiany, nie przez nakładkę. **Aplikacja 1.1.12** (`eos_portal`): taka gra startuje też **bez słów konta Epic** — bez kodu
  wymiany `EpicManager` gry loguje się przez portal konta Epic, który bez nakładki EOS otwiera w przeglądarce, czyli jako QR
  (logowanie i zgoda telefonem); `runtime.stage 849` = **4**, gra nie jest oznaczana jako offline. Wynik: QR się pojawił, logowanie i zgoda telefonem, gra działa.
- Próba 1.1.13 (Antstream Arcade bez nakładki, `eos_overlay_off`) nie pomogła — przyczyną były procesy pomocnicze CEF, nie nakładka;
  lista usunięta w 1.1.14, poprawka to reguła CEF ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
- Nie zrobione: wiersz w Ustawieniach → Konto Epic („Nakładka Epic: zainstalowana / zainstaluj”) i opcja w Profilu gry
  („Nakładka Epic: Automatycznie / Wyłączona”) — automatyka wystarcza do próby; dołożymy, jeśli nakładka szkodzi.
- **Ryzyko (niesprawdzone na PS5):** nakładka może próbować uruchomić osobny proces renderera
  (`EOSOverlayRenderer-Win64-Shipping.exe`), a runtime PS5 nie tworzy procesów (`wineboot c00000bb`). Czy okno znika
  i czy gra działa z nakładką — do próby na konsoli.

## Sekrety

- Token dostępu nie trafia do żadnego pliku; kod wymiany jest tylko w linii `arguments` profilu prospero-win (tak
  przekazuje go runtime) — po sesji (`game_launch_finish`), przy nieudanym starcie, przy odinstalowaniu i przy
  następnym starcie aplikacji (`game_launch_profiles_cleanup`) słowa `-AUTH_PASSWORD=…` i `-epicovt=…` są usuwane,
  plik `.ovt` też. Bufory (`EpicSession`, linia, kod) czyszczone; wyrenderowany tekst profilu również.
- Diagnostyka: `runtime.stage 849` (1 = linia z kontem, 0 = offline), `epic.auth 4/10` (wynik wymiany / OVT), kody
  etapów `runtime.*` jak dla Steam — bez nazw, appName, kont i kodów.

## Pozostałe zmiany

- Nazwy w runtime: `id`/`prefix` profilu, linie `profiles.lst`, `profile=` w argv i rozpoznawanie raportu sesji
  używają `game_id_stem` (`steam-<appid>` bez zmian bajt w bajt, `epic-<n>`); porządki `profiles.lst` rozpoznają
  oba przedrostki.
- „Profil gry” (wybór exe/folderu) czyta zapisany manifest Epic.
- Szczegóły gry: „Wymaga Epic Online Services…” dla zainstalowanej gry z EOS SDK/bootstrapperem
  („…z Easy Anti-Cheat: może się nie uruchomić” dla EAC) — flagi z `epic_eos_paths_flags` przy instalacji.
- Kafelki Home tylko dla Steam (URI `epic:` — później).

## Decyzje nocy (do przeglądu)

1. Język `-epiclocale` z preferencji języka gry (`polish` → `pl`, …), domyślnie `en`.
2. Bez sieci, ale z `CanRunOffline` — start bez słów konta; inaczej odmowa przed startem.
3. Kod wymiany pobierany w `game_launch_start` (nie w przygotowaniu), bo między nimi trwa synchronizacja Cloud.


## Start offline (2026-10-26)

Bez sesji Epic (offline / niezalogowany) albo gdy Epic nie wyda kodu wymiany: gra startuje z linią offline
(`epic_line`: polecenie z manifestu, argumenty katalogu i profilu), `GameLaunchReport.epic_offline=1`,
`runtime.stage 849` (DIAG_EPIC_ARGS) z wynikiem 0 (bez sesji) albo 2 (kod wymiany niedostępny). Wcześniej start bez sesji
był możliwy tylko dla gier z `CanRunOffline=true`. Token własności (`-epicovt`) online nadal wymagany (odmowa = licencja).

## Program przekazany przez launcher (2026-11-16, aplikacja 1.1.9)

Gdy plikiem startowym z manifestu jest launcher gry (np. `Launcher.exe` Amnesii: The Dark Descent), a ten uruchamia właściwy
program (przekazanie, Wine 1069 — [GAME_LAUNCH.md](GAME_LAUNCH.md)), aplikacja zapisuje w prefiksie `.ps5steam-handoff-epic`
(`<plik startowy>\n<0|1>\n`): który program przekazano i czy launcher dał mu słowa Epic (`-AUTH_*`, `-epic*`). Ze słów
przekazania zapisywanych w profilu usuwa słowa Epic (jednorazowy kod, konto — nigdy nie zostają w profilu). Przy starcie gry
Epic, gdy plikiem startowym jest ten program:

- **bez słów Epic** (zapis `0`): start bez słów konta, bez kodu wymiany i bez polecenia/argumentów z manifestu (to słowa
  launchera) — tylko argumenty profilu; `runtime.stage 849` z wynikiem **3**. Amnesia traktuje cały wiersz poleceń jako
  ścieżkę pliku konfiguracji (`Unable to open config file '-AUTH_LOGIN=…'`) — ze słowami Epic nie startowała;
- **ze słowami Epic** (zapis `1`): świeże słowa konta jak zwykle, ale bez polecenia/argumentów z manifestu.

Inny plik startowy niż przekazany (wybór gracza w edytorze) — słowa Epic jak zawsze. **Aplikacja 1.1.10**: samo przekazanie w grach Epic nie działało wcześniej wcale — start gry Epic składa profil od nowa
(`start_epic_profile`) i nie znał ścieżki prefiksu, więc profil nie dostawał `PW_HANDOFF`/`PW_HANDOFF_DIR` (to samo dotyczyło
pliku opcji DXVK z przepisów gier); test sprawdza teraz te zmienne w profilu startu. Test:
`tests/test_game_launch.py` `test_epic_launcher_handoff_without_epic_words`.

## Czas gry (2026-10-27, pozycja 8 planu nocnego)

Szczegóły: [PLAYTIME.md](PLAYTIME.md). `game_launch_start` po przyjęciu startu otwiera wpis kolejki czasu gry
(`epic_playtime_begin`: gra, appName, konto sesji uruchomienia albo „dowolne” przy starcie offline, UUID sesji runtime).
`game_launch_finish` **przed** czyszczeniem logów (czyszczenie przepisuje log i zmienia jego czas modyfikacji) zamyka
wpis: początek = czas z nagłówka `PW_REPORT/1` logu sesji (albo start z dziennika), koniec = czas ostatniego zapisu
`session-N.log`. Brak logu, start nieudany (`start-failed`) albo czas spoza 1 s – 24 h → wpis usunięty (bez zgadywania).
Diagnostyka: `runtime.stage 853` (2 zamknięty, 3 bez czasu), `runtime.failed 853` (1000·etap + errno).

## 7. Logowanie EOS kodem wymiany — analiza R2 (2026-11-15)

**Dowód** (log konsoli, gra Epic `epic-359`, UE 4.27, start z `-dx11`): ~34 s po starcie gra dwa razy woła
`CreateProcess "C:\windows\system32\winebrowser.exe" "https://www.epicgames.com/activate?userCode=…"` („process creation is not
supported on PS5”), 60 ms później awaria UE4 (`EXCEPTION_ACCESS_VIOLATION` pod 0x10; `EpicAccountId` pusty). Kod urządzenia
pochodzi z serwerów Epic, więc sieć i TLS EOS w grze działają — EOS nie przyjął logowania kodem wymiany (albo go nie użył) i
spadł do logowania przez portal konta (kod urządzenia w przeglądarce). Nakładka EOS, która na PC pokazałaby ten krok, nie
startuje (`EOSOverlayRenderer-Win64-Shipping.exe` to drugi proces).

**Porównanie z Legendary/Heroic** (Legendary `master`, `legendary/core.py` `get_launch_parameters`, `legendary/api/egs.py`
`get_game_token`/`get_ownership_token`, przeczytane 2026-11-15; Heroic uruchamia gry Epic przez `legendary launch`):

| Element | Legendary | Aplikacja (przed R2) |
| --- | --- | --- |
| Kod wymiany | `GET account-public-service-prod03…/account/api/oauth/exchange` z tokenem launchera, tuż przed startem | to samo: token klienta launchera `34a02cf8…` (po zamianie tokenu Switch), `epic_account_exchange` w `game_launch_start`, raz na start; przygotowanie używa zaślepki, więc nie zużywa kodu |
| Słowa i kolejność | `-AUTH_LOGIN=unused -AUTH_PASSWORD=<kod> -AUTH_TYPE=exchangecode -epicapp=<appName> -epicenv=Prod [-epicovt=…] -EpicPortal -epicusername=… -epicuserid=… -epiclocale=… -epicsandboxid=<namespace>` | identyczne (nazwa w cudzysłowie — Windows i tak go zdejmuje; w raporcie awarii UE4 linia jest zgodna) |
| `-epicovt` | tylko przy `OwnershipToken` | to samo (`EPIC_GAME_OWNERSHIP_TOKEN`), od 1.5.1 także przy wykrytym Denuvo; do 1.5.0 czytana była błędna nazwa pola i tokenu nie dostawała żadna gra |
| `-epicdeploymentid` | **dodawane, gdy sidecar gry (assets/v2 `elements[0].sidecar.config`) ma `deploymentId`** | **brak** — pole istniało w `epic_launch.c`, ale nikt go nie wypełniał |
| `EOS_LAUNCHED_BY_EPIC` | ustawia SDK EOS sam (z `-EpicPortal`) | to samo (widać w logu `SetEnvironmentVariableW`) |

**Poprawka (R2a):** przy starcie z kontem aplikacja pobiera odpowiedź assets/v2 tej gry (to samo zapytanie co instalacja,
token launchera) i bierze `deploymentId` z sidecara (`epic_install_deployment_id`; tylko `[A-Za-z0-9._-]{1,128}`), a
`epic_launch` dopisuje `-epicdeploymentid=<id>` po `-epicsandboxid` (jak Legendary). Najlepszy wysiłek: brak odpowiedzi albo
brak identyfikatora nie blokuje startu; linia za długa → start bez identyfikatora (sprawdzenie przed wygenerowaniem kodu, więc
kod nie przepada). Identyfikator nie trafia do logów. Diagnostyka **`runtime.stage 887`**: 0 przekazany, 1 sidecar go nie ma,
2 pominięty (za długa linia), +10 gdy jest `-epicovt`; **`runtime.failed 887`** = kod `EPIC_INSTALL_*` pobrania.

**Kandydaci, których nie da się rozstrzygnąć bez konsoli** (sprawdza próba U6 w RUNTIME_20_VERIFICATION.md):

- **C1 — zgoda konta** (najbardziej prawdopodobne): konto nie zatwierdziło uprawnień EOS tej gry (pierwszy start poza EGL);
  logowanie kodem wymiany kończy się wtedy żądaniem zgody, a gra przechodzi do portalu konta (na PC — nakładka EOS, tu —
  przeglądarka). Z R2b (adres jako kod QR, [RUNTIME_20.md §0.2](RUNTIME_20.md)) gracz kończy to na telefonie; kolejny start
  powinien przejść kodem wymiany bez `url show`.
- **C2 — brak `-epicdeploymentid`** (naprawione wyżej): gra z kilkoma wdrożeniami EOS mogła nie trafić we właściwe.
- **C3 — kod zużyty/wygasły**: kod ważny 300 s, jednorazowy; w tym przebiegu gra startuje raz (`cycle=0`) kilka sekund po
  wygenerowaniu kodu. Uwaga na przekazanie gry przez launcher (Wine 1069): drugi program dostaje tę samą linię, a więc już
  zużyty kod — dotyczy gier z własnym launcherem, nie tej.
- **C4 — logika gry**: gra może zawsze próbować najpierw trwałego logowania / portalu, niezależnie od argumentów.

Awaria 0x10 była skutkiem nieudanego startu przeglądarki; z R2b gra dostaje „uruchomioną przeglądarkę” i dalej działa.
