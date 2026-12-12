# Wpisywanie tekstu: skróty pada i klawiatura USB

[English version](en/TEXT_INPUT.md) · Odbiór: TEXT_INPUT_VERIFICATION.md

Dotyczy obu klawiatur ekranowych aplikacji (UI 2.0):

- **wyszukiwanie w bibliotece** (`NAV_SEARCH`, `SearchEditor`, 64 znaki / 128 B),
- **pole tekstowe** (`NAV_TEXT`, `TextEditor`, do 511 B): parametry uruchomienia, zmienne środowiska, klucz SteamGridDB,
  kod Epic, kod/adres GOG, nazwa gry lokalnej, „Wyszukaj dane gry…”, „Szukaj okładek inną nazwą…”.

Prośby użytkownika: skróty pada (2026-10-30), klawiatura USB w całej aplikacji (2026-10-29).

## 1. Kursor w tekście

Pole ma kursor wewnątrz tekstu (wcześniej edycja tylko na końcu). Kursor to przesunięcie w bajtach, zawsze na granicy
znaku UTF-8 (`text_caret`); ruch, usuwanie i wstawianie działają na całych znakach (np. „ż” = 2 bajty). Klawisze
ekranowe, spacja i „Usuń znak” działają w miejscu kursora; „Usuń znak” usuwa znak **przed** kursorem. Po otwarciu pola
i po „Ze Steam” kursor stoi na końcu. Długi tekst jest przewijany tak, by kursor był widoczny („…” z lewej).

Funkcje (`src/library_search.c`): `search_editor_edit`/`text_editor_edit` (`TEXT_MOVE_LEFT/RIGHT/HOME/END`,
`TEXT_ERASE_BACK/FORWARD/ALL`), `search_editor_insert`/`text_editor_insert` (jeden znak, poprawny UTF-8, bez znaków
sterujących; limit bajtów i znaków jak dotąd), `*_shift`, `text_case_swap`.

## 2. Skróty pada

| Przycisk | Działanie |
|---|---|
| ✕ | wpisuje zaznaczony klawisz (bez zmian) |
| L2 / R2 | kursor w lewo / w prawo (przytrzymanie powtarza: 450 ms, potem co 130 ms) |
| L1 | usuwa znak przed kursorem |
| R1 | spacja |
| △ | czyści pole |
| Options | zatwierdza: „Szukaj” / „Zapisz” (z tymi samymi regułami co klawisz na ekranie) |
| ○ | anuluje (bez zmian) |
| R3 | Shift jednorazowy: następny klawisz-litera wpisuje się wielką literą (na stronie „ABC” — małą), potem Shift się wyłącza |
| L3 | następna strona znaków „abc” → „ABC” → „#+= ąę” (tylko pole tekstowe; dawniej △) |
| □ | bez zmian: w polu parametrów „Ze Steam” |

Shift działa też na polskie litery (ą→Ą …). Spacja nie zużywa Shiftu. Stan widać w wierszu nad polem: ikona R3
i napis „Shift” (podświetlony, gdy włączony); klawisze pokazują wtedy litery w tej wielkości, jaką wpiszą.

Podpowiedzi na dole ekranu (maks. 8): wyszukiwanie — ✕ Wpisz, L2 R2 Kursor, L1 Usuń, R1 Spacja, △ Wyczyść,
Options Szukaj, ○ Anuluj; pole tekstowe — to samo z „Zapisz” i L3 (nazwa następnej strony), w polu parametrów
□ Ze Steam zamiast ✕ Wpisz. Pomoc (Options → Pomoc) ma wiersz „Pisanie” (L3 + R3).

## 3. Klawiatura USB

Fizyczna klawiatura podłączona do PS5 wpisuje tekst do otwartej klawiatury ekranowej:

| Klawisz | Działanie |
|---|---|
| znaki | wstawiane w miejscu kursora |
| Enter (też na klawiaturze numerycznej) | zatwierdza („Szukaj” / „Zapisz”) |
| Esc | anuluje (jak ○) |
| Backspace / Delete | usuwa znak przed / za kursorem |
| ← / → , Home / End | kursor |
| Caps Lock | przełącza wielkie litery (tylko litery) |

**Biblioteka:** wpisanie znaku (poza spacją) na siatce biblioteki otwiera **nowe** wyszukiwanie z tym znakiem.

**Układ:** US + polskie znaki „Polski (programisty)”: prawy Alt (albo Ctrl + lewy Alt) + a c e l n o s x z →
ą ć ę ł ń ó ś ź ż, z Shiftem lub Caps Lockiem wielkie. Skróty z Ctrl, lewym Altem lub Win nie wpisują nic.
Klawiatura numeryczna zawsze wpisuje cyfry (stan Num Lock systemu nie jest czytany). Powtarzanie: ostatnio wciśnięty
klawisz (znaki, Backspace, Delete, strzałki) po 450 ms co 50 ms; Enter, Esc i Caps Lock się nie powtarzają.
Stan Caps Lock jest liczony przez aplikację (od startu wyłączony), nie czytany z systemu.

**Architektura** (`src/input_keyboard.c/.h`):

- część czysta, testowana na hoście: `kbd_parse_state` (rekord 96 B), `kbd_map` (kod HID → znak/klawisz),
  `kbd_feed` (nowe wciśnięcia, powtarzanie, Caps Lock, „rollover” ignorowany);
- warstwa platformowa (`PS5PCGL_NATIVE_APP`): moduł systemowy `libSceKeyboard` ładowany po id **0x0106**
  (`sceSysmoduleLoadModule`; ładowanie po ścieżce system odrzuca 0x80020063), uchwyt modułu przez
  `sceSysmoduleGetModuleHandleInternal(0x0106 | 0x80000000)`, funkcje przez `sceKernelDlsym`: `sceKeyboardInit`,
  `sceKeyboardOpen(user, 0, 0, param[8])`, `sceKeyboardReadState(handle, state[96])`, `sceKeyboardClose`. Tak samo
  robi prospero-win (`native/pw_hid_ps5.c`, pozycja 55a — działa na konsoli) i Playden w swoim UI;
- `video_ps5.c` czyta klawiaturę co klatkę (użytkownik: ten sam co pada, `sceUserServiceGetForegroundUser`) i przekazuje
  zdarzenia przez `app_shell_keys`; `app_shell` kieruje je do otwartego pola. Kolejka (32 zdarzenia na klatkę)
  jest zerowana po użyciu (tekst może być sekretem: kody, klucze).

**Podłączanie/odłączanie:** gdy `sceKeyboardOpen` zawiedzie (brak klawiatury), próba co 2 s; błąd odczytu zamyka
uchwyt i ponawia otwarcie po 2 s; bajt „connected” = 0 to odłączenie (puszczenie klawiszy). Brak modułu lub funkcji →
klawiatura wyłączona do końca uruchomienia, aplikacja działa jak wcześniej.

**Start gry:** na czas przygotowania i startu gry (`UiLaunch` w stanach PREFLIGHT, CLOUD, STARTING, WAITING) aplikacja
zamyka uchwyt klawiatury, żeby gra (prospero-win) mogła ją otworzyć dla siebie (55a); po powrocie otwiera ją ponownie.

## 4. Diagnostyka

Zdarzenie `input.raw` (to samo co mapa przycisków pada; kody pada 1–5), kody klawiatury w polu `result`, wartość
w `error`. **Nigdy** kody klawiszy, znaki ani tekst.

| result | Znaczenie | error |
|---|---|---|
| 20 | `sceSysmoduleLoadModule(0x0106)` | status (raz) |
| 21 | znalezione funkcje | bity: 1 Init, 2 Open, 4 ReadState, 8 Close (raz) |
| 22 | `sceKeyboardInit` | status (raz) |
| 23 | klawiatura otwarta | uchwyt |
| 24 | `sceKeyboardOpen` odrzucone | status (tylko przy zmianie) |
| 25 / 26 | klawiatura podłączona / odłączona | 0 |
| 27 | błąd `sceKeyboardReadState` | status |
| 28 | uchwyt zamknięty | 0 błąd odczytu, 1 start gry, 2 zmiana użytkownika, 3 koniec |
| 29 | kontrola układu: pierwsze 3 stany z klawiszami | wartość pola „liczba klawiszy” |
| 30 | klawiatura niedostępna | 1 brak importów, 2 brak uchwytu modułu, 3 brak Open/ReadState |

## 5. Ograniczenia

- Brak układów innych niż US + Polski (programisty); brak martwych klawiszy i metod wprowadzania (IME).
- Num Lock i Caps Lock systemu nie są czytane (pole „locks” rekordu nie jest używane).
- Klawiatura USB nie steruje resztą interfejsu (strzałki poza polem tekstowym nic nie robią).
- Dawny kontroler (`renderer.c`, awaryjny) ma tylko wyszukiwanie: USB działa w nim, skróty pada nie.
- Niepewne do próby na konsoli: czy `sceKeyboardOpen` w aplikacji zwraca uchwyt także bez podłączonej klawiatury
  (obie drogi obsłużone) i czy uchwyt aplikacji w tle nie blokuje klawiatury grze (zamykany na czas startu gry).

## 6. Testy hosta

- `tests.test_library_search` — kursor na granicach UTF-8, wstawianie w środku z limitem, odrzucanie znaków sterujących,
  Shift jednorazowy, zamiana wielkości liter (też polskich), strony + Shift.
- `tests.test_input_keyboard` (`tests/input_keyboard_harness.c`, ASan/UBSan) — układ rekordu, mapa US, Shift, Caps Lock,
  polskie znaki (prawy Alt, Ctrl + lewy Alt), skróty bez znaków, klawisze specjalne, powtarzanie, rollover, pojemność,
  pętla platformowa na atrapach (brak klawiatury, ponawianie co 2 s, jednorazowy log błędu, podłączenie/odłączenie,
  błąd odczytu, zamknięcie na start gry, zmiana użytkownika); wariant `PS5PCGL_NATIVE_APP` bez funkcji systemowych.
- `tests.test_app_shell` (scenariusze 53 i 72) — skróty pada w obu klawiaturach, Options = zatwierdź, L3 strony,
  zdarzenia USB (znaki, Home/End, Delete, Backspace, Enter, Esc), litera w bibliotece otwiera wyszukiwanie.
- `tests.test_ui_screens` — wzorce: „search” (kursor w środku, Shift włączony), „game-profile-text-env” (kursor
  w środku), pozostałe pola tekstowe (nowe podpowiedzi, wskaźnik Shift), Pomoc (wiersz „Pisanie”).

## Poprawka po próbie PS5 (2026-10-30, aplikacja `05998cd14290`)

Na konsoli klawiatura nie działała: `input.raw` 20 = `0x80020063`, 30 = 2 — system odmawiał załadowania `libSceKeyboard`,
bo aplikacja ładowała moduł **po** nadaniu dostępu do `/data` przez Lapy (zmiana poświadczeń tytułu; to samo zmierzył
prospero-win, `pw_hid_ps5_preload`). Teraz `kbd_preload()` ładuje moduł na samym początku `prepare_data_root` (`main.c`),
przed nadaniem; późniejsze otwarcie tylko pobiera uchwyt modułu, a kod 20 podaje status wczesnego ładowania.
Test: `test_main_startup` (kolejność `kbd_preload` → `lapy`).
