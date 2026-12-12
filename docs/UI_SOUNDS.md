# Dźwięki interfejsu

[English version](en/UI_SOUNDS.md)

Stan: **potwierdzone na PS5 2026-11-02** (wersja 1.0.1, build `16b95e2207d1`, instalacja folderowa): dźwięki ruchu i zakładek oraz przełącznik działają (użytkownik: „wszystkie funkcje działają”).

## 1. Cel

Krótki dźwięk przy przesuwaniu kursora po elementach menu i przy zmianie zakładki (biblioteka, szczegóły gry), jak w menu
konsoli. W Ustawieniach wiersz „Dźwięki interfejsu” (EN „Interface sounds”): **Włączone** (domyślnie) / **Wyłączone**.

## 2. Dźwięki

Oba dźwięki są syntezowane w kodzie (`src/ui_sound.c`), bez plików dźwiękowych i bez cudzych próbek: 48 kHz, 16 bitów,
stereo (ten sam sygnał w obu kanałach), sinusy z wykładniczym wygaszaniem i narastaniem 1 ms (bez trzasku na początku).

| Dźwięk | Kiedy | Brzmienie | Długość |
| --- | --- | --- | --- |
| Ruch (`UI_SOUND_MOVE`) | kursor przeszedł na inny element: lista, siatka biblioteki, karuzela Start, klawiatura ekranowa, przyciski okna, przewijanie tekstu w zakładce „Opis” | krótkie „tyknięcie” ok. 2,1 kHz z cichą oktawą | ok. 30 ms |
| Zakładka (`UI_SOUND_TAB`) | zmiana zakładki biblioteki (L1/R1 albo wiersz „Pokaż” w menu □) i zakładki szczegółów gry „Informacje” \| „Opis” | dwa tony (ok. 1,05 i 1,57 kHz), mocniejszy niż ruch | ok. 85 ms |

- Kursor na brzegu listy, która się nie zawija (np. ostatni przycisk okna), nie daje dźwięku: nawigacja liczy ruch tylko przy
  faktycznej zmianie fokusu (`Navigation.moves`). Listy Ustawień i menu się zawijają — przejście z ostatniego wiersza na pierwszy
  jest ruchem.
- Zmiana wartości wiersza (←/→, ✕) nie ma dźwięku; zamknięcie zakładki „Opis” przez wyjście ze szczegółów też nie.
- Zakładka wygrywa z ruchem w tej samej klatce; nowy dźwięk przerywa poprzedni (szybkie przewijanie nie kolejkuje dźwięków).
- Głośność ustawia konsola (port główny systemu); aplikacja nie ma osobnego suwaka.

## 3. Kod

- `src/app_shell.c` (czysty, bez IO): na końcu `app_shell_update_ui` ustawia `AppActions.sound` = `APP_SOUND_TAB`, gdy w klatce
  powstała intencja `UI_INTENT_TAB` albo w szczegółach przełączyła się zakładka „Opis”, inaczej `APP_SOUND_MOVE`, gdy wzrósł
  licznik `moves` nawigacji.
- `src/video_ps5.c` (pętla klatki, tylko UI 2.0): odtwarza dźwięk, gdy preferencje są wczytane i `UiPrefs.sounds_off == 0`
  (przed wczytaniem preferencji — nic, żeby „wyłączone” nigdy nie zagrało przy starcie).
- `src/ui_sound.c`: jeden wątek z portem `sceAudioOut` (użytkownik systemowy `0xFF`, port główny, 256 próbek na wywołanie
  `sceAudioOutOutput`, S16 stereo, jak backend dźwięku SDL dla PS5). Port otwiera się przy pierwszym dźwięku i zostaje do końca
  działania aplikacji; po dźwięku wątek wysyła dwie porcje ciszy i zasypia. `ui_sound_play` nigdy nie blokuje wątku UI.
  Błąd inicjalizacji, otwarcia portu albo wyjścia wyłącza dźwięki do końca tego uruchomienia (raz zgłoszony w diagnostyce).
  Poza aplikacją natywną (wariant payload, testy hosta) obiekt jest cichy.
- Preferencja: `ui-prefs.bin` **wersja 6**, bajt 19 bit 3 = „wyłączone” (`UiPrefs.sounds_off`). Plik zapisuje najniższą wersję,
  która mieści wartości, więc przy włączonych dźwiękach starsze buildy nadal czytają plik; starsze pliki (v1–v5) wczytują się
  z dźwiękami włączonymi. Intencja `UI_INTENT_PREF_SOUNDS` (wartość 1 włącz, 0 wyłącz).
- Teksty: `shell.item.set_sounds`, `shell.value.on`/`off`, `sys.settings.help.sounds` (`lang/pl.lang`, `lang/en.lang`).

## 4. Diagnostyka `ui.sound`

Stałe kody (`UI_SOUND_D_*`), drugi parametr 0 albo ujemny kod SCE — nigdy dane: 1 port otwarty, 2 `sceAudioOutInit` nie
powiodło się (tylko informacja, decyduje otwarcie portu), 3 otwarcie portu nie powiodło się, 4 `sceAudioOutOutput` nie powiodło
się, 5 nie udało się utworzyć wątku. Dekoder `scripts/diagnostics.py` przyjmuje tylko kody 1–5 z wartością ≤ 0.

## 5. Testy (host)

- `tests/test_ui_sound.py` (ASan/UBSan): długości, cisza po końcu, brak przesterowania i trzasku, ten sam wynik przy dowolnym
  podziale na porcje, nieznane rodzaje = cisza, obiekt hosta cichy.
- `tests/test_app_shell.py` (scenariusze 56 i biblioteki/szczegółów): wiersz „Dźwięki interfejsu” (wartości, intencje),
  `AppActions.sound` — ruch w siatce i liście, zawinięcie listy, L1/R1 w bibliotece, „Informacje” \| „Opis”, brak dźwięku
  przy zmianie wartości i przy wyjściu ze szczegółów.
- `tests/test_ui_bridge.py`: `ui-prefs.bin` v6 (kodowanie, migracja v5 → dźwięki włączone, uszkodzony bajt 19), intencja.
- `tests/test_diagnostics.py`: zdarzenie `ui.sound`.

## 6. Próby PS5

| Nr | Próba | Oczekiwane |
| --- | --- | --- |
| S1 | Ruch po Start, bibliotece, Ustawieniach, menu □ | tyknięcie przy każdym przejściu, brak przy próbie wyjścia poza brzeg okna/przycisków |
| S2 | L1/R1 w bibliotece; „Informacje” \| „Opis” w szczegółach | dźwięk zakładki |
| S3 | Ustawienia → „Dźwięki interfejsu” → Wyłączone; ruch i zakładki; restart aplikacji | cisza, także po restarcie |
| S4 | Włączone ponownie | dźwięki wracają od razu |
| S5 | Szybkie przewijanie (przytrzymanie strzałki, L2/R2 w bibliotece) | brak zacięć obrazu i kolejki dźwięków |
| S6 | Gra uruchomiona z aplikacji, powrót | dźwięk gry bez zakłóceń (aplikacja jest wtedy zamknięta); po powrocie dźwięki działają |
| S7 | Log `ui.sound` | `1` (port otwarty) przy pierwszym dźwięku; żadnych kodów 2–5 |
