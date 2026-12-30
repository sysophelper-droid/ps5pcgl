# Runtime 0.2.0-ps5pcgl.46 — DEATHLOOP i Steam Online

[English version](en/RUNTIME_46.md)

Wersja dla aplikacji 1.5.1, po [runtime .45](RUNTIME_45.md). DEATHLOOP otrzymuje własny sterownik graficzny i bibliotekę D3D12, szybsze zapytania o procesy oraz dwa ustawienia domyślne. **Budżet pamięci 6 GiB i szybsze wczytywanie sprawdzono osobno.** Trzeba jeszcze przetestować je razem podczas dłuższej gry.

> **Włącz w profilu DEATHLOOP „Planowanie wątków”.** Bez niego gra potrafi zawisnąć przed menu. Wcześniejsze ostrzeżenie przed payloadem klogsrv było najpewniej błędne ([DENUVO.md](DENUVO.md) §6). Pomiary w tabeli wykonano bez tego payloadu.

## 1. Ustawienia DEATHLOOP

Łatka 0180 działa tylko wtedy, gdy nazwa pliku wykonywalnego to dokładnie `Deathloop.exe` (wielkość liter nie ma znaczenia), a profil uruchomienia zawiera `PW_VK_DRIVER=deathloop`. Program uruchamiający dodaje każde brakujące ustawienie do tego samego środowiska Wine co wpisy z profilu. Limit pięciu wierszy i reguły aplikacji pozostają bez zmian.

| Ustawienie | Wartość domyślna i zmiany w profilu |
|---|---|
| `DXVK_CONFIG=dxgi.maxDeviceMemory=6144` | DXGI zgłasza najwyżej 6144 MiB lokalnej pamięci graficznej i odpowiednio ogranicza budżet oraz rezerwację. Własny wpis `DXVK_CONFIG` zastępuje całą wartość domyślną, nawet jeśli dotyczy innych opcji. Aby zachować limit, uwzględnij go w tym wpisie. |
| `PW_DEATHLOOP_LOAD=1` | Włącza szybsze wczytywanie bez liczników. Wpis `PW_DEATHLOOP_LOAD=0` przywraca zwykły tryb FIFO i pozostawia limit pamięci. Wartość `PW_DEATHLOOP_LOAD=stats` dodatkowo włącza liczniki jak w łatce 0178. Jawne ustawienie `PW_SYSCALL_STATS` ma pierwszeństwo. |

Po ustawieniu środowiska Wine zwykły dziennik sesji zawiera wiersz `PW_DEATHLOOP defaults dxvk_config=1 load=1`. Jedynka oznacza użycie wartości domyślnej, zero oznacza wpis z profilu. Wiersz nie zawiera ścieżek ani wartości ustawień. W Steam Online nadal obowiązuje ograniczony zakres dziennika.

Po jawnym włączeniu SUD cztery typowe wiersze to `PW_SUD=1`, `PW_VK_DRIVER=deathloop`, `VKD3D_DEATHLOOP_TIER2=1` i `PW_SUD_FAST=31`. Jeden własny wpis mieści się w miejscu opcjonalnego ustawienia języka. Jeśli w profilu podasz oba ustawienia z tabeli, może zabraknąć miejsca na automatyczną maskę przyspieszeń. Biblioteka D3D12 gry akceptuje dla szybszego wczytywania tylko wartości `1` i `stats`. Sprawdza też nazwę gry, przełącznik Tier 2, sterownik i brak `PW_FPS_LIMIT`.

## 2. Pomiary i limit pamięci

Trzecią próbną wersję .46 zbudowano przed łatką 0180. W tych pomiarach pominięcie ustawienia oznaczało wyłączenie danej funkcji.

| Próba | Ustawienia | Wynik |
|---|---|---|
| `run46r` | Szybsze wczytywanie, bez limitu | Wejście do poziomu po ok. 130 s wobec 155–170 s. Faza małej aktywności trwała ok. 45 s wobec 75 s. |
| `run46t` | Szybsze wczytywanie, bez limitu | 40–47 kl./s. W ciągu ok. 10 min ilość wolnej pamięci bezpośredniej spadła z 1238 do 122 MiB. Mechanizm ochronny zamknął grę z powodu `memory_direct`. Wskaźnik dmem Wine utrzymywał się blisko 3,15 GB, a zużycie pamięci po stronie GPU rosło. |
| `run46u` | Limit 6144 MiB, zwykły tryb FIFO | 17,5 min bez ostrzeżenia, zwykłe zakończenie `wine-exit` potwierdzone przez gracza. Ilość wolnej pamięci bezpośredniej ustabilizowała się w okolicach 1,9–2,1 GB. Kolejne próbki w MiB wynosiły 2548 → 2164 → 2051 → 1994 → 2010. |

Mechanizm ochronny mierzy tu największy ciągły blok wolnej pamięci bezpośredniej. Domyślne progi ostrzeżenia i zamknięcia gry wynoszą 512 i 128 MiB. CPU i GPU korzystają ze wspólnej puli. Niższy zgłaszany budżet może skłonić grę do przechowywania w pamięci mniejszej liczby tekstur. Sam limit nie zwalnia pamięci ani nie zmienia zgłaszanego bieżącego zużycia. Zapas w próbie z limitem uzasadnia włączenie go domyślnie. Długie próby różniły się też trybem wczytywania, więc nie da się z nich ustalić przyczyny wzrostu zużycia ani potwierdzić wycieku.

Wcześniejsze pomiary wyjaśniają pozostałe zmiany. W pierwszej wersji ok. 2,62 mln prób otwarcia procesu zajęło ok. 150 s. W `run46d` podobna liczba prób zajęła ok. 2 s. Wine potwierdziło brak 2 619 701 identyfikatorów i nie wysłało przez potok żadnego z tych żądań. Po kilku zmianach długi etap wczytywania skrócił się z ok. 320 do 80 s. W jego środkowej części wątek wywołujący poświęcał 824 ms/s na pozyskanie obrazów, w tym 818 ms/s na oczekiwanie na vblank. We wszystkich 3905 próbkach od zgłoszenia pierwszego sygnału nowego obiektu fence do publikacji wyniku przez wątek obsługi upływało mniej niż 1 ms. Wskazywało to na opóźnienie związane z rytmem wyświetlania. W późniejszej próbce z rozgrywki proces zajmował 5,12 rdzenia i spędzał 73,8% czasu CPU w jądrze.

## 3. Zmiany od .45

* **Wine i SUD.** Seria 0167–0179 dodaje łatki Wine 1308–1320. Opcjonalna maska obniża koszt wybranych zapytań o stałym rozmiarze i odczytu czasów procesu. Przyspiesza też oddawanie czasu procesora, gdy kod wywołujący ignoruje wynik. Wine pomija wyszukiwanie procesu tylko przy potwierdzonym braku identyfikatora. Bit 16 usprawnia odczyt licznika wydajności 10 MHz, pomiar krótkiego aktywnego oczekiwania bez terminu i obsługę pierwszego zapisu na obserwowanej stronie. Oczekiwanie z limitem czasu nadal korzysta z zegara systemowego. Łatka 1320 obsługuje pod SUD odrzucone wywołanie systemowe gry, jeśli da się jednoznacznie odtworzyć jego numer.
* **Grafika.** Dla wersji x64 aplikacja wybiera `deathloop/d3d12core.dll` i `libvulkan-deathloop.prx` spoza szablonu. Łatki VKD3D-Proton 0003–0007 ograniczają obejście Tier 2 do tej gry, przenoszą pozyskanie obrazu na wątek wywołujący, gdy pozwalają na to warunki, i krótko odpytują nowe obiekty fence. Łatki RADV 0022–0025 liczą widoczną pamięć tylko raz, odzyskują nieużywane mapowania sparse na podstawie pracy Leonarda Lobato z projektu Playden i sprawdzają spójność odczytów zakończenia pracy GPU. Para dla gier Remedy pozostaje bez zmian. Wpis `PW_GAME_FIXES=0` wyłącza automatyczny dobór pary.
* **Wyświetlanie.** Po ośmiu kolejnych krótkich odcinkach o małym obciążeniu biblioteka może podejmować do 120 prób pozyskania obrazu na sekundę. Pomija nadchodzącą klatkę tylko przy `VK_NOT_READY`, zanim zajmie obraz. Wyświetlanie zachowuje synchronizację FIFO. Większe obciążenie lub dwa kolejne pominięcia przywracają zwykły tryb. Mechanizm rozpoznaje wczytywanie po czasach operacji, więc przy pomijaniu klatek warto sprawdzić filmy, dźwięk i reakcję na sterowanie.
* **Steam Online.** Aplikacja ponownie sprawdza plik wykonywalny. Po wybraniu SUD program czeka na udaną rejestrację, zanim uruchomi pomocnika Steam lub wykona kod Windows. Nieudana rejestracja zatrzymuje start. Prywatna diagnostyka procesów potomnych zachowuje kody liczbowe. Sprawdzanie własności i aktywacja pozostają bez zmian.

## 4. Otwarte kwestie

**Marvel’s Midnight Suns nadal się nie uruchamia.** Obsługa odrzuconych wywołań nie rozwiązała problemu ze startem. W DEATHLOOP trzeba sprawdzić oba ustawienia domyślne razem podczas dłuższej gry, z wielokrotnym wczytywaniem i zwykłym zakończeniem. Należy obserwować ostrzeżenia i doczytywanie tekstur. Obejście Tier 2 nie zapewnia wszystkich brakujących funkcji sprzętu. Jeśli rytm wyświetlania się pogorszy, wpis `PW_DEATHLOOP_LOAD=0` przywróci tryb wczytywania z `run46u`.

## 5. Budowa wydania

Zacznij od niezmienionego pliku blokady trzeciej próby. Wykorzystaj zachowane pliki z poprzednich kompilacji. Uruchom `prepare` raz. Najpierw zbuduj sterownik, ponieważ `round4.sh` buduje bibliotekę D3D12 i kopiuje ten sterownik. Polecenie `record` sprawdza pochodzenie nowej kompilacji i porównuje sumy wszystkich 160 modułów Wine oraz obu plików graficznych z sumami trzeciej próby. Suma programu ładującego procesy potomne pozostaje bez zmian, bo jego kompilacja nie obejmuje zmienionego kodu. Polecenie `publish` przygotowuje pliki lokalnie i aktualizuje sumy w aplikacji. Do aplikacji dołącz pasujący `pw.bin`.

```sh
set -eu
python3 scripts/runtime46.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
bash docker/runtime/deathloop/build.sh driver
bash docker/runtime/deathloop/round4.sh
python3 scripts/runtime46.py record
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py pin --changed '0167-0180, Wine 1308-1320, DEATHLOOP vkd3d 0003-0007 and RADV 0022-0025'
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin
python3 scripts/runtime_build.py verify
python3 -m unittest -q tests.test_runtime46 tests.test_runtime46_round2 tests.test_runtime46_round3 tests.test_runtime46_round4 tests.test_runtime46_release
python3 scripts/runtime_build.py publish
/usr/bin/python3 scripts/native_app.py build
```

| Plik | Rozmiar (B) | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.46.zip` | 393391029 | `2b887812e2c35c4213e636cf853bf3733a14b03b42ab1d32fa826bdf33516058` |
| `ps5pcgl-template-0.2.0-ps5pcgl.46.zip` | 150526685 | `95fac3ebaa7a528eb302af5d26fea0cb59ccddad68f9d01b7cbcac2be44b6cb1` |
| `ps5pcgl-runtime.json` | 524915 | `dab4c86f719d76679ad533572d15f1a0d3e521acf189a9b43eb57239b7d1fe35` |
| `pw.bin` | 410383 | `3e5e6ad4b8e50184efa36d61dd019dcb3101fa66836ec75fea05c87482e3d646` |

Dwie budowy tytułu, szablonu i pakietu dały identyczne pliki. Nowa budowa Wine i pary graficznej odtworzyła sumy trzeciej próby. Od zestawu z `run46u` wydanie różni się tylko plikiem `pw.bin` (łatka 0180), manifestem i dołączoną łatką.
