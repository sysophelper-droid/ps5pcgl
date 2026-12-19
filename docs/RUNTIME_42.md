# Runtime `0.2.0-ps5pcgl.42` — kandydat dla renderera BeamNG.drive

[English version](en/RUNTIME_42.md)

**Nie uruchamiaj BeamNG.drive.** Po wcześniejszej próbie konsola wyłączyła się lub zrestartowała po powrocie do launchera.
Przyczyna pozostaje nieznana. [Zgłoszenie #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) pozostaje otwarte.
To propozycja zmian w źródłach, bez nowego przypięcia, kompilacji runtime’u ani próby na PS5.

## Wnioski z próby 2026-12-19

W aplikacji 1.4.7 z [runtime’em .41](RUNTIME_41.md) przekazanie startu z programu głównego do silnika zapisało argumenty
jako ustawienia gracza. Gra czekała na CrashRpt przed pierwszą klatką. Po ręcznym pominięciu CrashRpt ruszył
D3D12, ale menu pozostało czarne. Wystartowały cztery procesy CEF z pełną rezerwacją. Próba dodania drugiego
renderera przekroczyła limit czterech procesów (`refusal=1`, 98 plików, bez odmowy z powodu plików).
Po około 10 s pierwszy renderer zakończył się z kodem `0x80000003`. Odmowa i wyjątek to osobne zdarzenia.
Nie znamy miejsca wyjątku w rendererze. Wcześniejszy wyjątek w procesie gry w .40 pod przesunięciem
`0x8e0ffec` nastąpił po błędzie procesu GPU. Nadzór w .41 zamknął grę po utracie postępu.

## Zmiana w aplikacji i hipoteza

Reguła dla `BeamNG.drive.x64.exe` z sąsiednim `crashrpt.dll` dodaje brakujące `-nocrashreport` także po przekazaniu.
Jawne `-crashreport` wyłącza dodawanie. Istniejące argumenty pozostają bez zmian. Reguła działa też bez pomocników.

Tylko w profilu silnika z `PW_CHILDREN=1` i `PW_CEF_BUDGET=1`, po potwierdzeniu filtra przez hosta, pośrednik CEF
prosi Chromium o współdzielenie procesu w obrębie witryny (`--process-per-site`) i wyłącza
`SpareRendererForSitePerProcess`. Celem jest uniknięcie zbędnego startu przy zajętych czterech miejscach.
Nie wiemy, czy drugie żądanie dotyczyło procesu zapasowego ani czy jego odmowa wywołała wyjątek.
Pozostają `--renderer-process-limit=1`, niższy limit gracza, progi pamięci i plików oraz nadzór z .41.

W próbie .40 bez pomocników kod 02 według `cef_rule.h` wskazuje na Chromium 138 lub nowsze.
Dokładnej wersji nie znamy. Od tego progu wyłącznie w procesie przeglądarki powyższego profilu pośrednik dodaje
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

## Odbiór po osobnej zgodzie

Sprawdź przekazanie do silnika, pojedyncze `-nocrashreport`, pierwszą klatkę i reakcję menu na sterowanie.
Porównaj liczbę startów i odmów roli 4, wynik rezerwacji i kolejność kodów Chromium, wyjątku i wyjścia.
Brak kodu nie wyklucza awarii przed wywołaniem pośrednika. Sprawdź `readers=0`, `left=0`, `stop_drops`,
`pending=0` i stabilność launchera po powrocie. Inna gra z pomocnikami nie powinna emitować `PW_CEF`.
