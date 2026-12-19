# Runtime `0.2.0-ps5pcgl.41` — kandydat dla BeamNG.drive

[English version](en/RUNTIME_41.md)

**Nie uruchamiaj gry.** Po wcześniejszej próbie konsola wyłączyła się lub zrestartowała już po powrocie do launchera.
Przyczyna jest nieznana. Przebieg wcześniejszych prób opisuje [zgłoszenie #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8).
To zmiany źródłowe dla aplikacji 1.4.7 i runtime’u .41. Nie sprawdzono ich na PS5.

## Warunki uruchomienia

Reguła wymaga `BeamNG.drive.x64.exe` i pliku `crashrpt.dll` obok niego. **Działa też przy wyłączonych procesach
pomocniczych.** Dopisuje raz `-nocrashreport`, żeby silnik nie czekał na CrashSender, chyba że gracz ustawił
własne argumenty lub podano `-crashreport`. Domyślne `PW_PS5_HIGH_RESERVE_SHIFT=1` i `PW_PS5_VIRTUAL_LIMIT=1`
korzystają z Wine 1266 i 1260. Bez przeniesienia rezerwacji 32 GiB gra otrzymywała `0xc0000018`.
Ustawienia profilu mają pierwszeństwo. Reguła nie zmienia API grafiki.

Przy wykrytym CEF i włączonych przez gracza procesach pomocniczych (`PW_CHILDREN=1`) aplikacja dodaje
`PW_CEF_BUDGET=1`. Brak miejsca na tę zmienną zatrzymuje start. Wartość 0 wyłącza regułę CEF. Do próby potrzebny jest czysty profil bez ustawień z eksperymentu.
Pośrednik z kodem 11 prosi Chromium o jeden renderer (`--renderer-process-limit=1`). Chromium może mimo to
zażądać kolejnego procesu. Sam limit nie potwierdza działania MainGEUI.

## Łatki i diagnostyka

- **0130 / Wine 1283**. Host sprawdza nazwę silnika i oba przełączniki. Ustawia `WINE_PS5_CACHED_FILES=16`
  i `WINE_PS5_PARK_FILES=24` przed startem Wine. Dopuszcza najwyżej cztery procesy pomocnicze, także przy starym
  `PW_CHILDREN_MAX=5`. Niższy limit zostaje. Pomocnik domyślnie rezerwuje 192 GiB przestrzeni adresowej, żeby zmieścić
  ciągłe 64 GiB. Jawne `PW_CHILD_HIGH_RESERVE_GB` ma pierwszeństwo. Limity globalne i próg odmowy startu pozostają bez zmian.
- **0131** dodaje liczniki według roli procesu, nadzór nad rendererem oraz zamykanie pomocników przed powrotem.
  Host blokuje nowe starty, wysyła STOP, po 2 s kończy pozostałe procesy i do 3 s sprawdza ich obecność.
  Czeka też krótko na zakończenie pracy czytników.
- **0132** zachowuje limit z profilu przed pierwszą klatką gry (domyślnie 180 s). Liczą się klatki gry
  z GDI/VideoOut i Vulkan, bez animacji ładowania launchera. Po pierwszej klatce 90 s jednoczesnego braku
  nowych klatek i aktywności renderera w serwerze Wine wywołuje prośbę o zamknięcie (`stall=1`).
  Bez danych serwera host zapisuje raz `census=0` i pomija tę dodatkową regułę. Zwykły limit braku klatek nadal działa.
  `no_frame_s=0` wyłącza obie reguły dotyczące klatek.

Po przerwie w próbkowaniu dłuższej niż 5 s zegary zaczynają od nowa. Osobny wątek po 120 s bez postępu pętli
tytułu zgłasza jej żądanie zamknięcia (`stall=2`). Może przejąć zamykanie dopiero po kolejnych 10 s bez odpowiedzi
(`stall=3`). Wznowienie anuluje stare żądanie. Tylko jeden wątek wykonuje powrót. Pozostałe czekają na sygnał
zakończenia najwyżej 25 s. Gdy blokada wysyłania jest zajęta, host ponawia próbę wysłania STOP do czterech razy
co 2 ms. `stop_drops` zlicza niewysłane polecenia. Awaryjne zakończenie procesów nadal działa.

Wpisy `PW_CEF` zawierają kody i liczniki. Role 1–7 oznaczają kolejno GPU, sieć, magazyn danych, renderer, metryki,
inną usługę i pozostałe procesy. `id` oznacza kolejność startu. `reserve=1/0/-1` oznacza pełny obszar, mniejszy obszar
lub brak raportu. `file_refusals` zlicza odmowy z powodu plików. `exit=1/2` podaje kod wyjścia, 3 sygnał, 4 błąd startu, 5 brak importu, 0 brak danych.
Przy odbiorze trzeba potwierdzić reakcję menu na sterowanie, `readers=0`, `left=0`, brak oczekujących klatek
i stabilność launchera po powrocie. Sam koniec logu nie wyklucza restartu. Wycofanie do pary 1.4.6 / [.40](RUNTIME_40.md).

## Pakiet (2026-12-19, kandydat, niewydany)

Jeden przebieg każdego kroku (bez porównania powtarzalności): `wine-ps5`, `title`, `title --in-title`, `template-overlay`, `pin`, `package --in-title`, `publish` (pliki lokalne). Seria Wine 292 łatek `bea6da9e…`; względem `.40` zmienił się tylko `ntdll.prx` (`e7fb9256…`, 898 898 B) i jego `ntdll.prx.elf`.

| Plik | Rozmiar (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin` (tytuł, 131 łatek, `824e5fb3bbea`) | — | `897ebdf82eead4747750c4c76295ad0a1b90d1ff2c519152db33ccb46f213636` |
| `pw.bin` (host w tytule) | 365167 | `b17de71901c0787ad4b67af2cbfd845e03ceaaa8a7e98d5d2b48d21d28774d8a` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.41.zip` (pakiet in-title) | 374536607 | `b4e9dbc5e9b1cc6b7d27c0a977aba03d6874467308cd8908c21bd300e9694714` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.41.zip` (wydanie) | 374346753 | `7d0aeca1fae6b1f3f9292ab893e9e4feb0a0b2931d0e22cae06fea8e7a4ea7aa` |
| `ps5pcgl-template-0.2.0-ps5pcgl.41.zip` (wydanie) | 150526683 | `2d777b893ea83696b3e2523b0b56829a09c21b4e3cd45a8e614b27e601eb98d6` |
| `UPSTREAM-0.2.0-ps5pcgl.41.json` (kopia locka do wycofania) | 319023 | `aa611091c84823876266bc91ea572efe5564caf2a5944661e3b73855c251011a` |

Testy: `test_runtime*.py` 770, OK (11 pominiętych), `test_runtime_bump` 25 OK. Aplikacja 1.4.7 GPU/RADV `7c8ffc051aea` przypina `.41`. Próby na konsoli: `docs/APP_147_VERIFICATION.md`.
