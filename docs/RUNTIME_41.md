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
