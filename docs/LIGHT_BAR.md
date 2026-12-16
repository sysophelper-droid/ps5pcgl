# Podświetlenie pada w kolorze okładki (1.4.5)

[English version](en/LIGHT_BAR.md)

Gdy na ekranie jest menu aplikacji (UI 2.0), pasek świetlny DualSense przyjmuje dominujący kolor okładki gry, na której stoi
kursor. Funkcja jest **domyślnie włączona** i ma przełącznik w Ustawieniach.

Test hosta `test_pad_lightbar` sprawdza wybór koloru, ograniczenie liczby zapisów i przywracanie koloru systemu.
Próby na PS5 obejmują szybkie przewijanie okładek, ponowne podłączenie pada oraz powrót z gry do menu.

## 1. Co gracz widzi

- Ustawienia → **Ogólne** → **„Podświetlenie pada”**: Włączone (domyślnie) / Wyłączone. Krzyżyk, ← i → przełączają.
- Włączone: kolor paska zmienia się razem z kursorem — kafelek siatki biblioteki, karta karuzeli ekranu startowego, ekran gry i
  okna nad nim (profil, opcje). Gra bez okładki, z okładką czarno-białą albo szarą, oraz ekrany bez gry (Ustawienia, Konta):
  kolor systemu. Okładka jeszcze się wczytuje: zostaje poprzedni kolor (bez migania przy przewijaniu).
- Kolor systemu wraca: przed uruchomieniem gry (od chwili sprawdzania przed startem), gdy aplikacja przechodzi w tło, przy
  wyjściu z aplikacji (także „Uruchom ponownie” po aktualizacji) i po przełączeniu na Wyłączone.

## 2. Kolor okładki

`lightbar_cover_color` (`src/pad_lightbar.c`) liczy kolor raz na okładkę z już zdekodowanej miniatury (180 × 270, XRGB32):

1. Próbki z siatki najwyżej 32 × 32 punktów (obrazy do 4096 × 4096; większe i niepoprawne — odmowa, bez czytania poza obrazem).
2. Pomija prawie czarne (jasność < 40/255), prawie białe (najmniejszy kanał > 215) i szare (nasycenie < 50/255) próbki.
3. Kolorowe próbki trafiają do 24 przedziałów odcienia (po 15°) z wagą nasycenie × jasność; wygrywa przedział z sąsiadami
   o największej wadze, kolor to ich średnia ważona.
4. Mniej niż 2% kolorowych próbek → brak koloru (kolor systemu).
5. Wzmocnienie: nasycenie × 2 + 60 (najwyżej 255), pełna jasność — dioda wypłukuje blade barwy, a o rozróżnieniu okładek
   decyduje odcień.

Pamięć: 64 ostatnie okładki (AppID + tekstura miniatury), także „brak koloru”; nowa tekstura (zmieniona okładka) liczy się od
nowa, najstarszy wpis jest zastępowany.

## 3. Zapisy do pada

- `lightbar_step` raz na klatkę: kolor zapisywany (`scePadSetLightBar` przez `pad_light_set`, `src/input_ps5.c`) tylko gdy się
  zmienia, **najwyżej raz na 100 ms** — kursor przelatujący przez okładki nie zalewa pada zapisami, a ostatni kolor dochodzi.
- Powrót koloru systemu (`scePadResetLightBar`, `pad_light_reset`) **bez opóźnienia**, tylko gdy wcześniej zapisaliśmy kolor.
- Nieudane wywołanie: ponowienie po 1 s (kolor albo powrót), kod w diagnostyce. Wyjątek: gdy gra się uruchamia, powrót koloru
  systemu nie czeka na to opóźnienie — próba od razu i w każdej klatce aż do skutku (szybki start nie dostaje naszego koloru).
- Stan klatki (`lightbar_state`, `src/pad_lightbar.c`): „start gry” = `UI_LAUNCH_PREFLIGHT`..`UI_LAUNCH_WAITING`
  (`lightbar_launching`; `_Static_assert` pilnuje kolejności stanów — nowy stan trzeba tam zaklasyfikować).
- Nowy uchwyt pada (ponowne połączenie, zmiana użytkownika): stan zapomniany — nowy uchwyt ma kolor systemu, kolor zapisany
  od nowa.
- Tło: `sceSystemServiceGetStatus` co 500 ms, bajt 5 (`isInBackgroundExecution`). Gdy funkcja zwraca błąd, wykrywania tła nie ma
  (raz `ui.lightbar 4`); start gry i wyjście nadal przywracają kolor.
- Wyjście: przy sprzątaniu `video_show_screen`, zanim pad zostanie zamknięty. Awaria procesu: kolor zostaje do zamknięcia uchwytu
  przez system (nie sprawdzone na konsoli).
- **Ograniczenie — tło:** powrót koloru w tle działa tylko, dopóki pętla UI aplikacji działa. Jeśli system wstrzymuje aplikację,
  gdy tylko opuści pierwszy plan, sprawdzanie co 500 ms nie zdąży tego zauważyć — wtedy o kolorze paska decyduje system
  (do sprawdzenia na konsoli, próba L8). Bajt 5 statusu to układ z OpenOrbis/PS4; pole, które się nigdy nie zmienia, nie
  zostanie wykryte (zasada „najpierw odczyt 0” chroni tylko przed zablokowanym 1).

## 4. Diagnostyka (`ui.lightbar`, INFO)

| `result` | Znaczenie | `error` |
|---|---|---|
| 1 | wywołanie paska nie powiodło się (pierwsze z serii) | ujemny kod SCE |
| 2 | wrócił kolor systemu | 1 start gry, 2 tło, 3 wyjście |
| 3 | zmiana stanu tła | 0 pierwszy plan, 1 tło |
| 4 | `sceSystemServiceGetStatus` nie działa (raz) | kod SCE |
| 5 | przy wyjściu: liczba zapisów koloru | 0–1 000 000 |

Nigdy kolory, AppID ani nazwy gier.

## 5. Ustawienie i plik

`UiPrefs.ext_flags` bit 0 (`UI_EXT_LIGHTBAR_OFF`) w nowym pliku **`ui-ext.bin`** obok `ui-hz.bin` (24 B: `"PS5UIEX1"`, u32 wersja
1 @8, u32 flagi @12, zera @16..19, CRC-32 bajtów 0..19 @20). 1.4.4 i starsze go nie otwierają — wycofanie nie traci niczego, co
znają, a pasek po prostu nie świeci kolorem. Brak, uszkodzony albo nowszy plik = domyślne (Włączone). Bity nieznane tej wersji są
zachowywane przy zapisie. Intencja `UI_INTENT_PREF_LIGHTBAR` (1 wł. / 0 wył.), zapis na workerze jak pozostałe pliki ustawień
(każdy plik osobno). Klucze i18n: `settings.lightbar`, `settings.lightbar_help_on`, `settings.lightbar_help_off`,
`settings.lightbar_extra` (+ opis grupy Ogólne).

## 6. Moduły i testy

- `src/pad_lightbar.c/.h` — kolor, pamięć, decyzje i limit zapisów (czysta logika, testy hosta).
- `src/input_ps5.c` — `pad_light_set` / `pad_light_reset` na uchwycie pada.
- `src/ui_screens.c` — `ui_view_focus_game` (gra w fokusie).
- `src/video_ps5.c` — pętla klatek: stan (ustawienie, start gry, tło, menu), okładka, zapis, przywrócenie przy wyjściu.
- `src/ui_bridge.c` — `ui-ext.bin` (`ui_prefs_ext_encode/decode`); `src/app_shell.c`, `src/ui_screens_system.c` — wiersz i opis.
- Testy: `tests.test_pad_lightbar` (syntetyczne obrazy, odmowy, pamięć, limit 100 ms, powrót przy starcie gry i wyjściu, ponowienia),
  `tests.test_ui_bridge` (plik `ui-ext.bin`, zapis i odczyt po restarcie), `tests.test_app_shell` (wiersz), `tests.test_ui_screens`
  (`settings-lightbar`), `tests.test_diagnostics` (`ui.lightbar`).
