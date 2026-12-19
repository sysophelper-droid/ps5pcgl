# Runtime `0.2.0-ps5pcgl.42` — kandydat dla renderera BeamNG.drive

[English version](en/RUNTIME_42.md)

**Nie uruchamiaj BeamNG.drive.** Po wcześniejszej próbie konsola wyłączyła się lub zrestartowała po powrocie do launchera.
Przyczyna pozostaje nieznana. [Zgłoszenie #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) pozostaje otwarte.
Lokalny build testowy 1.4.8 / `3477dd0bfe58` przypina ten runtime.

## Wnioski z próby 2026-12-19

W aplikacji 1.4.7 z [runtime’em .41](RUNTIME_41.md) przekazanie startu z programu głównego do silnika zapisało argumenty
jako ustawienia gracza. Gra czekała na CrashRpt przed pierwszą klatką. Po ręcznym pominięciu CrashRpt ruszył
D3D12, ale menu pozostało czarne. Wystartowały cztery procesy CEF z pełną rezerwacją. Próba dodania drugiego
renderera przekroczyła limit czterech procesów (`refusal=1`, 98 plików, bez odmowy z powodu plików).
Po około 10 s pierwszy renderer zakończył się z kodem `0x80000003`. Odmowa i wyjątek to osobne zdarzenia.
Nie znamy miejsca wyjątku w rendererze. Wcześniejszy wyjątek w procesie gry w .40 pod przesunięciem
`0x8e0ffec` nastąpił po błędzie procesu GPU. W .41 plik `beamng.log` potwierdza zamknięcie silnika
po utracie renderera `MainGEUI` (23,93 s). Późniejszy `NOTREACHED` z `browser_context_impl.cc` (wiersz 145)
i wyjątek w procesie gry pod `0x174697e` wystąpiły już podczas zamykania. Nadzór zakończył sesję po utracie postępu.

## Zmiana w aplikacji i hipoteza

Reguła dla `BeamNG.drive.x64.exe` z sąsiednim `crashrpt.dll` dodaje brakujące `-nocrashreport` także po przekazaniu.
Jawne `-crashreport` wyłącza dodawanie. Istniejące argumenty pozostają bez zmian. Reguła działa też bez pomocników.

Tylko w profilu silnika z `PW_CHILDREN=1` i `PW_CEF_BUDGET=1`, po potwierdzeniu filtra przez hosta, pośrednik CEF
prosi Chromium o współdzielenie procesu w obrębie witryny (`--process-per-site`) i wyłącza
`SpareRendererForSitePerProcess`. Celem jest uniknięcie zbędnego startu przy zajętych czterech miejscach.
Nie wiemy, czy drugie żądanie dotyczyło procesu zapasowego ani czy jego odmowa wywołała wyjątek.
Pozostają `--renderer-process-limit=1`, niższy limit gracza, progi pamięci i plików oraz nadzór z .41.

W próbie .40 bez pomocników kod 02 według `cef_rule.h` wskazuje na Chromium 138 lub nowsze.
Zasób wersji oryginalnej biblioteki CEF z kopii USB podaje `150.0.20.0`.
Od wersji 138 wyłącznie w procesie przeglądarki powyższego profilu pośrednik dodaje
[`--disable-site-isolation-trials`](https://www.chromium.org/Home/chromium-security/site-isolation/)
i dopisuje [`SitePerProcess`](https://github.com/chromium/chromium/blob/main/chrome/common/chrome_features.cc)
do `--disable-features`, zachowując istniejące wpisy i limit 1023 jednostek UTF-16. Kod 09 oznacza brak miejsca.
Ramka z innej witryny może wymagać osobnego procesu mimo współdzielenia w obrębie witryny.
Ta próba osłabia izolację stron w grze i nadal nie gwarantuje jednego renderera, zwłaszcza przy użyciu DevTools.

## Łatka 0133 i diagnostyka

Host udostępnia `PS5PCGL_CEF_DIAG=1` po podłączeniu filtra stderr (`diagnostics=1`). Tylko renderer dostaje
`--enable-logging=stderr`, `--log-severity=error` i `--log-file=NUL`. Filtr wspólnego stderr zachowuje wpisy
`wine-ps5:` (w tym stan SUD i przestrzeni adresowej) oraz `err:` z opcjonalnym identyfikatorem wątku.
Maskuje poufne argumenty i zachowuje znacznik `WINESERVER` wymagany przez klasyfikator odmowy SUD.
Ze zgłoszeń nieobsłużonych wyjątków pozostaje rodzaj błędu i rozpoznany kod, bez adresu i ścieżki.

Z komunikatów Chromium trafiają do sesji wyłącznie kody. `role=0 id=0` oznacza wspólny kanał gry i przeglądarki.
Dodatnie `id` oznacza numer startu pomocnika. Znacznik punktu przerwania pochodzi z renderera również przy `id=0`.
Każdy czytnik dopuszcza 8 błędów, 8 błędów krytycznych, 4 punkty przerwania i po jednym wystąpieniu kodu pośrednika.
Łączny limit to 64 takie wpisy na sesję, także po ponownym starcie renderera. Przy zamykaniu `suppressed=N`
podaje liczbę rozpoznanych wpisów pominiętych przez limity. Wpisy Wine nie zużywają tej puli.

- Dla roli 4 maska `flags` opisuje argumenty przed wywołaniem pośrednika. Bity 1, 2, 4 i 8 oznaczają odpowiednio
  `--no-sandbox`, `--disable-gpu`, `--disable-gpu-compositing` i `--log-severity=disable`. Przy odmowie porównaj `running` i `max`.
- `chromium=1/2` oznacza ERROR/FATAL. `line` podaje numer wiersza źródła lub 0 przy braku danych.
  `reason=1…7` klasyfikuje słowa komunikatu jako brak pamięci, proces GPU, sandbox, pamięć współdzieloną,
  Mojo/IPC, CHECK lub NOTREACHED. 0 oznacza brak dopasowania.
- Kod pośrednika 11 potwierdza tryb ograniczony. 12 oznacza instalację obserwatora wyjątków w rendererze, 13 jej niepowodzenie.
  Przy instalacji pośrednik zapisuje bazę i `SizeOfImage` modułów. Obserwator porównuje zakresy bez blokady
  programu ładującego, pobiera aktualny uchwyt stderr i zwraca `EXCEPTION_CONTINUE_SEARCH`.
  Dla `break=1` (`0x80000003`) pole `module=1…5` oznacza kolejno właściwą bibliotekę CEF, ntdll, kernelbase,
  program pomocniczy i kernel32. `rva` jest przesunięciem od początku obrazu. Przy `module=0` brak przesunięcia.
- `census=0` z `reason=1/2/3` oznacza oczekiwanie na serwer, brak funkcji lub wersję poniżej 2.
  `census=1` z `reason=0` potwierdza dostępność danych. W .41 serwer zgłosił gotowość około 52 ms po pierwszej próbce,
  później zwracał dane procesów. Brak danych nie uruchamia dodatkowego zegara zastoju.

## Pakiet lokalny (2026-12-19)

Jeden przebieg każdego kroku bez porównania powtarzalności. Obie odmiany hosta zbudowano z 132 łatek.
W porównaniu manifestów plików z .41 zmienił się tylko `pw.bin` i doszła łatka 0133.
Zestaw funkcji, program pomocniczy, moduły Wine i zawartość prefiksu pozostały takie same.
Aplikacja GPU/RADV 1.4.8 ma build `3477dd0bfe58`. Archiwa wydania wygenerowano lokalnie.

| Plik | Rozmiar (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (212e6901ad36)` | 367951 | `62a3d648b05ea9a41aa7e92337c88075b93d8208d26abfa1c050d8c6cf513a66` |
| `pw.bin` | 369071 | `b3eeb18ef1a98574df199161bf77d4155a6cfc55293b300a0f1f1e940c5adfcf` |
| `ps5pcgl-runtime.json (in-title)` | 504830 | `013e55f5c7d89fed25bc2a9a57455b788608d45f36fe383fd9d036d9e4af4cfc` |
| `package.json` | 21304 | `5bf8ba3659906474b902df5e8437fc98d60b0c327436ddf64482ee51ea3309ba` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (in-title)` | 374547790 | `41bb4d98c9d23c62251dfefb0bd4ee8b0fa1304dff2eaf5f0388489383a12323` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (wydanie)` | 374355817 | `bd66f40d46ffd4dd409d86d3da15255749b209ef9bcf4da4d447ff573251e80f` |
| `ps5pcgl-template-0.2.0-ps5pcgl.42.zip` | 150526684 | `70bcd6513f5ec3ddae822cf378946dcf88b98e7a5dea8703f4dab521f9d50def` |
| `UPSTREAM-0.2.0-ps5pcgl.42.json` | 320318 | `aecde277a6d57dcb9ccc05b54acf60e07504e4ada9dbdafe1c7b79ef75a071ea` |

## Odbiór po osobnej zgodzie

Sprawdź przekazanie do silnika, pojedyncze `-nocrashreport`, pierwszą klatkę i reakcję menu na sterowanie.
Porównaj liczbę startów i odmów roli 4, wynik rezerwacji i kolejność kodów Chromium, wyjątku i wyjścia.
Brak kodu nie wyklucza awarii przed wywołaniem pośrednika. Sprawdź `readers=0`, `left=0`, `stop_drops`,
`pending=0` i stabilność launchera po powrocie. Inna gra z pomocnikami nie powinna emitować `PW_CEF`.

## Próba PS5 z 2026-12-19

Zestaw runtime’u obejmował 774 testy, 11 pominięto, bez błędów. Przeszło 225 testów launchera, pośrednika,
pomocników PE i aktualizacji. Dodatkowa seria obejmująca CEF 150, pakiet i zmianę wersji zaliczyła 57 testów.
Wysłano 1431,1 MB i potwierdzono 22 pliki wykonywalne. Sumy SHA-256 zainstalowanej aplikacji i hosta zgadzały się z lokalnymi.

Gra z USB ruszyła bezpośrednio przez `Bin64/BeamNG.drive.x64.exe` z D3D12 i włączonymi pomocnikami.
Zapisane argumenty już zawierały `-nocrashreport`. W wygenerowanym profilu wystąpił raz.
Ta próba nie sprawdzała przekazania. Host zgłosił `diagnostics=1` i `census=1 reason=0 version=2`.
Wszyscy czterej pomocnicy dostali pełne rezerwacje. Renderer ruszył z `flags=15`. Chromium poprosiło o kolejny
renderer przy `running=4 max=4` (98 plików, bez odmowy z powodu plików). Pierwszy renderer zakończył się
z kodem `0x80000003` po około 13 s. Brak kodów 12 i 13 oraz znacznika wyjątku renderera. Log gry wskazuje
utratę `MainGEUI` po 27,62 s. Błąd przeglądarki w wierszu 145 pojawił się po utracie renderera.

Menu nie działało. Przed wyjściem renderera odczytano `vk_shown=33`, podczas zamykania 36. Powrót przez `wine-exit` z
`readers=0 killed=0 left=0 stop_drops=1`, `suppressed=4` oraz `status=0 pending=0`. Gracz potwierdził,
że po powrocie launcher reaguje. Nie ustalono, czy odmowa spowodowała wyjątek.

### Druga próba i wycofanie eksperymentu

Lokalny build aplikacji `973f83a5aade` poprosił o `--single-process` w przeglądarce CEF 150 w ograniczonym profilu BeamNG.
Kod 01 pośrednika potwierdza żądanie. Mimo to wystartowały osobne procesy GPU, sieci, magazynu i renderera.
W obu próbach host odmówił startu drugiego renderera przy czterech działających pomocnikach. Czasy w tabeli
liczymy od startu pierwszego renderera w każdym logu runtime’u. Gra ma własny zegar.

| Build | Odmowa drugiego renderera | Wyjście pierwszego renderera | Błąd przeglądarki, wiersz 145 | Ostatni `vk_shown` |
| --- | --- | --- | --- | --- |
| `3477dd0bfe58` | 0,727 s | 12,902 s | 14,552 s | 36 |
| `973f83a5aade` | 2,825 s | 16,770 s | 18,538 s | 35 |

Gra zgłosiła utratę `MainGEUI` po 28,28 s. Renderer ponownie zakończył się kodem `0x80000003`.
Host wrócił przez `wine-exit` z `readers=0 killed=0 left=0 stop_drops=1` oraz `status=0 pending=0`.
Wycofano eksperyment. Po przywróceniu wszystkich dziesięciu plików aplikacji `3477dd0bfe58`, hosta .42
i wygenerowanego pośrednika na USB sprawdzono ich zgodność z kopiami. Żadna próba nie ustaliła miejsca wyjątku renderera.
W kolejnej diagnostyce trzeba rozróżnić brak zmiennej środowiskowej od nierozpoznanego typu procesu przed
użyciem logowania z funkcji zwrotnej renderera. Limit czterech pomocników pozostaje.

## Diagnostyka CEF 150.0.20 i przestrzeń adresowa

Build `16f56deb4ea0` rozpoznaje typ procesu przed wejściem do `cef_execute_process` i rejestruje obserwatora
przed wywołaniem zwrotnym Chromium. Ostatnia próbka na żywo (wpis 1724) pochodzi z chwili po starcie czwartego
pomocnika i odmowie drugiego renderera. Konsola przestała odpowiadać i wymagała restartu. Odzyskany plik kończy się
na wpisie 1628. Żaden zapis nie wskazuje przyczyny awarii konsoli. [Publiczne symbole](https://cef-builds.spotifycdn.com/index.html)
tej wersji mają inny GUID PDB niż biblioteka z USB. Nie można z nich wiarygodnie ustalić miejsca wyjątku.

Każdy proces emituje `pcgl-cef150=rola:etap:hex` najwyżej raz na etap. Role 0–3 oznaczają przeglądarkę, renderer,
innego pomocnika lub brak rozpoznania. Etap 1 wskazuje dostępność filtra stderr hosta. W etapie 2 bity 1, 2, 4 i 8
oznaczają filtr, wywołanie dla renderera, pusty typ i dostępność `has_switch`. Bity 16, 32 i 64 potwierdzają
widoczność przełączników po wywołaniu zwrotnym (`process-per-site`, `renderer-process-limit`, `in-process-gpu`).
Etap 3 potwierdza obserwatora (bit 1) i zakres obrazu CEF (bit 2). Od `417d4fd8a01b` etap 4 podaje liczbę bitów
maksymalnego adresu aplikacji według `GetSystemInfo`. Wpisy nie zawierają argumentów ani ścieżek.

[Chromium 150.0.7871.253](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/DEPS) przypina V8
`b1524991`. [Limit w Windows](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/base/sys-info.cc) to ostatni adres aplikacji plus jeden.
[Inicjalizacja](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/sandbox/sandbox.cc) zaokrągla limit systemowy w górę do potęgi dwójki i bierze
mniejszą wartość z niego i limitu sprzętu. Wynik musi być większy niż [rozmiar piaskownicy x64](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/include/v8-internal.h)
wynoszący 1 TiB. Łatka Wine 1260 przy `PW_PS5_VIRTUAL_LIMIT=1` zgłasza `0xfc00000000` (1008 GiB).
Po zaokrągleniu wychodzi dokładnie 1 TiB, co nie spełnia warunku. Lokalne odtworzenie z funkcją forka potwierdziło
konflikt. Wyjaśnia on błąd startu, ale nie dowodzi dokładnego miejsca wyjątku w tej kompilacji biblioteki.

Dla silnika BeamNG x64 z CEF 150 i pomocnikami launcher pozostawia domyślne 47 bitów Wine.
Zachowuje `PW_PS5_HIGH_RESERVE_SHIFT=1`, jawne wybory gracza, limit czterech pomocników i progi pamięci fizycznej.
Na PS5 renderer zgłosił `1:4:2f` (47 bitów) oraz `1:3:03`. Zakończył się kodem 0 zamiast `0x80000003`.
Wcześniej silnik zgłosił `OnRenderProcessTerminated 4` dla `MainGEUI`. W [tej rewizji CEF](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_types.h)
4 oznacza `TS_LAUNCH_FAILED`. Host odmówił startu drugiego renderera przy `running=4 max=4` i 97 plikach.
Późniejszy błąd przeglądarki w wierszu 145 nastąpił podczas zamykania. Po powrocie launcher reagował.

## Menu główne i pozostały problem z pamięcią na PS5

**1.4.8 GPU/RADV `344f287038f6` / .42, 2026-12-19, tylko test lokalny.** Gracz potwierdził widoczne menu
i reakcję na pada. Próba dotyczyła BeamNG.drive 0.41.0.0 build 332972 z USB, z pliku
`Bin64/BeamNG.drive.x64.exe`, z D3D12 i pomocnikami. Nie testowano jazdy.
Wcześniejsze próby wymagały restartu konsoli. Ze względu na problem z pamięcią nadal odradzamy uruchamianie gry.

Wcześniej pośrednik rozpoznawał `--type=renderer` w argumentach Windows, ale nie rozpoznawał tego typu w wywołaniu
zwrotnym CEF. Nowy build sprawdza ciągi bajtowe w CEF 150 przed odczytem programu lub typu procesu jako UTF-16.
CEF dopuszcza [różne reprezentacje tekstu](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_string.h).
W etapie 5 bit 1 oznacza ciągi bajtowe, bit 2 oznacza typ o długości ośmiu jednostek. Przeglądarka zgłosiła
`0:5:01`, oba renderery `1:5:03`. W tym wariancie pośrednik przekazuje przełączniki usług przeglądarki
jako ciągi bajtowe i zachowuje istniejące listy funkcji. Reguła startu dodatkowo podaje silnikowi
`--in-process-gpu` i `--enable-features=NetworkServiceInProcess2` z zachowaniem wyborów gracza.
Obie zmiany sprawdzono łącznie.

| Zdarzenie w sesji | Wynik |
| --- | --- |
| Start pomocników | Magazyn danych, dwa renderery i metryki. Brak osobnych procesów GPU i sieci. Cztery starty, zero odmów. Proces metryk zakończył się kodem 1. |
| MainGEUI | Lokalna pamięć podręczna interfejsu załadowana po 39,41 s. Gra zgłosiła menu główne po 57,21 s i gotowość UI po 57,34 s. Brak `OnRenderProcessTerminated` przy starcie. |
| Pamięć | Dostępna pamięć elastyczna spadła z 385 MiB do 29 MiB przy ostrzeżeniu, następnie do 0 MiB przy 5774 MiB wolnej pamięci bezpośredniej. Wine zgłosił 48 nieudanych mapowań i błąd pamięci współdzielonej 12. |
| Zamykanie | Po żądaniu wyjścia z nakładki renderer 3 zakończył się [kodem braku pamięci Chromium](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/allocator/partition_allocator/src/partition_alloc/oom.h) `0xe0000008`. Host wrócił przez `close-timeout`, `readers=0 killed=0 left=0 stop_drops=2`, `status=0 pending=0`. |

Późniejsze błędy alokacji to osobny problem od wcześniejszych awarii startu renderera. Pomiary nie wskazują,
które alokacje odpowiadają za cały spadek. Kolejny pomiar powinien śledzić liczbę i rozmiar aktywnych widoków
pamięci współdzielonej w czasie. Łączna liczba mapowań nie dowodzi wycieku. Przyczyna restartu PS5 pozostaje nieznana.

## Wycofanie do 1.4.7 / .41

Po zamknięciu gry i aplikacji przywróć hosta .41 razem z aplikacją z `dist/known-good/7c8ffc051aea/package/`.
Uzgodnij lokalny zapis wdrożenia z przywróconą wersją. Wersje używają tych samych funkcji, ale aplikacja
wybiera konkretny katalog runtime’u, a host jest wspólny dla obu wersji.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.41-in-title/UPSTREAM-0.2.0-ps5pcgl.41.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --lock "$lock"
```
