# Runtime 0.2.0-ps5pcgl.43: BeamNG.drive i filmy Spyro

[English version](en/RUNTIME_43.md)

Runtime dla aplikacji 1.4.8. Obejmuje łatki forka 0144–0160, sterownik RADV z łatkami 0017–0021, osobną bibliotekę DXVK dla BeamNG
i poprawione `mf.dll` oraz `resampledmo.dll`. Numer pozostał `.43` od pierwszego kandydata, wersje rozróżnia suma pliku.

## 1. Zawartość

| Łatki forka | Zmiana |
|---|---|
| 0144 | poprawki po przeglądzie pamięci i przeglądania folderów z `.42` |
| 0145–0152 | pamięć bezpośrednia BeamNG: oddawanie rezerwy, składanie dużych przydziałów Wine z kawałków, wybór mniejszych luk, pomiary |
| 0153–0154 | Spyro Reignited Trilogy: znaczniki czasu dźwięku 48 kHz (`resampledmo.dll`), rozmiar ramki PCM16 (`mf.dll`) |
| 0155–0156 | osobny `d3d11.dll` x64 dla BeamNG (tekstury terenu Snowy Mountain), rozróżnione odmowy procesów CEF |
| 0157 | kod dużych bibliotek wczytywany przy pierwszym użyciu (Wine 1304), `PW_LAZY_IMAGES=0` wyłącza |
| 0158 | Memory Guard liczy wolne kawałki 2 MiB, gdy sterownik umie z nich składać bufory |
| 0159 | dźwięk: przeglądanie małych folderów na raty (Wine 1305), kolejka czterech porcji przed portem, wyższy priorytet miksera |
| 0160 | Memory Guard: jedno ostrzeżenie na wczytanie mapy. Kolejne dopiero, gdy pamięć wróci ponad próg na 30 s bez przerwy |

RADV: 0017–0019 to zmiany Mihawka z PS5_Mesa (`53cc83f`, `249fe49`, `f5610fe`): bufor z kilku zakresów pamięci, bezpieczne adresy
kawałków, zwolniony bufor trzyma pamięć do końca pracy GPU. 0020 i 0021 są nasze: ponowienie przydziału, gdy GPU oddało pamięć
w międzyczasie, oraz miejsce dla kawałków poza regionem, który rezerwuje Wine.

## 2. Pamięć w BeamNG

Zmiana dużej mapy kończyła się `Out of VRAM memory` przy ok. 10,3 z 12 GB policzonych i największym wolnym bloku 13–24 MiB. Pamięć była
pocięta, a sterownik wymagał jednego ciągłego bloku. Rozwiązanie z PS5_Mesa samo tu nie działało: Wine rezerwuje adresy
`0x1000000000` + 512 GiB razem z regionem sterownika, więc każdy pierwszy kawałek był oddawany.

Pomiary na PS5, dysk wewnętrzny, 1920×1080:

| Próba | Wynik |
|---|---|
| Menu, największy blok | 5990 → 7046 MiB po 0157 |
| Low: Italy → Snowy Mountain → Italy → Small Island | jedna sesja, normalne wyjście, 11 buforów z kawałków |
| Normal: Italy ze świeżego startu | ok. 4,5 min z ruchem 6/6 |
| Normal: Italy → Snowy Mountain | zamknięte, zabrakło pamięci (52 MiB przy żądaniu ok. 134 MiB) |

Na to wydanie zalecane jest ustawienie **Low**. Aplikacja 1.4.8 ustawia je sama przed pierwszym startem gry, razem z 1080p i wyłączonymi funkcjami online.

Zalecany jest też **dysk wewnętrzny**. Z USB pierwsze wczytanie West Coast USA trwało ok. 4 min (próba 2026-12-23), dźwięk trzymał 187,5 porcji/s, a jazda 44–49 kl./s.

## 3. Dźwięk w BeamNG

Port dostawał 174–176 porcji na sekundę zamiast 187,5, tylko w BeamNG i w każdej sesji po pierwszym pełnym wczytaniu Snowy Mountain.
Porównanie 13 sesji (Codex) wykazało, że od tego momentu ten sam krok startu gry pracuje na plikach 635–704 ms zamiast 282–306 ms.

Serwer Wine przeglądał foldery poniżej 4096 pozycji w całości i powtarzał to po ośmiokrotności czasu przeglądu. Przegląd kilkuset pozycji
trwa ok. 10 ms, a jedna porcja dźwięku 5,33 ms. **Przyczyna to wniosek z kodu i modelu**, na konsoli zmierzono sam skutek poprawki. Na modelu w 3 s stary kod
blokuje serwer dłużej niż porcja 79 razy, nowy ani razu.

Osłona działa niezależnie od przyczyny: kolejka `PW_AUDIO_QUEUE` (do 4 porcji, 21 ms) z wątkiem launchera. Zapas rośnie po jednej porcji, krótki dźwięk gra bez czekania na następny. Domyślnie tylko w profilu BeamNG,
`PW_AUDIO_QUEUE=0` wyłącza.

Próba na PS5 2026-12-23 (aplikacja `505a8e6d084d`, Low, dysk wewnętrzny, ok. 44 min, Italy → Snowy Mountain → Italy, ruch 6/6): 187,5 porcji
na sekundę w jeździe, 186,5–187,5 w menu i podczas ładowania, kolejka pusta 20 razy w całej sesji, normalne wyjście. Gracz potwierdził lepszy dźwięk i płynniejszą jazdę.

Liczniki w logu:

- `PW_WINE64 audio_queue … dry= late= port_max_us=`: puste kolejki, spóźnienia miksera i czas samego portu.
- `wine-ps5: audio mixer … starved= event_max_us= lock_max_us=`: brak danych od gry i czas czekania na serwer.
- `wine-ps5: watch … tick_peak_us= long_lists=`: najdłuższa blokada serwera przez przeglądanie.

## 4. Testy

`tests/test_runtime43.py`, `tests/test_beamng_*.py`. W forku `test_pw_lazy_image`, `test_pw_direct_ranges`, `test_pw_audio_queue` i `test_pw_memory_guard`.
Kod sterownika sprawdzono też na modelu pociętej pamięci z rezerwacją Wine: 284 bufory z kawałków, 1022 zwolnienia przed końcem pracy GPU.

## 5. Do sprawdzenia na konsoli

1. BeamNG: jedno ostrzeżenie Memory Guarda na wczytanie Snowy Mountain (0160).
2. BeamNG na świeżym prefiksie: 1080p, Low i brak pytania o funkcje online. W jednym z trzech startów kopii z USB, pierwszym na świeżych danych, zakończył się proces interfejsu (`TS_PROCESS_CRASHED`) i gra się zamknęła.
3. Dying Light i Control po „Przywróć domyślne” (aplikacja `a9448df3db60`).

Potwierdzone przez gracza 2026-12-23 (aplikacja `505a8e6d084d`, ten sam sterownik i Wine): kilka innych gier bez regresji, w tym dwie z filmami, trzecia część Spyro, aktualizacja gry.
