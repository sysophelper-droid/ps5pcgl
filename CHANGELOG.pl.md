# Historia zmian

[English version](CHANGELOG.md)

## 1.4.9 (2026-12-24)

- CONTROL Resonant i Alan Wake 2 rysują cały świat gry i nie zamykają się przy dużych lokacjach. Runtime `0.2.0-ps5pcgl.44` ma dla nich osobny sterownik i bibliotekę Direct3D 12, a aplikacja ustawia je sama. Pozostałe gry korzystają z tego samego sterownika co wcześniej.
- Motywy interfejsu w **Ustawienia → Ogólne → Motyw**: Steam-like (domyślny), Epic-like, GOG-like i Christmas z zimowym lasem i padającym śniegiem.

## 1.4.8 (2026-12-23)

- W BeamNG.drive da się grać z runtime'em `0.2.0-ps5pcgl.43`. Aplikacja sama ustawia 1080p, jakość Low, Vulkan i procesy pomocnicze.
- Dying Light i Control Ultimate Edition działają na ustawieniach domyślnych. Poprawione filmy w Spyro Reignited Trilogy.
- Aplikacja sama pobiera wymagany runtime po starcie i usuwa starsze wersje. Memory Guard ostrzega raz na wczytanie mapy.
- Każda wersja jest zwykłym wydaniem. Kanału testowego już nie ma.

## 1.4.7 (2026-12-19, wydanie testowe)

**Ostrzeżenie.** Nie uruchamiaj [BeamNG.drive](https://github.com/sysophelper-droid/ps5pcgl/issues/8). Runtime `0.2.0-ps5pcgl.41` przeprowadza grę przez reporter awarii i uruchamia obraz D3D12 oraz procesy pomocnicze przeglądarki, ale renderer przeglądarki się zatrzymuje i menu zostaje czarne; gra zamyka się teraz sama w bezpieczny sposób. Nie da się jeszcze grać.

- Runtime `0.2.0-ps5pcgl.41` ogranicza procesy pomocnicze przeglądarki w BeamNG.drive (pamięć, otwarte pliki, liczba procesów) i czysto zamyka grę, gdy przestaje odpowiadać. Pozostałe gry działają jak na `.40`.
- Przeniesienie lub skopiowanie instalacji offline Icewind Dale II między pamięcią wewnętrzną a USB zachowuje działające ścieżki danych gry.
- Instalatory offline GOG stosują dla plików z `__support/app` ten sam limit głębokości folderów co dla pozostałych plików gry.

## 1.4.6 (2026-12-18, wydanie wstępne)

**Ostrzeżenie.** Nie uruchamiaj [BeamNG.drive](https://github.com/sysophelper-droid/ps5pcgl/issues/8). Podczas prób po powrocie do launchera konsola wyłączyła się lub zrestartowała. Przyczyna jest nieznana. Wydanie nie zawiera poprawki dla tej gry.

- Runtime `0.2.0-ps5pcgl.40` dodaje większe cyfry licznika FPS w rozmiarze „Bardzo duży” i podpowiedź w języku aplikacji, gdy gra przestaje odpowiadać.
- W profilu gry można włączyć testową zmianę kontrolera. W trakcie gry otwórz menu przez Options + Create i wybierz Xbox, DualSense lub DualShock 4. Przytrzymanie Create + △ przez sekundę nadal przełącza sterowanie między padem, trybem mieszanym oraz klawiaturą i myszą.
- Instalatory offline GOG na USB są ponownie wykrywane w katalogu `gameinstall/`. Obsługiwane instalatory Inno Setup mogą zawierać dane podzielone na fragmenty Galaxy i dodatkowe pliki gry w `__support/app`.
- Usunięcie gry ze wszystkimi danymi obejmuje też pliki profilu. Poprawiono usuwanie i przenoszenie gier zainstalowanych z instalatorów offline.
- Deus Ex: Mankind Divided automatycznie otrzymuje ustawienie pamięci wirtualnej. W Invisible War poprawiono kolejność argumentów przy ładowaniu mapy. Przy przejściu między programami nadal trzeba ponownie wybrać „Graj”.
- Icewind Dale II z instalatora GOG uruchamia się z poprawionymi ścieżkami i domyślnie korzysta z WineD3D na Vulkanie. Miganie i opóźnienie kursora mogą uniemożliwiać grę.
- Ekran wczytywania pojawia się wcześniej. Poprawiono obsługę niedoboru pamięci przy wyświetlaniu biblioteki, sprawdzanie plików DXVK 3, wznawianie aktualizacji aplikacji i zachowanie wyniku ręcznej synchronizacji Steam Cloud.

## 1.4.5 (2026-12-17, wydanie wstępne)

- Runtime `0.2.0-ps5pcgl.39`, wyjście 120 Hz także na zgodnych ekranach HDMI 2.0, pasek świetlny w kolorze okładki i obsługa czcionek japońskich, chińskich i koreańskich w grach.
- Poprawiono start Detroit: Become Human i wyświetlanie kodów QR w grach Unity. Dodano propozycję poprawki pamięci po wykryciu nieudanej rezerwacji i przyspieszono wczytywanie katalogu Epic.

## 1.4.4 (2026-12-15, wydanie wstępne)

- Runtime `0.2.0-ps5pcgl.38`, zgłoszenia błędów przez kod QR, polskie litery na klawiaturze ekranowej w grze i ustawienie 120 Hz dla wszystkich gier.
- Poprawiono uruchamianie Death Stranding z Epic Games i przyspieszono przełączanie zakładek biblioteki.

## 1.4.3 (2026-12-14, wydanie wstępne)

- Ekran Aktualizacje: zainstalowane gry Steam, Epic i GOG z aktualizacją, z rozmiarem pobierania („—”, gdy nieznany), Zaktualizuj zaznaczone / Zaktualizuj wszystkie i Sprawdź teraz; sprawdzanie przy starcie (z ograniczeniem częstotliwości) i na żądanie.
- Serwer pobierania dla każdego dostawcy na ekranie Konta (wiersz „Serwery pobierania” pod każdym kontem), z „Automatycznie (najszybszy)” mierzonym krótkimi pobraniami próbnymi i zapasowym serwerem, gdy wybrany zawiedzie.
- Pamięć rozszerzona M.2 (`/mnt/ext1`) i rozszerzona USB (`/mnt/ext0`) jako miejsce instalacji, przenoszenia, gier lokalnych i ustawień wstępnych. Przeniesienie gry Epic lub GOG nie gubi już jej danych uruchamiania.
- Instalatory offline: instalatory Inno Setup z folderu `gameinstall/` na USB instalują się jako gry lokalne (USB, pamięć wewnętrzna lub rozszerzona); cele uruchamiania `.bat`/`.cmd` działają dla wszystkich gier lokalnych.
- Nakładka wydajności dla każdego renderera (DXVK, VKD3D-Proton, Zink/OpenGL, GDI) na kursorze VideoOut: FPS, czas klatki, CPU, GPU, pamięć i temperatury („—”, gdy wartości nie da się odczytać); róg i rozmiar w Ustawienia → Domyślne ustawienia gier. Limit klatek Wyłączony / 30 / 40 (120 Hz) / 60 dla gry i jako domyślny.
- Menu w grze (Options + Create) działa też w grach Direct3D 12, OpenGL i GDI (rysowane na kursorze).
- Death Stranding: opcjonalna poprawka awarii przy starcie (przestrzeń adresowa zgłaszana w granicach PS5), włączana regułą gry.
- Gry z Denuvo w postaci nienazwanych sekcji (np. Deathloop) są rozpoznawane i oznaczane jako nieobsługiwane.
- Profil gry bez nazw Steam dla gier Epic, GOG i lokalnych: „Emulacja Steam” tylko dla gier Steam (i lokalnych kopii gier Steam), „Synchronizacja z chmurą” bez gier lokalnych, a pomoc, listy plików i folderów oraz klawiatura nazywają dostawcę gry. Wiersz „Parametry uruchomienia” dla każdej gry; zapisane parametry działają jak w 1.4.2.
- Test serwerów pobierania Steam pokazywał 0,00 MB/s dla każdego serwera: mierzył najmniejszy fragment gry. Teraz mierzy największy, a małe odpowiedzi powtarza na tym samym połączeniu.
- Runtime 0.2.0-ps5pcgl.37, publikowany razem z szablonem prefiksu Windows.
- Ustawienia w pięciu grupach: Ogólne, Biblioteka i pobieranie, Domyślne ustawienia gier, Runtime, Aplikacja (kanał testowy jest w grupie Aplikacja; akcje runtime'u i aktualizacji to wiersze ich grup). Konta ustawia się tylko na ekranie Konta; „Diagnostyka zapisu” zniknęła z Ustawień.
- Domyślne zapisy w chmurze: Ustawienia → Domyślne ustawienia gier → „Zapisy w chmurze” (Włączone / Wyłączone) dla Steam Cloud, zapisów Epic i GOG Cloud; w profilu gry „Synchronizacja z chmurą” ma teraz Domyślnie / Włączona / Wyłączona. Gdy synchronizacja jest wyłączona, zapisy nie są pobierane przed grą ani wysyłane po sesji.
- Ustawienia → Domyślne ustawienia gier → „Klawisze po Create + trójkąt”: klawisze po przełączeniu z pada Xbox dla gier, których profil zostawia „Z profilu”.
- Kafelek Pomoc na ekranie startowym; Pomoc to lista tematów (sterowanie, konta, instalacja i aktualizacje, gry lokalne, instalatory offline, profil gry, nakładka i limit klatek, runtime, przenoszenie gier, zapisy w chmurze, Reset Windows, problemy z grami).
- Pobieranie runtime'u i szablonu Windows widać na górnym pasku każdego ekranu (etap, procent, rozmiar), obok pobierania gier, potem „Runtime gotowy” albo „uruchom ponownie aplikację”; ekran nieudanego uruchomienia gry pokazuje jego postęp („Uruchom grę” po zakończeniu), a wyjście w trakcie informuje, że pobieranie wznowi się następnym razem.

## 1.4.2 (2026-12-13)

- Poprawka (zgłoszenie #1): gry nie zatrzymują się już na „Sprawdzanie gry i runtime'u” z komunikatem „Brak szablonu środowiska Windows dla tej wersji runtime” na konsolach, na których runtime pobrała aplikacja. Szablon prefiksu Wine jest teraz osobnym zasobem wydania runtime'u z przypiętą sumą SHA-256 (`ps5pcgl-template-0.2.0-ps5steam.36.zip`), który instaluje „Pobierz runtime”; bez niego runtime jest uznawany za niepełny.
- Gdy runtime jest już pobrany, pobierany jest tylko szablon (ok. 131 MB), bez ponownego pobierania runtime'u i bez ponownego uruchamiania aplikacji. Ustawienia → Runtime i pytanie przy „Graj” pokazują rozmiar, który naprawdę trzeba pobrać.

## 1.4.1 (2026-12-13, wydanie wstępne)

- Pierwsze codzienne wydanie wstępne na kanale testowym, opublikowane jako `PPSA99587-1.4.1-test.zip`; te same funkcje co 1.4.0.

## 1.4.0 (2026-12-13)

- Repozytorium zawiera prawdziwy `contentVersion` w `packaging/sce_sys/param.json` i ikonę aplikacji `packaging/sce_sys/icon0.png` — katalogi homebrew (ProsperoStore) czytają je z tagu wydania.
- Wydania wstępne mają zasób `PPSA99587-X.Y.Z-test.zip`, aby bot katalogu nigdy nie proponował wersji testowej; wydania stabilne zostają przy `PPSA99587-X.Y.Z.zip`. Aplikacja na kanale testowym przyjmuje obie nazwy, a wydanie stabilne tylko bez `-test`.

## 1.3.1 (2026-12-13, wydanie wstępne)

- Wydanie testowe samoaktualizacji: te same funkcje co 1.3.0, proponowane tylko z włączonym Ustawienia → Aktualizacja aplikacji → Kanał testowy.

## 1.3.0 (2026-12-13)

- Pierwsze wydanie publiczne. Aplikacja pobiera runtime Wine 0.2.0-ps5steam.36 z GitHub Releases (Ustawienia → Runtime albo przy pierwszym „Graj”), sprawdza jego sumę SHA-256 przypiętą w kompilacji aplikacji i prosi o jednorazowe ponowne uruchomienie.
- Host Wine (`pw.bin`) jest w archiwum ZIP aplikacji. Runtime działa w obrębie tytułu launchera, z własnym katalogiem danych i bez osobnego kafelka na ekranie głównym.
- Aplikacja sprawdza aktualizacje w GitHub Releases przy starcie i w Ustawieniach. Może przywrócić poprzednią wersję aplikacji. Włącz kanał testowy w Ustawieniach, aby otrzymywać wydania wstępne.
- Na ekranie głównym PS5 można tworzyć kafelki zainstalowanych gier z każdego obsługiwanego sklepu i gier lokalnych. Gry uruchamiają się z kafelka, a po zamknięciu gry wraca launcher.

## 1.2.x

- Dodano wybór DXVK dla poszczególnych gier oraz ustawienia zgodności procesów pomocniczych Wine i obsługi wejścia Windows.
- Dodano obsługę akcji instalatorów GOG i wyodrębnianie natywnych bibliotek D3DX z instalatorów DirectX dołączonych do posiadanych gier.
- Przyspieszono pobieranie i pracę biblioteki oraz dodano budowanie archiwum ZIP wydania.

## 1.1.x

- Wprowadzono lekkie prefiksy Wine, nakładkę w grze i status ostatniej sesji.
- Dodano opcje 120 Hz i dźwięku przestrzennego, profile uruchamiania gier oraz przekazywanie logowania w przeglądarce przez kod QR na żądanie gry.
- Poprawiono zgodność z launcherami gier Epic i starszymi grami Steam.

## 1.0.x

- Dodano dźwięki interfejsu, grafikę na ekranie głównym i wyświetlanie wersji aplikacji.
- Dodano opisy gier w języku aplikacji oraz poprawiono wybór pliku wykonywalnego, wznawianie pobierania i sprawdzanie wolnego miejsca.
- Dodano wyodrębnianie wymaganych bibliotek Visual C++ i PhysX z instalatorów dołączonych do posiadanych gier.
