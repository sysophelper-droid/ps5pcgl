# Ekrany i nawigacja — zadanie 20

[English version](en/APP_NAVIGATION.md)

Status 2026-10-22: **ukończone i potwierdzone na PS5**, build a101d60af21b. Połączono start, połączenie, konto, istniejący katalog
oraz podstawowy podgląd rzeczywistej pozycji. Zadania 21–31 nadal mają osobne
kryteria; nie odznaczamy pełnej biblioteki, okładek ani szczegółów z zadania 26.

## Kierunek interfejsu

Aplikacja dla właściciela PS5, obsługiwana z kanapy przez DualSense. Start ma
sześć czytelnych akcji: Biblioteka, Pomoc, Konto Steam, Połączenie, Ustawienia,
Zakończ. Każdy ekran pokazuje swoją pozycję w przepływie. Wyróżnikiem jest
spójne zaznaczenie: obramowanie akcji i jasny pionowy pasek wybranego wiersza.

Kolory: tło #172638, powierzchnia #23374c, aktywna powierzchnia #304c65,
fokus #7eccef, tekst #edf4f8, tekst pomocniczy #9cb1c4. Zachowujemy Barlow Semi
Condensed Semibold dla nagłówków i Barlow Regular dla treści oraz danych.
Obszar bezpieczny: 120 px po bokach, 1920×1080. Obecne fonty i backend są
sprawdzone na konsoli; zmiana struktury ma ułatwić obsługę, bez wymiany stylu.

    Start → Połączenie → Konto Steam → Biblioteka → Podgląd aplikacji
              ↓                         ↑                │
          Diagnostyka                    └── kółko ───────┘

Przegląd projektu przed implementacją: zachowujemy prosty układ telewizyjny,
a ograniczamy techniczne przyciski na zwykłych ekranach. Rzeczywiste nazwy i czas
pozostają w pamięci; podglądy na Macu używają wyłącznie danych syntetycznych.

## Zachowanie

- X otwiera wybrany ekran/wiersz lub wykonuje opisaną akcję.
- Kółko wraca do poprzedniego ekranu i jego zaznaczenia. Na starcie otwiera
  potwierdzenie zakończenia; „Zostań” jest zawsze pierwszym wyborem.
- Kierunki i gałka zachowują dotychczasowe powtarzanie oraz ochronę przed
  przyciskiem trzymanym podczas ponownego podłączenia pada.
- Biblioteka zachowuje filtr i stronę podczas podglądu oraz powrotu do menu.
  Powrót z podglądu nie pobiera danych ponownie.
- Wiersze biblioteki wybiera się góra/dół; przyciski pod listą mają siatkę 2×2.
  Podgląd pokazuje nazwę, AppID, typ i odebrany czas, bez pozorowania uruchamiania.
- Start sprawdza zapisaną sesję w tle. Nie rozpoczyna QR ani parowania samodzielnie.
  Wejście do biblioteki bez dostępu prowadzi do połączenia lub konta.
- Wyjście z próby QR nadal ją anuluje; otwarcie potwierdzenia wylogowania jej
  nie zmienia. Anulowanie potwierdzenia zachowuje poprzedni ekran i fokus.
- Szczegóły są czyszczone po utracie sesji lub unieważnieniu odczytu katalogu.
  Ustawienia startu pozostają zgodne z dotychczasowym zakresem 0–4: zmieniają
  zaznaczenie startowe; ich etykiety odpowiadają nowemu menu.

## Obsługa i granice zakresu

Na ekranie Start otwórz Bibliotekę bezpośrednio albo przez Konto Steam. Przy
ważnej zapisanej sesji nowy kod QR nie jest potrzebny. Połączenie udostępnia
sprawdzenie dostępu, parowanie, przejście do konta i osobną Diagnostykę sieci.
Ustawienia zawierają wybór kafelka startowego, zapis, odczyt i Diagnostykę zapisu.
Test przerwanego zapisu pozostaje wyłącznie w diagnostyce.

Biblioteka nadal pokazuje katalog własnych aplikacji, także DLC i narzędzia.
Filtr Gry oznacza typ Game według PICS. Podstawowy podgląd ma nazwę, AppID,
typ i czas z zaznaczonego wiersza. Okładki oraz pełne szczegóły i prezentacja
czasu po sortowaniu pozostają w zadaniach 23, 26–27. Obsługa wszystkich stanów
pustej biblioteki, błędów i cache ma osobny odbiór w 22, 28–29.

Historia ma najwyżej osiem ramek. Ponowne wejście do ekranu będącego przodkiem
skraca historię zamiast tworzyć cykl. W trybie dawnym otwarcie przy pełnej historii
jest ignorowane; w UI 2.0 najstarsza ramka jest usuwana (Options, okna i ekrany
otwierane same zawsze się otwierają; ○ z dna historii prowadzi na Start). Każdy ekran pamięta własny fokus; oba
potwierdzenia zawsze zaczynają od Zostań. Spóźniony odczyt konta lub katalogu
nie przestawia fokusu po ręcznym ruchu użytkownika.

Diagnostyka `navigation.focus` zapisuje tylko numer widoku (`result`) i indeks
zaznaczenia (`error`); ta druga liczba nie jest kodem błędu. Nie zapisuje nazw,
AppID ani zawartości podglądu. Utrata dostępu rozpoznana przez warstwę sieciową
czyści podgląd i kieruje do konta. Nie deklarujemy natychmiastowego wykrywania
zmian sesji na serwerze, gdy ekran konta jest zamknięty.

## Przegląd wizualny

Na Macu sprawdzono syntetyczne obrazy Startu, Biblioteki z aktywnym wierszem,
Podglądu, Połączenia, Ustawień oraz aktywnego Konta Steam. Tekst mieści się
w obszarze bezpiecznym, polskie glify są czytelne, a zaznaczenie odróżnia wiersz
od przycisków. Tekst aktywnego konta opisuje dostęp do biblioteki. Podglądy nie
zawierają danych konta użytkownika; czytelność na telewizorze potwierdza użytkownik.

Postęp. Raport sprzętowy i granice odbioru.

Od zadania 21 zatwierdzenie nowej próby QR automatycznie otwiera Bibliotekę.
Powrót do konta nie powtarza przejścia. [Obsługa QR](INTEGRATED_QR.md).

Od zadania 22 Biblioteka zaczyna od Gier. Odświeżenie wraca do Gier/strony 1;
synchronizacja, pusta biblioteka, pusty filtr i błąd mają osobne komunikaty.
[Lista gier](GAME_LIBRARY.md).

## UI 2.0 (WP-J1, 2026-10-25)

Od fali 2 nawigacja ma dwa modele sterowania w jednej maszynie stanów (`Navigation.ui2`):

- **dawny** (domyślny po `nav_init`, opisany wyżej) — Start 2×3, lista biblioteki po 8 wierszy, tylko ✕ i ○;
  zostaje jako tryb awaryjny, gdy zasoby UI 2.0 nie powstaną (brak pamięci), i dla dawnych testów;
- **UI 2.0** (`nav_set_ui2`, włączany przez `video_ps5.c`) — pełna mapa przycisków DualSense
  (△ □ L1 R1 L2 R2 L3 R3 Options Create panel), Start z karuzelą i 4 kafelkami (Biblioteka, Pobieranie,
  Konto Steam, Ustawienia), siatka biblioteki do 20 000 pozycji, listy (Szczegóły, menu □, menu Options,
  okno instalacji, Pobieranie) i potwierdzenia.

Nowe widoki (numery tylko dopisywane, diagnostyka `navigation.focus` akceptuje widok < 64 — od 1.4.3, wcześniej < 32 — i fokus ≤ 4095):
12 Menu (Options), 13 Opcje (menu □), 14 Instalacja, 15 Pobieranie, 16 Potwierdzenie. Fokus Startu:
kafelki 0–3, karuzela 16 + indeks. Options otwiera menu główne z każdego widoku poza klawiaturą i
dialogami; ○ zamyka nakładkę i przywraca fokus widoku pod nią.

WP-J2 (2026-10-25) dopisał widoki 17 Profil sterowania, 18 Wybór klawisza (siatka 11 × 6, bez zawijania),
19 Steam Cloud (decyzja), 20 Uruchamianie. W UI 2.0 wszystkie ekrany są rysowane listą rysowania
(Konto Steam z kodem QR, Wylogowanie i Zakończenie jako okna nad poprzednim ekranem, Połączenie,
Diagnostyka sieci/zapisu, Ustawienia jako lista 5 wierszy, Pomoc z legendą przycisków, klawiatura);
`renderer.c` zostaje tylko dla trybu dawnego. Na listach ← → zmienia wartość wiersza (Ustawienia,
Profil sterowania), z powtarzaniem przy przytrzymaniu.
Szczegóły, mapa przycisków, ekrany i diagnostyka: [UI_2.md](UI_2.md), weryfikacja: UI_2_VERIFICATION.md.

### Pasek górny i Pomoc (B2, B4 — 2026-10-29)

Prawy górny róg pokazuje osobno konto Steam i Epic Games: logo platformy, kolorowa kropka i krótki stan („Online”,
„Offline”, „Łączenie…”, „Wylogowywanie…”, „Błąd”, „Wylogowano”). Platforma wylogowana i bez gier w bibliotece (nigdy
tu nieużywana) jest ukryta, chyba że nie zostałaby żadna. Pomoc kończy wiersz „W grze”: przytrzymanie Options + Create
(ok. 1 s) zamyka grę i wraca do aplikacji; ta sama podpowiedź jest na ekranie uruchamiania, dopóki gra startuje.
Szczegóły i decyzja o ukrywaniu: [UI_2.md](UI_2.md) („Status kont w pasku górnym, skrót wyjścia z gry”).

## Język aplikacji (i18n, 2026-11-02)

Ustawienia → **„Język aplikacji / App language”** (ostatni wiersz; etykieta dwujęzyczna, żeby znalazł ją ktoś, kto nie
czyta bieżącego języka): **Systemowy (…)** / **Polski** / **English** (intencja `UI_INTENT_PREF_APP_LANGUAGE`; krzyżyk
i ← → zmieniają wartość). Cały ekran zmienia się od następnej klatki, bez restartu; wybór zapisuje się w `ui-lang.txt`
i nie zmienia ustawień „Język gier”. Przetłumaczone są wszystkie ekrany UI 2.0, zapasowy renderer UI 1.0, strona LAN GOG
i powiadomienia payloadów konsoli. Szczegóły, dowody (39 angielskich wzorców ekranów) i próby PS5:
[I18N.md](I18N.md) sekcje 9–11.

## Ustawienia, Konta i Pomoc (1.4.3)

Pierwsza próba 1.4.3 na konsoli pokazała Ustawienia jako jedną listę ponad 25 wierszy (konta, serwery, runtime, aktualizacje,
diagnostyka). Od 1.4.3 Ustawienia (`NAV_SETTINGS`) to lista grup; ✕ otwiera grupę (`NAV_SETTINGS_GROUP`, widok 32,
`AppShell.settings_group`), ○ wraca do listy z zachowanym fokusem. Prawy panel opisuje zaznaczoną grupę albo wiersz.

| Grupa | Wiersze |
|---|---|
| Ogólne | Język aplikacji / App language, Dźwięki interfejsu, Ekran startowy, Renderer, Pokaż zakładkę DLC i inne, Podświetlenie pada, Motyw |
| Biblioteka i pobieranie | Domyślny nośnik, Instalatory offline (gdy dostępne), Aktualizacje gier (otwiera ekran Aktualizacje), Kafelek gry po instalacji, Synchronizuj biblioteki przy starcie, Klucz SteamGridDB, Okładki SteamGridDB dla GOG i Epic, Pobierz wszystkie okładki, Wyczyść cache…, Wyczyść dane odinstalowanych gier… |
| Domyślne ustawienia gier | Język gier, Wyjście 120 Hz (1.4.4), Limit klatek (domyślny), Nakładka wydajności: róg, …: rozmiar, Klawisze po Create + trójkąt, Zapisy w chmurze |
| Runtime (tylko z usługą aktualizacji) | Runtime (stan i wersja, tylko informacja), Pobierz runtime / Napraw (pełne sprawdzenie) / Przerwij pobieranie, Uruchom ponownie teraz |
| Aplikacja | Wersja aplikacji, Aktualizacja aplikacji (stan), Sprawdź teraz, Zainstaluj X, Przywróć X, Przerwij instalację, Uruchom ponownie teraz |

W **Ogólne → Motyw** lewo i prawo przełączają wygląd całej aplikacji, a ✕ wybiera kolejny motyw.
Kolejność to Steam-like (domyślny), Epic-like, GOG-like i Christmas. Zmiana działa od razu. Christmas wyświetla padający śnieg
za interfejsem. Wybór trafia do bitów 2–3 pola flag w `ui-ext.bin`. Brak pliku lub błędna suma kontrolna przywraca Steam-like.
Starsze wersje obsługujące ten plik zachowują bity motywu przy zapisie pozostałych ustawień.

Akcje runtime'u i aktualizacji pytają jak wcześniej (to samo okno potwierdzenia); grupa zostaje otwarta. Konta nie mają już
wierszy w Ustawieniach, a „Diagnostyka zapisu” zniknęła z UI 2.0 (zostaje tylko w zapasowym rendererze UI 1.0).

Nowe ustawienia zapisuje `ui-perf.bin` w wersji 2 (bajt 15 `cloud_off`, bajt 16 `switch_keys`, tylko gdy różnią się od
domyślnych; inaczej wersja 1). `ui-prefs.bin` się nie zmienia, więc aplikacja 1.4.2 czyta swoje ustawienia jak dotąd.

- **Zapisy w chmurze** (domyślnie Włączone): wartość dla gier z „Synchronizacja z chmurą: Domyślnie” w profilu. Wybór w profilu
  (Włączona / Wyłączona) ma pierwszeństwo (`ui_cloud_effective_off`). Mostek (`ui_bridge.c`, `cloud_skip`) pyta o tę wartość
  przed pobraniem zapisów przed grą, przed wysłaniem po sesji i przed wysłaniem zaległych zapisów z poprzednich sesji. Tak samo
  dla Steam Cloud, zapisów Epic i GOG Cloud. Do wczytania ustawień te kroki czekają. Ręczna synchronizacja ze szczegółów gry
  działa zawsze. Po przeglądzie 1.4.3:
  - brak `ui-perf.bin` albo poprawna wersja 1 = wartość domyślna (Włączone); plik istniejący, ale nieczytelny, uszkodzony albo
    nowszej wersji = **wstrzymane** dla gier na „Domyślnie” (`UiPrefs.cloud_unknown`, wiersz „Wstrzymane (błąd odczytu)”,
    dymek, ponowny odczyt co 30 s; wybór w wierszu zapisuje plik od nowa, zmiana limitu klatek zapisuje wartość wstrzymaną:
    Wyłączone);
  - wynik sesji odzyskany przy starcie trafia do trwałej kolejki wysyłania (którą odtwarza też 1.4.2 po wycofaniu) tylko przy
    synchronizacji znanej jako włączona — wartość z `ui-perf.bin` odczytanego w tym samym zadaniu; nieznana albo nieczytelny
    profil = nic w kolejce, decyduje krok wysyłania ekranu wyniku (tylko w pamięci);
  - wysyłanie odroczone (wynik sesji, wysyłanie po zamknięciu ekranu, zaległe z poprzednich sesji) czyta tryb gry z zapisanego
    profilu na nowo (`cloud_mode_fresh`, zadanie `JOB_CLOUD_MODE`) i czeka na niezapisaną albo zapisywaną zmianę edytora,
    reset i polecenie presetu; nieczytelny profil = bez automatycznej synchronizacji.
- **Klawisze po Create + trójkąt**: Z profilu / Strzałki / WASD + mysz. Wartość obowiązuje gry, których „Klawisze przełączania”
  mają „Z profilu” (`GameLaunchOps.switch_preset`). Wiersz „Sterowanie” takiej gry pokazuje wtedy „Domyślne (…)”.

**Konta** (`NAV_ACCOUNTS`): pod każdym kontem (Steam, Epic Games, GOG) wiersz **Serwery pobierania**, gdy działa usługa
aktualizacji. Otwiera ekran serwerów (`NAV_CDN`) już ustawiony na tego dostawcę. Wiersz 0 to nadal Konto Steam.

**Pomoc**: piąty kafelek Startu (`NAV_TILE_HELP`) i Options → Pomoc otwierają listę 12 tematów (`NAV_DETAIL`). ✕ otwiera
stronę tematu (`NAV_HELP_PAGE`, widok 33). ↑ ↓ przewija stronę o akapit, ← → i L1/R1 przechodzą do sąsiedniego tematu.
Pierwszy temat to dotychczasowa legenda przycisków; teksty wszystkich tematów są w katalogu (`helpdoc.*`, pl i en).
Maska `Navigation.visited` ma 64 bity (34 widoki).
