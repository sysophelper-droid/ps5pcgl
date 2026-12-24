# Runtime 0.2.0-ps5pcgl.44: CONTROL Resonant i Alan Wake 2

[English version](en/RUNTIME_44.md)

Runtime dla aplikacji 1.4.9, zmiany względem [`.43`](RUNTIME_43.md). Dotyczy dwóch gier na silniku Northlight: CONTROL Resonant
([#14](https://github.com/sysophelper-droid/ps5pcgl/issues/14)) i Alan Wake 2 ([#12](https://github.com/sysophelper-droid/ps5pcgl/issues/12)).
Pozostałe gry ładują ten sam sterownik i tę samą bibliotekę Direct3D 12 co na `.43`.

## 1. Zawartość

| Zmiana | Plik | Kto korzysta |
|---|---|---|
| Łatki forka 0161 i 0163: `PW_VK_DRIVER=<nazwa>` w profilu wybiera `libvulkan-<nazwa>.prx` | `ntdll.prx` | wszyscy, bez zmiennej działa jak wcześniej |
| Łatka forka 0162 (Wine 1306): jedno ponowienie nieudanego startu | `pw.bin`, `ntdll.prx` | Alan Wake 2 |
| Osobny sterownik: RADV z `.43` i łatka `remedy/radv-0022` | `win/wine/lib/wine/x86_64-unix/libvulkan-remedy.prx` | te dwie gry |
| Osobny rdzeń: VKD3D-Proton z `.43` i łatka `remedy/vkd3d-0003` | `remedy/d3d12core.dll` | te dwie gry |

## 2. Brakujące postacie i otoczenie

Silnik rysuje świat jednym wywołaniem `ExecuteIndirect`, w którym każde polecenie ma własny bufor indeksów i cztery stałe. Wymaga to
poleceń generowanych przez GPU, których RADV na PS5 nie ma, więc VKD3D-Proton pomijał całe wywołanie.

Łatka (włączana przez `VKD3D_INDIRECT_ROOT=1`) dzieli wywołanie na okna po najwyżej 2048 poleceń. Dla każdego okna krótki program na GPU
zbiera indeksy do wspólnego bufora 64 MiB i zapisuje zwykłe polecenia rysowania.

- Limit wywołania to 262 144 polecenia. W próbach było 65 535, a gry prosiły o maksymalnie 88 269, więc część wywołań wypadała.
- Gdy okno wypełnia ponad 7/8 bufora, kolejne nagrania dostają okna o połowę mniejsze (najmniej 256 poleceń). Wracają do większych po
  262 144 lekkich wywołaniach. W Alan Wake 2 pełny bufor raz pominął 96 obiektów.

## 3. Zamykanie w dużych lokacjach

Tytuł na PS5 ma ok. 16 380 tablic stron, po jednej na każde 2 MiB adresów, w których coś jest podpięte. Sterownik podpinał wspólny pusty
blok pod całe tekstury strumieniowane, więc limit kończył się przed pamięcią. CONTROL Resonant zamykał się w windzie.

Rozwiązanie jest autorstwa Leonardo Lobato (Playden, PS5_Mesa `e9b8b93`): po przekroczeniu 10 240 tablic puste kawałki 2 MiB są tylko
rezerwowane. Dodaliśmy liczniki i zachowaliśmy odroczone zwalnianie z `.43`. **Ryzyko:** odczyt przez GPU z całkiem pustego kawałka może
skończyć się błędem. W próbach się to nie zdarzyło.

## 4. Co ustawia aplikacja

Aplikacja rozpoznaje `CONTROLResonant.exe` i `AlanWake2.exe` z każdej biblioteki ([GAME_PROFILES.md](GAME_PROFILES.md)). Kopiuje rdzeń do
prefiksu gry, zapisuje brakujący `renderer.ini` i dodaje zmienne. Istniejących ustawień, zapisów i obcego `d3d12core.dll` nie zmienia.
Na runtime bez tych plików nie robi nic, a swoją kopię rdzenia zabiera.

## 5. Próby na PS5

Kopie lokalne z USB, 2026-12-24. „Próbne” to ten sam sterownik z wcześniejszym rdzeniem D3D12 i `ntdll.prx`, „wydane” to aplikacja 1.4.9
z tym runtime.

| Gra | Sesja | Zwolnione kawałki | Odmowy podpięcia | Wynik |
|---|---|---|---|---|
| CONTROL Resonant, próbne | 17,5 min | 9103 | 0 | winda i miasto, normalne wyjście |
| Alan Wake 2, próbne | 19 min | 9171 | 0 | normalne wyjście, najmniej wolnej pamięci 971 MiB |
| CONTROL Resonant, wydane | 8 min | 9088 | 0 | normalne wyjście, nic nie pominięte (`full=0`), najmniej wolnej pamięci 1760 MiB |
| Alan Wake 2, wydane | 6 min | 9181 | 0 | jedno ponowienie startu, normalne wyjście, `full=0`, okno zmniejszone do 512, najmniej wolnej pamięci 1018 MiB |

### Ponowienie startu Alan Wake 2

Pierwszy start testowanej kopii zamyka się przed menu, po tym jak gra poprosi o uruchomienie siebie jeszcze raz. Wine najpierw próbuje
obsłużyć tę prośbę normalnie. Gdy nie może, a gra potem się zamknie, runtime uruchamia ją jeden raz ponownie w tej samej sesji.
Działa to tylko w ciągu 30 s od startu, dla tego samego pliku z biblioteki lokalnej lub Epic i ze znanym zestawem argumentów. Wyjście
gracza, Memory Guard albo inna awaria po pokazaniu obrazu kasują ponowienie. Argumenty nie trafiają do logów ani plików. Zwykły start
z Epic, bez ponowienia, nie był jeszcze sprawdzony.

### Pierwsza próba złożonego runtime

2026-12-24 CONTROL Resonant ruszył na zwykłym sterowniku: `ntdll.prx` czytał `PW_VK_DRIVER`, zanim host ustawił zmienne profilu. Łatka
0163 czyta ją przy każdym otwarciu biblioteki, a test odtwarza kolejność hosta.

### Pamięć przy pustej pamięci shaderów

Nowy `d3d12core.dll` unieważnia zapisane shadery (`vkd3d-proton.cache`). Alan Wake 2 zużył wtedy przy wczytywaniu ok. 1,5 GB więcej niż w
nocnej próbie i dwa razy zamknął się po ok. 50 s z braku pamięci. Związek z pamięcią shaderów to wniosek z logów. Od limitu
`dxgi.maxDeviceMemory=6144` w aplikacji 1.4.9 gra wczytała się i działała do wyjścia.

## 6. Testy

`tests/test_runtime44.py`, testy `remedy` w `tests/test_game_launch.py`, `test_pw_wine_dl`, `test_pw_wine_dl_env` i `test_pw_self_restart` w forku. Rdzeń sprawdzono na lavapipe: 54
sprawdzenia bez błędów, także z wywołaniem na 88 269 poleceń i z wymuszonym oknem 512.

## 7. Do sprawdzenia

1. Wersje ze sklepów: CONTROL Resonant ze Steama, Alan Wake 2 z Epic, także zwykły start z Epic bez ponowienia.
2. Pobranie runtime'u `.44` przez aplikację na konsoli. Dotąd był wgrywany z komputera, sprawdzone są same pliki wydania.
3. Płynność Alan Wake 2: 22–44 kl./s w wydanej wersji, średnio 45 w próbie. Nie ustalono, czy to nowe shadery, inne miejsce, czy mniejsze okno.
4. Pierwszy start obu gier na świeżym prefiksie.
