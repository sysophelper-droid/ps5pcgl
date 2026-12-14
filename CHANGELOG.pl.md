# Historia zmian

[English version](CHANGELOG.md)

## 1.4.3 (niewydana)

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
